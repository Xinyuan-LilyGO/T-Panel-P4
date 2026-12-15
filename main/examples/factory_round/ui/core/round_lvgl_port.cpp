#include "round_lvgl_port.hpp"

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstddef>
#include <cstdint>

#include <esp_attr.h>
#include <esp_check.h>
#include <esp_lcd_mipi_dsi.h>
#include <esp_lcd_panel_ops.h>
#include <esp_log.h>
#include <soc/dw_gdma_struct.h>
#include <soc/reg_base.h>
#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <lvgl.h>

#include <bsp/api/board.hpp>
#include <pdl/core/status.hpp>

#include "lvgl_init.hpp"
#include "ui.h"

namespace factory::ui
{
    namespace
    {
        // DIRECT mode copies previous dirty regions between framebuffers, so
        // both previous and current rows must be submitted to the display.
        class DisplayDirtyRows
        {
        public:
            struct Rows { int first, last; };

            void reset()
            {
                pending_ = {INT_MAX, -1};
                previous_ = {0, INT_MAX};
            }

            void add(int first, int last, int height)
            {
                if (first < 0 || last < first || last >= height)
                {
                    pending_ = {0, INT_MAX};
                    return;
                }
                pending_.first = std::min(pending_.first, first);
                pending_.last = std::max(pending_.last, last);
            }

            Rows submit(int height)
            {
                if (pending_.last < 0)
                    pending_ = {0, height - 1};
                Rows result{std::min(pending_.first, previous_.first),
                            std::min(height - 1, std::max(pending_.last, previous_.last))};
                previous_ = pending_;
                pending_ = {INT_MAX, -1};
                return result;
            }

        private:
            Rows pending_{INT_MAX, -1}, previous_{0, INT_MAX};
        };

        constexpr char kTag[] = "factory_round_lvgl";
        constexpr std::size_t kFrameBytes =
            bsp::t_panel_p4_round::Board::displayWidth *
            bsp::t_panel_p4_round::Board::displayHeight *
            (bsp::t_panel_p4_round::Board::displayBitsPerPixel / 8U);
        constexpr std::uint32_t kTouchTimeoutMs = 5;
        constexpr std::uint32_t kTouchPollPeriodMs = 5;
        constexpr std::uint32_t kTouchTaskStackSize = 4096;
        constexpr UBaseType_t kTouchTaskPriority = 4;
        constexpr std::uint32_t kTouchPressedBit = 1U;
        constexpr unsigned kTouchXShift = 1U;
        constexpr unsigned kTouchYShift = 11U;
        constexpr std::uint32_t kTouchCoordinateMask = 0x3ffU;

        struct RoundLvglContext
        {
            bsp::t_panel_p4_round::Board *board{};
            bsp::TouchController *touch{};
            bsp::TouchData touch_report{};
            std::atomic<std::uint32_t> touch_state{};
            std::atomic<bool> touch_sampling_enabled{};
            TaskHandle_t touch_task{};
            SemaphoreHandle_t touch_stopped{};
            SemaphoreHandle_t refresh_semaphore{};
            SemaphoreHandle_t te_semaphore{};
            bool te_enabled{};
            const std::uint8_t *submitted_buffer{};
            bool display_powered_down{};
            DisplayDirtyRows dirty_rows;
        };

        RoundLvglContext context;

        std::uint32_t encodeTouchState(const bsp::TouchData &report)
        {
            if (report.finger_count == 0U)
                return 0U;

            const auto &point = report.points[0];
            const auto x = std::min<std::uint16_t>(
                point.x,
                static_cast<std::uint16_t>(
                    bsp::t_panel_p4_round::Board::displayWidth - 1));
            const auto y = std::min<std::uint16_t>(
                point.y,
                static_cast<std::uint16_t>(
                    bsp::t_panel_p4_round::Board::displayHeight - 1));
            return kTouchPressedBit |
                   ((static_cast<std::uint32_t>(x) & kTouchCoordinateMask)
                    << kTouchXShift) |
                   ((static_cast<std::uint32_t>(y) & kTouchCoordinateMask)
                    << kTouchYShift);
        }

        void publishTouchState(RoundLvglContext &port)
        {
            port.touch_state.store(
                encodeTouchState(port.touch_report),
                std::memory_order_release);
        }

        void touchSamplingTask(void *argument)
        {
            auto *port = static_cast<RoundLvglContext *>(argument);
            if (port == nullptr)
            {
                vTaskDelete(nullptr);
                return;
            }

            while (true)
            {
                if (!port->touch_sampling_enabled.load(
                        std::memory_order_acquire))
                {
                    // A power-down caller waits on this semaphore before the
                    // BSP destroys the I2C touch object. The task can only
                    // reach this point after readTouchData has returned.
                    (void)xSemaphoreGive(port->touch_stopped);
                    (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
                    continue;
                }

                auto *touch = port->board != nullptr
                                  ? port->board->touchController()
                                  : nullptr;
                port->touch = touch;
                if (touch == nullptr)
                {
                    port->touch_report = {};
                    publishTouchState(*port);
                }
                else
                {
                    const pdl::Status status = touch->readTouchData(
                        port->touch_report,
                        kTouchTimeoutMs);
                    if (pdl::isError(status) && status != pdl::Status::busy)
                    {
                        static TickType_t last_error_log{};
                        const TickType_t now = xTaskGetTickCount();
                        if (now - last_error_log >= pdMS_TO_TICKS(1000))
                        {
                            ESP_LOGW(kTag, "Touch read failed: status=%d",
                                     static_cast<int>(status));
                            last_error_log = now;
                        }
                        port->touch_report = {};
                        publishTouchState(*port);
                    }
                    else if (status != pdl::Status::busy)
                    {
                        // busy means no new report; retain the most recent
                        // successful state so a missed IRQ does not create a
                        // synthetic release during a drag.
                        publishTouchState(*port);
                    }
                }

                if (port->touch_sampling_enabled.load(
                        std::memory_order_acquire))
                {
                    vTaskDelay(pdMS_TO_TICKS(kTouchPollPeriodMs));
                }
            }
        }

        void stopTouchSampling()
        {
            if (context.touch_task == nullptr)
                return;

            const bool was_enabled = context.touch_sampling_enabled.exchange(
                false,
                std::memory_order_acq_rel);
            if (!was_enabled)
                return;

            // Wake a task that is between samples or waiting for its poll
            // period. If it is inside I2C, it will acknowledge immediately
            // after readTouchData returns.
            (void)xTaskNotifyGive(context.touch_task);
            (void)xSemaphoreTake(context.touch_stopped, portMAX_DELAY);
            context.touch_state.store(0U, std::memory_order_release);
        }

        void resumeTouchSampling()
        {
            if (context.touch_task == nullptr)
                return;

            context.touch_report = {};
            context.touch_state.store(0U, std::memory_order_release);
            context.touch_sampling_enabled.store(
                true,
                std::memory_order_release);
            (void)xTaskNotifyGive(context.touch_task);
        }

        void flushDisplay(
            lv_display_t *display,
            const lv_area_t *area,
            std::uint8_t *pixel_map)
        {
            auto *port = static_cast<RoundLvglContext *>(
                lv_display_get_user_data(display));
            if (port == nullptr || port->board == nullptr ||
                port->refresh_semaphore == nullptr)
            {
                ESP_LOGE(kTag, "Display port is not initialized");
                lv_display_flush_ready(display);
                return;
            }

            if (port->display_powered_down)
            {
                lv_display_flush_ready(display);
                return;
            }

            constexpr int height = bsp::t_panel_p4_round::Board::displayHeight;
            const bool direct = lv_display_get_render_mode(display) == LV_DISPLAY_RENDER_MODE_DIRECT;
            if (direct && area) port->dirty_rows.add(area->y1, area->y2, height);
            else port->dirty_rows.add(0, height - 1, height);
            // DIRECT/FULL modes provide the base of the borrowed framebuffer.
            // Accumulate all invalid areas and switch buffers once per frame.
            if (!lv_display_flush_is_last(display))
            {
                lv_display_flush_ready(display);
                return;
            }
#if CONFIG_FACTORY_ROUND_LCD_USE_TE
            if (port->te_enabled && port->te_semaphore != nullptr)
            {
                // Discard an already latched pulse and wait for the next TE
                // edge before changing the DPI driver's active framebuffer.
                while (xSemaphoreTake(port->te_semaphore, 0) == pdTRUE)
                    ;
                (void)xSemaphoreTake(
                    port->te_semaphore,
                    pdMS_TO_TICKS(20));
            }
#endif
            const auto rows = port->dirty_rows.submit(height);
            const esp_err_t error = esp_lcd_panel_draw_bitmap(
                port->board->displayPanel(),
                0,
                rows.first,
                bsp::t_panel_p4_round::Board::displayWidth,
                rows.last + 1,
                pixel_map);
            if (error != ESP_OK)
            {
                ESP_LOGE(kTag, "Display flush failed: %s", esp_err_to_name(error));
                port->dirty_rows.reset();
                lv_display_flush_ready(display);
            }
            else
            {
                // Only count VSYNCs following this framebuffer submission.
                while (xSemaphoreTake(port->refresh_semaphore, 0) == pdTRUE)
                    ;
                port->submitted_buffer = pixel_map;
            }
        }

        // ESP-IDF 5.5 on P4 reloads the DMA descriptor independently of VSYNC.
        // The DSI transfer has a fixed destination and increments its source.
        // Read the live registers in task context, without assuming a channel ID.
        bool scanningSubmittedBuffer(const std::uint8_t *buffer)
        {
            const auto base = reinterpret_cast<std::uintptr_t>(buffer);
            for (const auto &channel : DW_GDMA.ch)
            {
                if (channel.dar0.val != MIPI_DSI_BRG_MEM_BASE)
                    continue;
                const auto src = channel.sar0.val;
                return src >= base && src - base < kFrameBytes;
            }
            return false;
        }

        void waitForDisplayRefresh(lv_display_t *display)
        {
            auto *port = static_cast<RoundLvglContext *>(
                lv_display_get_user_data(display));
            if (port == nullptr || port->refresh_semaphore == nullptr)
                return;

            if (!port->submitted_buffer)
                return;

            (void)xSemaphoreTake(port->refresh_semaphore, portMAX_DELAY);
            const bool extra_vsync = !scanningSubmittedBuffer(port->submitted_buffer);
            if (extra_vsync)
                (void)xSemaphoreTake(port->refresh_semaphore, portMAX_DELAY);
            port->submitted_buffer = nullptr;

            static std::uint32_t start = lv_tick_get(), frames = 0, extra = 0;
            ++frames;
            extra += extra_vsync;
            const auto elapsed = lv_tick_elaps(start);
            if (elapsed >= 2000)
            {
                if (frames >= 10)
                    ESP_LOGI(kTag, "UI %u fps, extra VSYNC %u/%u",
                             unsigned(frames * 1000 / elapsed), unsigned(extra), unsigned(frames));
                frames = extra = 0;
                start = lv_tick_get();
            }
        }

        bool IRAM_ATTR notifyRefreshDone(
            esp_lcd_panel_handle_t,
            esp_lcd_dpi_panel_event_data_t *,
            void *user_context)
        {
            auto semaphore = static_cast<SemaphoreHandle_t>(user_context);
            BaseType_t task_woken = pdFALSE;
            xSemaphoreGiveFromISR(semaphore, &task_woken);
            return task_woken == pdTRUE;
        }

#if CONFIG_FACTORY_ROUND_LCD_USE_TE
        void IRAM_ATTR notifyTearingEffect(void *user_context)
        {
            auto semaphore = static_cast<SemaphoreHandle_t>(user_context);
            BaseType_t task_woken = pdFALSE;
            xSemaphoreGiveFromISR(semaphore, &task_woken);
            if (task_woken == pdTRUE)
                portYIELD_FROM_ISR();
        }
#endif

        void readTouch(lv_indev_t *input_device, lv_indev_data_t *input_data)
        {
            auto *port = static_cast<RoundLvglContext *>(
                lv_indev_get_user_data(input_device));
            if (port == nullptr)
            {
                input_data->state = LV_INDEV_STATE_RELEASED;
                return;
            }

            if (port->touch_task == nullptr)
            {
                // Keep a synchronous fallback if the sampler could not be
                // created. This path is only used during low-memory startup;
                // normal input reads never perform I2C in the LVGL task.
                auto *touch = port->board != nullptr
                                  ? port->board->touchController()
                                  : nullptr;
                if (touch == nullptr)
                {
                    input_data->state = LV_INDEV_STATE_RELEASED;
                    return;
                }
                const pdl::Status status = touch->readTouchData(
                    port->touch_report,
                    kTouchTimeoutMs);
                if (pdl::isError(status) && status != pdl::Status::busy)
                    port->touch_report = {};
                const auto state = encodeTouchState(port->touch_report);
                port->touch_state.store(state, std::memory_order_release);
            }

            const std::uint32_t state = port->touch_state.load(
                std::memory_order_acquire);
            if ((state & kTouchPressedBit) == 0U)
            {
                input_data->state = LV_INDEV_STATE_RELEASED;
                return;
            }

            input_data->point.x = static_cast<std::int32_t>(
                (state >> kTouchXShift) & kTouchCoordinateMask);
            input_data->point.y = static_cast<std::int32_t>(
                (state >> kTouchYShift) & kTouchCoordinateMask);
            input_data->state = LV_INDEV_STATE_PRESSED;
        }
    }

    void prepareRoundLvglPowerDown(bool stop_display)
    {
        // Match the external UI handler's lock before taking LVGL's own lock.
        ui_lock();
        lv_lock();
        // The touch controller is destroyed immediately after this function
        // returns. Stop LVGL's input timer while holding the LVGL lock, then
        // wait for the sampler to leave I2C before device removal.
        pauseLvglInputState();
        stopTouchSampling();
        context.touch_report = {};
        context.touch = nullptr;
        if (stop_display)
        {
            // Finish pending DMA before the BSP frees the framebuffers.
            lv_refr_now(nullptr);
            lv_display_t *display = lv_display_get_default();
            if (display != nullptr)
            {
                if (context.submitted_buffer)
                {
                    waitForDisplayRefresh(display);
                    lv_display_flush_ready(display);
                }
                lv_timer_pause(lv_display_get_refr_timer(display));
            }
            context.display_powered_down = true;
            // Pause all UI timers, including page timers that access devices.
            lv_timer_enable(false);
            ESP_LOGI(kTag, "LVGL refresh and timers paused for sleep");
        }
        lv_unlock();
        ui_unlock();
    }

    void resumeRoundLvglDisplay()
    {
        ESP_LOGI(kTag, "LVGL resume: enter");
        ui_lock();
        lv_lock();
        ESP_LOGI(kTag, "LVGL resume: lock acquired");
        if (context.board != nullptr)
        {
            context.touch = context.board->touchController();
        }
        lv_display_t *display = lv_display_get_default();
        ESP_LOGI(kTag, "LVGL resume: display=%p board_display=%d",
                 static_cast<void *>(display),
                 context.board != nullptr && context.board->isDisplayInitialized());
        if (display != nullptr && context.board != nullptr &&
            context.board->isDisplayInitialized())
        {
            void *primary_buffer = context.board->frameBuffer(1);
            void *secondary_buffer = context.board->frameBuffer(0);
            ESP_LOGI(kTag, "LVGL resume: buffers primary=%p secondary=%p",
                     primary_buffer, secondary_buffer);
            if (primary_buffer == nullptr || secondary_buffer == nullptr)
            {
                ESP_LOGE(kTag, "LVGL display buffers unavailable after wake");
                lv_unlock();
                ui_unlock();
                return;
            }

            // Board light-sleep recovery recreates the DPI framebuffers. LVGL
            // must be pointed at the new allocations before the first flush.
            lv_display_set_user_data(display, &context);
            lv_display_set_buffers(
                display,
                primary_buffer,
                secondary_buffer,
                kFrameBytes,
                LV_DISPLAY_RENDER_MODE_DIRECT);
            context.dirty_rows.reset();
            ESP_LOGI(kTag, "LVGL resume: buffers rebound");
            // deinitializeDisplay() deleted the old DPI panel, so its
            // refresh callback was deleted with it. Re-register the callback
            // on the newly created panel before forcing the first flush;
            // otherwise LVGL waits forever for a refresh semaphore that can
            // no longer be signalled.
            esp_lcd_dpi_panel_event_callbacks_t panel_callbacks{};
            panel_callbacks.on_refresh_done = notifyRefreshDone;
            const esp_err_t callback_error =
                esp_lcd_dpi_panel_register_event_callbacks(
                    context.board->displayPanel(),
                    &panel_callbacks,
                    context.refresh_semaphore);
            ESP_LOGI(kTag, "LVGL resume: refresh callback result=%s",
                     esp_err_to_name(callback_error));
            if (callback_error != ESP_OK)
            {
                ESP_LOGE(kTag, "Register display refresh callback after wake failed: %s",
                         esp_err_to_name(callback_error));
                lv_unlock();
                ui_unlock();
                return;
            }
            resetLvglInputState();
            ESP_LOGI(kTag, "LVGL resume: input state reset");
            context.display_powered_down = false;
            resumeTouchSampling();
            lv_timer_resume(lv_display_get_refr_timer(display));
            lv_timer_enable(true);
            ESP_LOGI(kTag, "LVGL resume: display refresh timer resumed");

            // DPI resume deliberately starts from framebuffer zero.  LVGL
            // may otherwise have no dirty area after the timer pause and the
            // panel would keep scanning the reset framebuffer contents.
            // Invalidate and submit one complete frame before returning to
            // normal timer-driven refreshes.
            // 使当前活动屏幕的整个区域失效，触发重绘
            lv_obj_invalidate(lv_screen_active());
            ESP_LOGI(kTag, "LVGL display binding restored after wake");
        }
        lv_unlock();
        ui_unlock();
        ESP_LOGI(kTag, "LVGL resume: exit");
    }

    esp_err_t initializeRoundLvgl(bsp::t_panel_p4_round::Board &board)
    {
        ESP_RETURN_ON_FALSE(
            board.isDisplayInitialized() && board.isTouchInitialized(),
            ESP_ERR_INVALID_STATE,
            kTag,
            "BSP display or touch is not initialized");
        ESP_RETURN_ON_FALSE(
            board.frameBufferCount() >= 2U && board.frameBuffer(0) != nullptr &&
                board.frameBuffer(1) != nullptr,
            ESP_ERR_INVALID_STATE,
            kTag,
            "DPI double framebuffers are not available");

        bsp::TouchController *touch = board.touchController();
        ESP_RETURN_ON_FALSE(
            touch != nullptr,
            ESP_ERR_INVALID_STATE,
            kTag,
            "Jadard touch controller is not available");

        context.board = &board;
        context.touch = touch;
        context.touch_report = {};
        context.touch_state.store(0U, std::memory_order_relaxed);
        context.touch_sampling_enabled.store(
            false,
            std::memory_order_relaxed);
        context.touch_stopped = xSemaphoreCreateBinary();
        ESP_RETURN_ON_FALSE(
            context.touch_stopped != nullptr,
            ESP_ERR_NO_MEM,
            kTag,
            "Create touch sampler semaphore failed");
        context.display_powered_down = false;
        // Keep both pulses even when LVGL is idle between frames.
        context.refresh_semaphore = xSemaphoreCreateCounting(2, 0);
        ESP_RETURN_ON_FALSE(
            context.refresh_semaphore != nullptr,
            ESP_ERR_NO_MEM,
            kTag,
            "Create display refresh semaphore failed");

#if CONFIG_FACTORY_ROUND_LCD_USE_TE
        context.te_semaphore = xSemaphoreCreateBinary();
        ESP_RETURN_ON_FALSE(
            context.te_semaphore != nullptr,
            ESP_ERR_NO_MEM,
            kTag,
            "Create LCD TE semaphore failed");

        gpio_config_t te_config{};
        te_config.pin_bit_mask =
            std::uint64_t{1} << bsp::t_panel_p4_round::pins::lcdTearingEffect;
        te_config.mode = GPIO_MODE_INPUT;
        te_config.pull_up_en = GPIO_PULLUP_DISABLE;
        te_config.pull_down_en = GPIO_PULLDOWN_DISABLE;
        te_config.intr_type = GPIO_INTR_POSEDGE;
        ESP_RETURN_ON_ERROR(
            gpio_config(&te_config),
            kTag,
            "Configure LCD TE GPIO failed");

        esp_err_t te_isr_error = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
        if (te_isr_error != ESP_OK && te_isr_error != ESP_ERR_INVALID_STATE)
        {
            ESP_RETURN_ON_ERROR(
                te_isr_error,
                kTag,
                "Install LCD TE ISR service failed");
        }
        ESP_RETURN_ON_ERROR(
            gpio_isr_handler_add(
                bsp::t_panel_p4_round::pins::lcdTearingEffect,
                notifyTearingEffect,
                context.te_semaphore),
            kTag,
            "Register LCD TE ISR failed");
        context.te_enabled = true;
#endif

        esp_lcd_dpi_panel_event_callbacks_t panel_callbacks{};
        panel_callbacks.on_refresh_done = notifyRefreshDone;
        ESP_RETURN_ON_ERROR(
            esp_lcd_dpi_panel_register_event_callbacks(
                board.displayPanel(),
                &panel_callbacks,
                context.refresh_semaphore),
            kTag,
            "Register display refresh callback failed");

        static_assert(
            bsp::t_panel_p4_round::Board::displayBitsPerPixel == 24,
            "Round LVGL port requires a 24-bit framebuffer");
        constexpr lv_color_format_t color_format = LV_COLOR_FORMAT_RGB888;

        LvglPort port{};
        port.display.horizontal_resolution =
            bsp::t_panel_p4_round::Board::displayWidth;
        port.display.vertical_resolution =
            bsp::t_panel_p4_round::Board::displayHeight;
        port.display.color_format = color_format;
        // DPI scans buffer 0 on startup and wake. Render into buffer 1 first.
        port.display.primary_buffer = board.frameBuffer(1);
        port.display.secondary_buffer = board.frameBuffer(0);
        port.display.buffer_size_bytes = kFrameBytes;
        port.display.render_mode = LV_DISPLAY_RENDER_MODE_DIRECT;
        port.display.flush_callback = flushDisplay;
        port.display.flush_wait_callback = waitForDisplayRefresh;
        port.display.user_data = &context;
        port.pointer_input.read_callback = readTouch;
        port.pointer_input.user_data = &context;
        port.create_handler_task = false;
        const esp_err_t lvgl_error = initializeLvgl(port);
        if (lvgl_error != ESP_OK)
            return lvgl_error;
        ESP_LOGI(kTag, "Adaptive VSYNC with DSI DMA source check");

        context.touch_sampling_enabled.store(
            true,
            std::memory_order_release);
        const BaseType_t touch_task_created = xTaskCreate(
            touchSamplingTask,
            "factory_touch",
            kTouchTaskStackSize,
            &context,
            kTouchTaskPriority,
            &context.touch_task);
        if (touch_task_created != pdPASS)
        {
            context.touch_sampling_enabled.store(
                false,
                std::memory_order_release);
            context.touch_task = nullptr;
            ESP_LOGW(
                kTag,
                "Touch sampler task creation failed; using synchronous fallback");
        }
        else
        {
            ESP_LOGI(
                kTag,
                "Touch sampler started: period=%lums priority=%u",
                static_cast<unsigned long>(kTouchPollPeriodMs),
                static_cast<unsigned>(kTouchTaskPriority));
        }
        return ESP_OK;
    }
}
