#include <algorithm>
#include <cmath>
#include <cstdint>

namespace factory::ui
{
    // Position is continuous in pixels. Only the renderer wraps the app index.
    class HomeCarousel
    {
    public:
        static constexpr int pitch = 251;
        float position{};
        bool pressed{};
        bool moving{};
        bool suppress_click{};

        int nearest() const { return static_cast<int>(std::round(position / pitch)); }
        static int wrap(int slot, int count) { return (slot % count + count) % count; }

        void press(int x, int y, std::uint32_t now)
        {
            suppress_click = moving;
            moving = false;
            pressed = true;
            dragging = vertical = false;
            origin = position;
            start_x = x;
            start_y = y;
            samples = 0;
            sample(x, now);
        }

        void drag(int x, int y, std::uint32_t now)
        {
            if (!pressed || vertical) return;
            sample(x, now);
            const int dx = start_x - x;
            if (!dragging)
            {
                const int dy = std::abs(y - start_y);
                if (std::max(std::abs(dx), dy) < 8) return;
                suppress_click = true;
                vertical = dy >= std::abs(dx);
                if (vertical) return;
                dragging = true;
            }
            position = origin + dx;
        }

        void release(std::uint32_t now, bool cancelled = false)
        {
            if (!pressed) return;
            pressed = false;
            if (!dragging || cancelled)
            {
                settle(nearest(), 0, now);
                return;
            }

            const int x = history[samples - 1].x;
            sample(x, now);
            const auto elapsed = now - history[0].time;
            const float speed = elapsed ? (history[0].x - x) * 1000.f / elapsed : 0.f;
            const float dx = position - origin;
            const int start = static_cast<int>(std::round(origin / pitch));
            int target = nearest();
            if (std::abs(dx) <= 160)
            {
                if (std::abs(dx) >= 32 || (std::abs(speed) >= 650 && speed * dx > 0))
                    target = start + (dx > 0 ? 1 : -1);
            }
            else
            {
                // Estimate stopping distance at 3200 px/s^2, then snap once.
                const float stop = position + speed * std::abs(speed) / 6400.f;
                const int limit = std::abs(dx) <= 350 ? 2 : 4;
                target = std::clamp(static_cast<int>(std::round(stop / pitch)),
                                    start - limit, start + limit);
            }
            settle(target, speed, now);
        }

        void settle(int slot, float speed, std::uint32_t now)
        {
            origin = position;
            destination = slot * pitch;
            const float delta = destination - position;
            moving = std::abs(delta) >= 0.5f;
            if (!moving)
            {
                position = destination;
                return;
            }
            started = now;
            const float distance = std::abs(delta);
            const float snap_ms = std::clamp(100.f + 0.6f * distance, 100.f, 180.f);
            const float glide_ms = speed * delta > 0 ? 2000.f * distance / std::abs(speed) : 0.f;
            duration = std::clamp(glide_ms, snap_ms, 180.f + 0.5f * distance);
            // Cubic Hermite, matching release velocity without overshooting the slot.
            slope = std::clamp(speed * duration / (1000.f * delta), 0.f, 3.f);
        }

        void finish()
        {
            position = destination;
            moving = false;
        }

        void tick(std::uint32_t now)
        {
            if (!moving) return;
            const float t = (now - started) / duration;
            if (t >= 1.f)
            {
                finish();
                return;
            }
            const float progress = t * t * (3 - 2 * t) + slope * t * (1 - t) * (1 - t);
            position = origin + (destination - origin) * progress;
        }

    private:
        struct Sample { int x; std::uint32_t time; };
        Sample history[8]{};
        int samples{}, start_x{}, start_y{};
        bool dragging{}, vertical{};
        float origin{}, destination{}, duration{}, slope{};
        std::uint32_t started{};

        void sample(int x, std::uint32_t now)
        {
            while (samples && (samples == 8 || now - history[0].time > 80))
            {
                --samples;
                for (int i = 0; i < samples; ++i) history[i] = history[i + 1];
            }
            if (samples && now == history[samples - 1].time) --samples;
            history[samples++] = {x, now};
        }
    };
}

#ifndef FACTORY_ROUND_CAROUSEL_HOST_TEST
#include "page_common.h"
#include "../assets/image/app_icons.h"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <atomic>
#include <cstdlib>
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <esp_netif_sntp.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lvgl_page_manager.h>
#include <src/misc/cache/instance/lv_image_cache.h>
#include <services/wifi_control.h>
#include <services/bluetooth_control.h>
#include <services/service_context.hpp>

namespace factory::ui
{
    namespace
    {
        constexpr char kTag[] = "factory_round_home";
        constexpr std::size_t kAppCount = 9;
        constexpr std::uint32_t kHomeTimerPeriodMs = 1000;
        constexpr std::uint32_t kTimeSyncRetryMs = 60000;
        constexpr int kIconBandTop = 90;
        constexpr int kIconBandHeight = 136;
        std::size_t s_selected_app{};
        HomeCarousel s_carousel;
        lv_timer_t *s_motion_timer{};
        struct AppMotion
        {
            bool active{};
            uint32_t started{}, frames{}, wait_start{}, wait_ms{};
            uint32_t render_start{}, render_ms{}, flush_start{}, flush_ms{};
        } s_app_motion;
        lv_obj_t *s_icon_band{};
        lv_obj_t *s_side_names[2]{};
        lv_obj_t *s_side_descriptions[2]{};
        lv_obj_t *s_app_name{};
        lv_obj_t *s_app_description{};
        lv_obj_t *s_app_dots[kAppCount]{};
        lv_obj_t *s_battery_arc{};
        lv_obj_t *s_wifi_arc{};
        lv_obj_t *s_bluetooth_arc{};
        lv_obj_t *s_battery_arc_label{};
        lv_obj_t *s_wifi_arc_label{};
        lv_obj_t *s_bluetooth_arc_label{};
        lv_obj_t *s_status_time_label{};
        lv_obj_t *s_status_date_label{};
        std::atomic_bool s_connectivity_dirty{true};
        constexpr int kBatteryStart = 215;
        constexpr int kBatteryEnd = 251;
        constexpr int kBatteryFull = 10000; // Hundredths of a percent.
        constexpr int kChargeDropCount = 4;
        constexpr int kChargeDropPeriodMs = 960;
        struct ChargeDrop
        {
            std::uint32_t started{};
            float dx{}, dy{};
            int diameter{};
            lv_area_t area{};
            lv_opa_t opacity{};
        };
        ChargeDrop s_charge_drops[kChargeDropCount]{};
        lv_timer_t *s_charge_timer{};
        // 0: idle, 1: synchronizing, 2: synchronized.
        std::atomic<int> s_time_sync_state{0};
        std::uint32_t s_next_time_sync_ms{};

        void connectivityEvent(void *)
        {
            s_connectivity_dirty.store(true, std::memory_order_release);
        }

        void timeSyncTask(void *)
        {
            esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
            esp_err_t result = esp_netif_sntp_init(&config);
            if (result == ESP_OK)
            {
                result = ESP_ERR_TIMEOUT;
                for (int attempt = 0; attempt < 5; ++attempt)
                {
                    result = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(2000));
                    if (result == ESP_OK ||
                        (result != ESP_ERR_TIMEOUT && result != ESP_ERR_NOT_FINISHED))
                        break;
                }
                esp_netif_sntp_deinit();
            }
            if (result == ESP_OK && setenv("TZ", "CST-8", 1) == 0)
            {
                tzset();
                s_time_sync_state.store(2, std::memory_order_release);
                ESP_LOGI(kTag, "Time synchronized over Wi-Fi");
            }
            else
            {
                s_time_sync_state.store(0, std::memory_order_release);
                ESP_LOGW(kTag, "Time synchronization failed: %s", esp_err_to_name(result));
            }
            vTaskDelete(nullptr);
        }

        void startTimeSyncIfConnected()
        {
            if (!wifi_control_is_connected() || s_time_sync_state.load(std::memory_order_acquire) != 0)
                return;
            const std::uint32_t now = lv_tick_get();
            if (static_cast<std::int32_t>(now - s_next_time_sync_ms) < 0)
                return;
            s_next_time_sync_ms = now + kTimeSyncRetryMs;
            s_time_sync_state.store(1, std::memory_order_release);
            if (xTaskCreate(timeSyncTask, "home_sntp", 3072, nullptr, 3, nullptr) != pdPASS)
            {
                s_time_sync_state.store(0, std::memory_order_release);
                ESP_LOGW(kTag, "Time synchronization task creation failed");
            }
        }

        typedef struct
        {
            const char *name;
            const char *description;
            const lv_image_dsc_t *icon;
            const lv_image_dsc_t *center_icon;
            PageType page;
            bool navigable;
        } home_app_t;

        static const home_app_t s_home_apps[] = {
            {"Music", "Play audio", &dotted_music_100, &dotted_music_100, PAGE_MUSIC, true},
            {"Record", "Voice memo", &dotted_microphone_100, &dotted_microphone_100, PAGE_RECORD, true},
            {"Camera", "Take photos", &dotted_camera_100, &dotted_camera_100, PAGE_CAMERA, true},
            {"Lora", "Radio link", &dotted_lora_100, &dotted_lora_100, PAGE_LORA, true},
            {"Weather", "Local forecast", &dotted_weather_100, &dotted_weather_100, PAGE_WEATHER, true},
            {"Calculator", "Quick calculations", &dotted_calculator_100, &dotted_calculator_100, PAGE_CALCULATOR, true},
            {"BLE Radar", "Nearby signals", &dotted_radar_100, &dotted_radar_100, PAGE_BLE_RADAR, true},
            {"File", "Browse files", &dotted_files_100, &dotted_files_100, PAGE_FILE, true},
            {"Set", "Preferences", &dotted_set_100, &dotted_set_100, PAGE_SET, true},
        };
        static_assert(sizeof(s_home_apps) / sizeof(s_home_apps[0]) == kAppCount);

        constexpr int kIconSizes[] = {80, 84, 88, 92, 96, 100};
        constexpr int kLargest = sizeof(kIconSizes) / sizeof(kIconSizes[0]) - 1;
        lv_image_dsc_t s_masks[kAppCount][kLargest + 1]{};
        std::uint8_t *s_small_icons{};

        void prepareIconMasks()
        {
            std::size_t bytes = 0;
            for (int level = 0; level < kLargest; ++level)
                bytes += kIconSizes[level] * kIconSizes[level];
            s_small_icons = static_cast<std::uint8_t *>(heap_caps_malloc(
                kAppCount * bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
            if (!s_small_icons) return;
            auto *out = s_small_icons;
            for (std::size_t i = 0; i < kAppCount; ++i)
            {
                const auto &src = *s_home_apps[i].icon;
                if (src.header.cf != LV_COLOR_FORMAT_RGB565A8 || src.header.w != 100 ||
                    src.header.h != 100 || src.data_size != 30000)
                    continue;
                const auto *alpha = src.data + 20000;
                for (int level = 0; level <= kLargest; ++level)
                {
                    auto &mask = s_masks[i][level];
                    const int size = kIconSizes[level];
                    mask.header.magic = LV_IMAGE_HEADER_MAGIC;
                    mask.header.cf = LV_COLOR_FORMAT_A8;
                    mask.header.w = mask.header.h = mask.header.stride = size;
                    mask.data_size = size * size;
                    mask.data = level == kLargest ? alpha : out;
                    if (level == kLargest) continue;

                    // Bilinear sample at pixel centers with eight fractional bits.
                    int coord[100];
                    for (int n = 0; n < size; ++n)
                        coord[n] = (2 * n + 1) * 128 * 100 / size - 128;
                    for (int y = 0; y < size; ++y)
                    {
                        const int fy = coord[y] & 255;
                        const auto *row = alpha + (coord[y] >> 8) * 100;
                        for (int x = 0; x < size; ++x)
                        {
                            const auto *p = row + (coord[x] >> 8);
                            const int fx = coord[x] & 255;
                            const int a = p[0] * (256 - fx) + p[1] * fx;
                            const int b = p[100] * (256 - fx) + p[101] * fx;
                            *out++ = (a * (256 - fy) + b * fy + 32768) >> 16;
                        }
                    }
                }
            }
        }

        void setStatusText(lv_obj_t *label, const char *text)
        {
            // lv_label_set_text invalidates even when the string is unchanged.
            // These rotated labels otherwise redraw most of the home screen.
            if (std::strcmp(lv_label_get_text(label), text) != 0)
                lv_label_set_text(label, text);
        }

        void setStatusArcColor(lv_obj_t *arc, std::uint32_t color)
        {
            const lv_color_t value = lv_color_hex(color);
            if (!lv_color_eq(lv_obj_get_style_arc_color(arc, LV_PART_INDICATOR), value))
                lv_obj_set_style_arc_color(arc, value, LV_PART_INDICATOR);
        }

        void setDotOpacity(std::size_t index, lv_opa_t opacity)
        {
            if (lv_obj_get_style_bg_opa(s_app_dots[index], LV_PART_MAIN) != opacity)
                lv_obj_set_style_bg_opa(s_app_dots[index], opacity, 0);
        }

        void updateStatusTime()
        {
            if (s_status_time_label == nullptr || s_status_date_label == nullptr)
                return;

            std::time_t now = std::time(nullptr);
            std::tm local_time{};
#if defined(_WIN32)
            localtime_s(&local_time, &now);
#else
            localtime_r(&now, &local_time);
#endif

            if (local_time.tm_year + 1900 < 2024)
            {
                setStatusText(s_status_time_label, "--:--");
                setStatusText(s_status_date_label, "-- -- --");
                return;
            }

            char time_text[16]{};
            char date_text[64]{};
            std::strftime(time_text, sizeof(time_text), "%H:%M", &local_time);
            std::strftime(date_text, sizeof(date_text), "%y-%m-%d", &local_time);
            setStatusText(s_status_time_label, time_text);
            setStatusText(s_status_date_label, date_text);
        }

        void updateStatusIndicators()
        {
            if (!s_connectivity_dirty.exchange(false, std::memory_order_acq_rel))
                return;

            const bool wifi_enabled = wifi_control_is_enabled();
            const bool wifi_connected = wifi_enabled && wifi_control_is_connected();
            setStatusText(s_wifi_arc_label, !wifi_enabled ? "WI-FI OFF" :
                          wifi_connected ? "WI-FI ON" : "WI-FI WAIT");
            lv_arc_set_value(s_wifi_arc, wifi_enabled ? 100 : 0);
            setStatusArcColor(s_wifi_arc, wifi_connected ? UI_COLOR_WIFI_CONNECTED : BG_COLOR_WHITE);

            const bool bluetooth_enabled = bluetooth_control_is_enabled();
            const bool bluetooth_connected = bluetooth_control_is_connected();
            setStatusText(s_bluetooth_arc_label,
                          bluetooth_connected ? "BLE ON" :
                          bluetooth_control_scan_is_active() ? "BLE SCAN" :
                          bluetooth_enabled ? "BLE ON" : "BLE OFF");
            lv_arc_set_value(s_bluetooth_arc, bluetooth_enabled ? 100 : 0);
            setStatusArcColor(s_bluetooth_arc,
                              bluetooth_enabled ? UI_COLOR_BLE_ENABLED : BG_COLOR_WHITE);
        }

        // LVGL draws arcs in whole degrees (~6 pixels here). Extend the last
        // degree with a short rounded stroke at the interpolated endpoint.
        void drawBatteryTip(lv_event_t *event)
        {
            auto *arc = lv_event_get_target_obj(event);
            const int angle = lv_arc_get_value(arc) * (kBatteryEnd - kBatteryStart);
            if (angle <= 0 || angle % kBatteryFull == 0)
                return;

            lv_area_t bounds;
            lv_obj_get_coords(arc, &bounds);
            lv_draw_line_dsc_t line;
            lv_draw_line_dsc_init(&line);
            line.color = lv_obj_get_style_arc_color(arc, LV_PART_INDICATOR);
            line.width = lv_obj_get_style_arc_width(arc, LV_PART_INDICATOR);
            line.round_start = line.round_end = true;
            const int radius = lv_area_get_width(&bounds) / 2;
            const auto point = [&](float degrees) {
                const float radians = degrees * (3.14159265f / 180.0f);
                const float r = radius - line.width * 0.5f;
                return lv_point_precise_t{
                    bounds.x1 + radius + static_cast<int>(std::lround(r * std::cos(radians))),
                    bounds.y1 + radius + static_cast<int>(std::lround(r * std::sin(radians)))};
            };
            line.p1 = point(kBatteryStart + angle / kBatteryFull);
            line.p2 = point(kBatteryStart + static_cast<float>(angle) / kBatteryFull);
            lv_draw_line(lv_event_get_layer(event), &line);
        }

        void chargeFrame(lv_timer_t *)
        {
            auto *root = lv_obj_get_parent(s_battery_arc);
            const auto now = lv_tick_get();
            for (int i = 0; i < kChargeDropCount; ++i)
            {
                auto &drop = s_charge_drops[i];
                if (drop.opacity) lv_obj_invalidate_area(root, &drop.area);
                auto age = now - drop.started;
                if (age >= kChargeDropPeriodMs)
                {
                    age %= kChargeDropPeriodMs;
                    drop.started = now - age;
                    // Give each drop its own sector so neighboring paths stay apart.
                    const float sector = (kBatteryEnd - kBatteryStart) / float(kChargeDropCount);
                    const float degrees = kBatteryStart + sector * (i + lv_rand(12, 88) * 0.01f);
                    const float radians = degrees * (3.14159265f / 180.f);
                    drop.dx = std::cos(radians);
                    drop.dy = std::sin(radians);
                    drop.diameter = lv_rand(4, 8);
                }

                // Travel from beyond the 360 px rim to the 335 px arc centerline.
                const float t = age / float(kChargeDropPeriodMs);
                const float radius = 366.f - 31.f * t * (0.65f + 0.35f * t);
                const float scale = std::clamp((radius - 335.f) / (5.f + drop.diameter * 0.5f), 0.f, 1.f);
                const int size = static_cast<int>(std::lround(drop.diameter * scale));
                drop.opacity = size ? static_cast<lv_opa_t>(255 * scale) : 0;
                if (!drop.opacity) continue;
                const int x = static_cast<int>(std::lround(360.f + drop.dx * radius - size * 0.5f));
                const int y = static_cast<int>(std::lround(360.f + drop.dy * radius - size * 0.5f));
                drop.area = {x, y, x + size - 1, y + size - 1};
                lv_obj_invalidate_area(root, &drop.area);
            }
        }

        void drawChargeDrops(lv_event_t *event)
        {
            if (!s_charge_timer) return;
            lv_draw_rect_dsc_t ball;
            lv_draw_rect_dsc_init(&ball);
            ball.radius = LV_RADIUS_CIRCLE;
            ball.bg_color = lv_color_hex(BG_COLOR_CHARGING);
            for (const auto &drop : s_charge_drops)
            {
                if (!drop.opacity) continue;
                ball.bg_opa = drop.opacity;
                lv_draw_rect(lv_event_get_layer(event), &ball, &drop.area);
            }
        }

        void stopChargeAnimation()
        {
            if (!s_charge_timer) return;
            lv_timer_delete(s_charge_timer);
            s_charge_timer = nullptr;
            for (auto &drop : s_charge_drops)
            {
                if (drop.opacity) lv_obj_invalidate_area(lv_obj_get_parent(s_battery_arc), &drop.area);
                drop = {};
            }
            setStatusArcColor(s_battery_arc, BG_COLOR_WHITE);
            lv_obj_set_style_arc_opa(s_battery_arc, LV_OPA_50, LV_PART_MAIN);
        }

        void updateStatusBattery()
        {
            auto *board = factory::services::board();
            std::uint8_t percent{};
            pdl::charge::Axp517PowerStatus status{};
            const bool valid = board && board->isPowerInitialized() &&
                               board->readBatteryPercentage(percent) == ESP_OK && percent <= 100;
            const bool charging = valid && board->readPowerStatus(status) == ESP_OK &&
                                  pdl::charge::isBatteryCharging(status);
            char label[24]{};
            if (valid)
                std::snprintf(label, sizeof(label), "BATTERY %d%%", percent);
            else
                std::snprintf(label, sizeof(label), "BATTERY --%%");
            setStatusText(s_battery_arc_label, label);
            lv_arc_set_value(s_battery_arc, valid ? percent * 100 : 0);
            if (!charging || percent == 100)
            {
                stopChargeAnimation();
                return;
            }

            if (s_charge_timer) return;
            s_charge_timer = lv_timer_create(chargeFrame, LV_DEF_REFR_PERIOD, nullptr);
            if (!s_charge_timer) return;
            setStatusArcColor(s_battery_arc, BG_COLOR_CHARGING);
            lv_obj_set_style_arc_opa(s_battery_arc, LV_OPA_COVER, LV_PART_MAIN);
            const auto now = lv_tick_get();
            for (int i = 0; i < kChargeDropCount; ++i)
                s_charge_drops[i].started = now - kChargeDropPeriodMs - i * kChargeDropPeriodMs / kChargeDropCount;
            chargeFrame(s_charge_timer);
        }

        void homePageTimer(Page *)
        {
            updateStatusTime();
            updateStatusIndicators();
            if (!s_carousel.pressed && !s_carousel.moving)
            {
                updateStatusBattery();
                startTimeSyncIfConnected();
            }
        }

        lv_obj_t *homeObject(lv_obj_t *parent, int x, int y, int width, int height,
                             std::uint32_t color = BG_COLOR_HOME_SURFACE, lv_opa_t opacity = LV_OPA_TRANSP)
        {
            lv_obj_t *object = lv_obj_create(parent);
            lv_obj_remove_style_all(object);
            lv_obj_set_pos(object, x, y);
            lv_obj_set_size(object, width, height);
            lv_obj_set_style_bg_color(object, lv_color_hex(color), 0);
            lv_obj_set_style_bg_opa(object, opacity, 0);
            lv_obj_remove_flag(object, static_cast<lv_obj_flag_t>(
                LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
            lv_obj_add_flag(object, LV_OBJ_FLAG_GESTURE_BUBBLE);
            return object;
        }

        lv_obj_t *homeLabel(lv_obj_t *parent, const char *text, const lv_font_t *font,
                            int x, int y, int width, lv_opa_t opacity = LV_OPA_COVER)
        {
            lv_obj_t *label = page_ui_label(parent, text, font, BG_COLOR_WHITE);
            lv_obj_set_pos(label, x, y);
            lv_obj_set_width(label, width);
            lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_set_style_text_opa(label, opacity, 0);
            lv_obj_remove_flag(label, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_flag(label, LV_OBJ_FLAG_GESTURE_BUBBLE);
            return label;
        }

        int wrapApp(int index)
        {
            return HomeCarousel::wrap(index, kAppCount);
        }

        // Draw the whole moving row in one fixed area. DIRECT mode can skip
        // copying the previous frame's dirty region when the areas coincide.
        void drawAppIcons(lv_event_t *event)
        {
            constexpr int centers_x[] = {-100, 109, 360, 612, 820};
            constexpr int centers_y[] = {140, 140, 176, 140, 140};
            lv_area_t band;
            lv_obj_get_coords(s_icon_band, &band);
            const float position = s_carousel.position / HomeCarousel::pitch;
            const int first = static_cast<int>(std::floor(position)) - 1;
            for (int slot = first; slot < first + 4; ++slot)
            {
                const float offset = slot - position;
                const float distance = std::abs(offset);
                if (distance >= 2.f) continue;
                const int segment = static_cast<int>(std::floor(offset)) + 2;
                const float fraction = offset + 2.f - segment;
                const auto interpolate = [&](const int *coordinates) {
                    return static_cast<int>(std::lround(coordinates[segment] +
                        (coordinates[segment + 1] - coordinates[segment]) * fraction));
                };
                const int index = wrapApp(slot);
                const float focus = std::max(0.f, 1.f - distance);
                const int level = static_cast<int>(std::lround(focus * kLargest));
                const auto &mask = s_masks[index][level];
                const int size = mask.data ? kIconSizes[level] : 100;
                const int x = band.x1 + interpolate(centers_x) - size / 2;
                const int y = band.y1 - kIconBandTop + interpolate(centers_y) - size / 2;
                if (x + size <= band.x1 || x > band.x2) continue;

                lv_draw_image_dsc_t dsc;
                lv_draw_image_dsc_init(&dsc);
                dsc.src = mask.data ? &mask : s_home_apps[index].icon;
                dsc.recolor = lv_color_mix(lv_color_hex(UI_COLOR_INK), lv_color_hex(BG_COLOR_WHITE),
                                           static_cast<uint8_t>(255 * focus));
                dsc.recolor_opa = LV_OPA_COVER;
                if (!mask.data)
                {
                    dsc.pivot = {50, 50};
                    dsc.scale_x = dsc.scale_y = (256 * kIconSizes[level] + 50) / 100;
                }
                if (distance > 1.f) dsc.opa = static_cast<lv_opa_t>(255 * (2.f - distance));
                const lv_area_t area{x, y, x + size - 1, y + size - 1};
                lv_draw_image(lv_event_get_layer(event), &dsc, &area);
            }
        }

        void updateApps()
        {
            const std::size_t indices[] = {
                (s_selected_app + kAppCount - 1) % kAppCount,
                s_selected_app, (s_selected_app + 1) % kAppCount};
            for (std::size_t side = 0; side < 2; ++side)
            {
                const auto &app = s_home_apps[indices[side == 0 ? 0 : 2]];
                lv_label_set_text_static(s_side_names[side], app.name);
                lv_label_set_text_static(s_side_descriptions[side], app.description);
            }
            lv_label_set_text_static(s_app_name, s_home_apps[s_selected_app].name);
            lv_label_set_text_static(s_app_description, s_home_apps[s_selected_app].description);
            for (std::size_t index = 0; index < kAppCount; ++index)
                setDotOpacity(index, index == s_selected_app ? LV_OPA_COVER : LV_OPA_40);
        }

        void showPosition()
        {
            const std::size_t selected = wrapApp(s_carousel.nearest());
            if (selected != s_selected_app)
            {
                s_selected_app = selected;
                updateApps();
            }
            lv_obj_invalidate(s_icon_band);
        }

        void beginMotion()
        {
            if (s_app_motion.active) return;
            s_app_motion = {};
            s_app_motion.active = true;
            s_app_motion.started = lv_tick_get();
        }

        void trackMotion(lv_event_t *event)
        {
            if (!s_app_motion.active) return;
            switch (lv_event_get_code(event))
            {
            case LV_EVENT_FLUSH_WAIT_START:
                s_app_motion.wait_start = lv_tick_get();
                break;
            case LV_EVENT_FLUSH_WAIT_FINISH:
                s_app_motion.wait_ms += lv_tick_elaps(s_app_motion.wait_start);
                break;
            case LV_EVENT_RENDER_START:
                s_app_motion.render_start = lv_tick_get();
                break;
            case LV_EVENT_RENDER_READY:
                s_app_motion.render_ms += lv_tick_elaps(s_app_motion.render_start);
                break;
            case LV_EVENT_FLUSH_START:
                s_app_motion.flush_start = lv_tick_get();
                break;
            case LV_EVENT_FLUSH_FINISH:
                s_app_motion.flush_ms += lv_tick_elaps(s_app_motion.flush_start);
                if (lv_display_flush_is_last(lv_display_get_default())) ++s_app_motion.frames;
                break;
            default: break;
            }
        }

        void finishMotion()
        {
            if (s_motion_timer) lv_timer_pause(s_motion_timer);
            if (!s_app_motion.active) return;
            s_app_motion.active = false;
            // Rebase only when stationary so repeated swipes retain pixel precision.
            s_carousel.position = s_selected_app * HomeCarousel::pitch;
            const auto elapsed = lv_tick_elaps(s_app_motion.started);
            ESP_LOGI(kTag, "Swipe: %u frames in %u ms (%u fps), wait %u ms, render %u ms (flush %u ms)",
                     unsigned(s_app_motion.frames), unsigned(elapsed),
                     unsigned(elapsed ? s_app_motion.frames * 1000 / elapsed : 0),
                     unsigned(s_app_motion.wait_ms), unsigned(s_app_motion.render_ms),
                     unsigned(s_app_motion.flush_ms));
        }

        void motionTick(lv_timer_t *)
        {
            s_carousel.tick(lv_tick_get());
            showPosition();
            if (!s_carousel.moving) finishMotion();
        }

        void runMotion()
        {
            if (!s_carousel.moving)
            {
                if (s_app_motion.active) showPosition();
                finishMotion();
                return;
            }
            beginMotion();
            if (s_motion_timer)
            {
                lv_timer_resume(s_motion_timer);
                lv_timer_ready(s_motion_timer);
            }
            else
            {
                s_carousel.finish();
                showPosition();
                finishMotion();
            }
        }

        void carouselTouch(lv_event_t *event)
        {
            const auto code = lv_event_get_code(event);
            const auto now = lv_tick_get();
            if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST)
            {
                s_carousel.release(now, code == LV_EVENT_PRESS_LOST);
                runMotion();
                return;
            }
            auto *input = lv_event_get_indev(event);
            if (!input || lv_indev_get_type(input) != LV_INDEV_TYPE_POINTER) return;
            lv_point_t point;
            lv_indev_get_point(input, &point);
            if (code == LV_EVENT_PRESSED)
            {
                if (s_motion_timer) lv_timer_pause(s_motion_timer);
                s_carousel.press(point.x, point.y, now);
                return;
            }
            const float previous = s_carousel.position;
            s_carousel.drag(point.x, point.y, now);
            if (s_carousel.position != previous)
            {
                beginMotion();
                showPosition();
            }
        }

        void bindCarouselTouch(lv_obj_t *object)
        {
            lv_obj_add_flag(object, LV_OBJ_FLAG_PRESS_LOCK);
            for (auto code : {LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST})
                lv_obj_add_event_cb(object, carouselTouch, code, nullptr);
        }

        void selectApp(int step)
        {
            s_carousel.settle(s_carousel.nearest() + step, 0, lv_tick_get());
            runMotion();
        }

        void appClicked(lv_event_t *event)
        {
            if (s_carousel.suppress_click || s_carousel.moving) return;
            const auto slot = reinterpret_cast<std::uintptr_t>(lv_event_get_user_data(event));
            const int index = wrapApp(static_cast<int>(s_selected_app) + static_cast<int>(slot) - 1);
            const auto &app = s_home_apps[index];
            if (!app.navigable)
                return;
            const rt_err_t result = ui_page_switch_async(app.page);
            if (result != RT_EOK)
                ESP_LOGE(kTag, "failed to switch to %s (page=%d, err=%d)",
                         app.name, static_cast<int>(app.page), static_cast<int>(result));
        }

        void appDotClicked(lv_event_t *event)
        {
            if (s_carousel.suppress_click || s_carousel.moving) return;
            const auto index = reinterpret_cast<std::uintptr_t>(lv_event_get_user_data(event));
            const int forward = wrapApp(static_cast<int>(index) - static_cast<int>(s_selected_app));
            selectApp(forward <= static_cast<int>(kAppCount / 2) ? forward : forward - static_cast<int>(kAppCount));
        }

        lv_obj_t *createStatusArc(lv_obj_t *parent, int start, int end, bool reverse)
        {
            lv_obj_t *arc = lv_arc_create(parent);
            lv_obj_remove_style_all(arc);
            lv_obj_set_pos(arc, 20, 20);
            lv_obj_set_size(arc, 680, 680);
            lv_arc_set_bg_angles(arc, start, end);
            lv_arc_set_range(arc, 0, 100);
            if (reverse)
                lv_arc_set_mode(arc, LV_ARC_MODE_REVERSE);
            lv_obj_set_style_arc_color(arc, lv_color_hex(BG_COLOR_WHITE), LV_PART_MAIN);
            lv_obj_set_style_arc_opa(arc, LV_OPA_50, LV_PART_MAIN);
            lv_obj_set_style_arc_width(arc, 10, LV_PART_MAIN);
            lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
            lv_obj_set_style_arc_color(arc, lv_color_hex(BG_COLOR_WHITE), LV_PART_INDICATOR);
            lv_obj_set_style_arc_width(arc, 10, LV_PART_INDICATOR);
            lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
            lv_obj_remove_flag(arc, static_cast<lv_obj_flag_t>(
                LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
            return arc;
        }

        lv_obj_t *createStatusArcLabel(lv_obj_t *parent, const char *text,
                                      const lv_font_t *font, int start, int end)
        {
            constexpr double radians = 3.14159265358979323846 / 180.0;
            constexpr double radius = 335.0;
            // Keep the label on the arc midpoint's radial line, inset toward the circle center.
            constexpr double label_radius = radius - 28.0;
            const double middle = (start + end) / 2.0;
            const int width = static_cast<int>(std::lround(radius * (end - start) * radians));
            const int center_x = static_cast<int>(std::lround(360 + label_radius * std::cos(middle * radians)));
            const int center_y = static_cast<int>(std::lround(360 + label_radius * std::sin(middle * radians)));
            lv_obj_t *label = homeLabel(parent, text, font, center_x - width / 2,
                                       center_y - font->line_height / 2, width);
            lv_obj_set_height(label, font->line_height);
            lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_CLIP);
            lv_obj_set_style_transform_pivot_x(label, lv_pct(50), 0);
            lv_obj_set_style_transform_pivot_y(label, lv_pct(50), 0);
            lv_obj_set_style_transform_rotation(label, static_cast<int>((middle - 270.0) * 10), 0);
            return label;
        }

        constexpr int kSlotX[] = {49, 200, 552};

        bool cacheCarousel(lv_obj_t *carousel)
        {
            constexpr int width = 720, height = 352;
            const auto stride = lv_draw_buf_width_to_stride(width, LV_COLOR_FORMAT_RGB888);
            void *pixels = heap_caps_aligned_alloc(LV_DRAW_BUF_ALIGN, stride * height,
                                                   MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!pixels) return false;
            auto *canvas = lv_canvas_create(carousel);
            lv_obj_remove_flag(canvas, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(canvas, [](lv_event_t *e) {
                heap_caps_free(lv_event_get_user_data(e));
            }, LV_EVENT_DELETE, pixels);
            lv_canvas_set_buffer(canvas, pixels, width, height, LV_COLOR_FORMAT_RGB888);
            lv_layer_t layer{};
            lv_canvas_init_layer(canvas, &layer);
            // Match the page gradient at y=184. The opaque canvas lets LVGL
            // skip objects underneath it for all icon-only invalidations.
            const lv_area_t page_area{0, -184, 719, 719 - 184};
            page_ui_draw_gradient(&layer, &page_area);
            auto circle = [&layer](int x, int y, int size, lv_opa_t opacity) {
                lv_draw_rect_dsc_t dsc;
                lv_draw_rect_dsc_init(&dsc);
                dsc.bg_color = lv_color_hex(BG_COLOR_HOME_SURFACE);
                dsc.bg_opa = opacity;
                dsc.radius = LV_RADIUS_CIRCLE;
                const lv_area_t rect{x, y, x + size - 1, y + size - 1};
                lv_draw_rect(&layer, &dsc, &rect);
            };
            circle(kSlotX[0], 80, 120, LV_OPA_30);
            circle(kSlotX[1], 16, 320, LV_OPA_30);
            circle(kSlotX[1] + 40, 56, 240, LV_OPA_70);
            circle(kSlotX[2], 80, 120, LV_OPA_30);
            lv_canvas_finish_layer(canvas, &layer);
            return true;
        }

        void homePageCreate(Page *page)
        {
            if (page == nullptr)
                return;
            lv_obj_t *root = page->root;
            lv_obj_remove_style_all(root);
            lv_obj_set_style_text_font(root, &lv_font_Inter_18pt_Regular_16, 0);
            lv_obj_set_size(root, 720, 720);

            lv_obj_set_style_radius(root, 0, 0);

            lv_obj_set_style_clip_corner(root, false, 0);
            lv_obj_set_style_bg_opa(root, LV_OPA_COVER, 0);
            lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_scrollbar_mode(root, LV_SCROLLBAR_MODE_OFF);

            page_ui_apply_background(root);
            lv_obj_add_event_cb(root, drawChargeDrops, LV_EVENT_DRAW_POST, nullptr);
            bindCarouselTouch(root);

            s_battery_arc = createStatusArc(root, kBatteryStart, kBatteryEnd, false);
            lv_arc_set_range(s_battery_arc, 0, kBatteryFull);
            // LVGL invalidates the knob area even within a single degree.
            lv_obj_set_style_pad_all(s_battery_arc, 8, LV_PART_KNOB);
            lv_obj_add_event_cb(s_battery_arc, drawBatteryTip, LV_EVENT_DRAW_MAIN, nullptr);
            // Leave a visible gap between the two rounded arc caps.
            s_wifi_arc = createStatusArc(root, 289, 304, true);
            s_bluetooth_arc = createStatusArc(root, 310, 325, true);
            s_battery_arc_label = createStatusArcLabel(root, "BATTERY --%", &lv_font_Inter_18pt_Regular_16, kBatteryStart, kBatteryEnd);
            s_wifi_arc_label = createStatusArcLabel(root, "WI-FI OFF", &lv_font_Inter_18pt_Regular_16, 289, 304);
            s_bluetooth_arc_label = createStatusArcLabel(root, "BLE OFF", &lv_font_Inter_18pt_Regular_16, 310, 325);

            s_status_time_label = homeLabel(root, "", &lv_font_Inter_18pt_ExtraBold_64, 240, 54, 240);
            s_status_date_label = homeLabel(root, "", &lv_font_Inter_18pt_Regular_24, 240, 117, 240, LV_OPA_70);

            lv_obj_t *carousel = homeObject(root, 0, 184, 720, 352);
            lv_obj_add_flag(carousel, LV_OBJ_FLAG_CLICKABLE);
            bindCarouselTouch(carousel);
            prepareIconMasks();
            const bool cached = cacheCarousel(carousel);
            ESP_LOGI(kTag, "Home cache: backdrop=%d icons=%d", cached, s_small_icons != nullptr);
            for (std::size_t slot = 0; slot < 3; ++slot)
            {
                const bool center = slot == 1;
                const int size = center ? 320 : 120;
                lv_obj_t *card = homeObject(carousel, kSlotX[slot], center ? 16 : 80,
                                            size, size, BG_COLOR_HOME_SURFACE, cached ? LV_OPA_TRANSP : LV_OPA_30);
                lv_obj_set_style_radius(card, LV_RADIUS_CIRCLE, 0);
                bindCarouselTouch(card);
                lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
                lv_obj_add_event_cb(card, appClicked, LV_EVENT_CLICKED,
                                    reinterpret_cast<void *>(slot));
                if (center && !cached)
                {
                    lv_obj_t *inner = homeObject(card, 40, 40, 240, 240, BG_COLOR_HOME_SURFACE, LV_OPA_70);
                    lv_obj_set_style_radius(inner, LV_RADIUS_CIRCLE, 0);
                }
                if (!center)
                {
                    const std::size_t side = slot == 0 ? 0 : 1;
                    s_side_names[side] = homeLabel(carousel, "", &lv_font_Inter_18pt_Regular_20,
                                                   kSlotX[slot] - 12, 200, 144);
                    s_side_descriptions[side] = homeLabel(carousel, "", &lv_font_Inter_18pt_Thin_16,
                                                          kSlotX[slot] - 12, 228, 144, LV_OPA_60);
                }
            }

            s_icon_band = homeObject(carousel, 0, kIconBandTop, 720, kIconBandHeight);
            lv_obj_add_event_cb(s_icon_band, drawAppIcons, LV_EVENT_DRAW_MAIN, nullptr);

            // Preserve the design's dot size/spacing for all nine apps.
            for (std::size_t index = 0; index < kAppCount; ++index)
            {
                lv_obj_t *hit = homeObject(root, 264 + index * 24, 532, 24, 24);
                lv_obj_add_flag(hit, LV_OBJ_FLAG_CLICKABLE);
                bindCarouselTouch(hit);
                lv_obj_add_event_cb(hit, appDotClicked, LV_EVENT_CLICKED,
                                    reinterpret_cast<void *>(index));
                s_app_dots[index] = homeObject(hit, 7, 7, 10, 10, BG_COLOR_WHITE, LV_OPA_40);
                lv_obj_set_style_radius(s_app_dots[index], LV_RADIUS_CIRCLE, 0);
            }

            lv_obj_t *dock = homeObject(root, 168, 560, 384, 72, BG_COLOR_WHITE, LV_OPA_30);
            lv_obj_set_style_radius(dock, 36, 0);
            lv_obj_add_flag(dock, LV_OBJ_FLAG_CLICKABLE);
            bindCarouselTouch(dock);
            lv_obj_add_event_cb(dock, appClicked, LV_EVENT_CLICKED, reinterpret_cast<void *>(1));
            s_app_name = homeLabel(dock, "", &lv_font_Inter_18pt_ExtraBold_24, 64, 8, 256);
            s_app_description = homeLabel(dock, "", &lv_font_Inter_18pt_Thin_16, 64, 42, 256, LV_OPA_80);
            homeLabel(root, "LILYGO", &lv_font_Inter_18pt_ExtraBold_36, 240, 650, 240);
            s_app_motion = {};
            lv_display_add_event_cb(lv_obj_get_display(root), trackMotion, LV_EVENT_ALL, &s_app_motion);
            s_carousel = {};
            s_carousel.position = s_selected_app * HomeCarousel::pitch;
            s_motion_timer = lv_timer_create(motionTick, LV_DEF_REFR_PERIOD, nullptr);
            if (s_motion_timer) lv_timer_pause(s_motion_timer);
            updateApps();
            updateStatusTime();
            s_connectivity_dirty.store(true, std::memory_order_release);
            (void)wifi_control_set_event_callback(connectivityEvent, nullptr);
            (void)bluetooth_control_set_event_callback(connectivityEvent, nullptr);
            updateStatusIndicators();
            updateStatusBattery();
            startTimeSyncIfConnected();
        }

        void homePageDestroy(Page *)
        {
            stopChargeAnimation();
            if (s_motion_timer) lv_timer_delete(s_motion_timer);
            s_motion_timer = nullptr;
            lv_display_remove_event_cb_with_user_data(lv_display_get_default(), trackMotion, &s_app_motion);
            for (auto &levels : s_masks)
            {
                for (auto &mask : levels)
                {
                    if (mask.data) lv_image_cache_drop(&mask);
                    mask = {};
                }
            }
            heap_caps_free(s_small_icons);
            s_small_icons = nullptr;
            s_app_motion.active = false;
            s_status_time_label = nullptr;
            s_status_date_label = nullptr;
            s_battery_arc = nullptr;
            s_wifi_arc = nullptr;
            s_bluetooth_arc = nullptr;
            s_battery_arc_label = nullptr;
            s_wifi_arc_label = nullptr;
            s_bluetooth_arc_label = nullptr;
            (void)wifi_control_set_event_callback(nullptr, nullptr);
            (void)bluetooth_control_set_event_callback(nullptr, nullptr);
            s_app_name = nullptr;
            s_app_description = nullptr;
            s_icon_band = nullptr;
            for (auto &name : s_side_names) name = nullptr;
            for (auto &description : s_side_descriptions) description = nullptr;
            for (auto &dot : s_app_dots) dot = nullptr;
        }

        void homePageLeave(Page *)
        {
            // The manager already points to the destination, including side-icon taps.
            const Page *next = ui_page_get_current();
            if (next)
            {
                for (std::size_t i = 0; i < kAppCount; ++i)
                {
                    if (s_home_apps[i].page == next->id)
                    {
                        s_selected_app = i;
                        break;
                    }
                }
            }
            (void)ui_page_destroy(PAGE_HOME);
        }

    } // namespace

    void registerHomePage()
    {
        Page page{};
        page.id = PAGE_HOME;
        page.name = "home";
        page.on_create = homePageCreate;
        page.on_destroy = homePageDestroy;
        page.on_leave = homePageLeave;
        page.page_timer = homePageTimer;
        page.timer_interval_ms = kHomeTimerPeriodMs;
        (void)ui_page_register(&page);
    }

} // namespace factory::ui

extern "C" void home_page_register(void)
{
    factory::ui::registerHomePage();
}
#endif // FACTORY_ROUND_CAROUSEL_HOST_TEST
