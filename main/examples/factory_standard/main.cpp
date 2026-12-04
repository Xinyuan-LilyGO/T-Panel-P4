#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <esp_codec_dev.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <esp_wifi.h>
#include <sdmmc_cmd.h>
#include <driver/gpio.h>

#include <bsp/api/board.hpp>
#include <bsp/pins/pins.hpp>
#include <bsp/api/slave_c5.hpp>
#include <ui/core/standard_lvgl_port.hpp>
#include <ui/core/status_bar.h>
#include <ui/core/ui.h>
#include <app/services/bluetooth_control.h>
#include <app/services/service_context.hpp>

#define YOUR_WIFI_SSID "YourWiFiSSID"
#define YOUR_WIFI_PASSWORD "YourWiFiPassword"

namespace
{
    using bsp::t_panel_p4_standard::AudioCodecChip;
    using bsp::t_panel_p4_standard::AudioMicrophoneGain;
    using bsp::t_panel_p4_standard::AudioWordLength;
    using bsp::t_panel_p4_standard::Board;
    using bsp::t_panel_p4_standard::MusicEvent;
    using bsp::t_panel_p4_standard::MusicEventType;
    using bsp::t_panel_p4_standard::MusicPlaybackConfig;
    using bsp::t_panel_p4_standard::MusicState;

    constexpr char kTag[] = "factory";
    constexpr TickType_t kButtonPollPeriod = pdMS_TO_TICKS(20);
    constexpr TickType_t kButtonDebounceTime = pdMS_TO_TICKS(60);

    struct Application
    {
        bsp::t_panel_p4_standard::Board board;
        bsp::Esp32c5Slave *esp32c5{};
        bsp::Esp32c5WifiStationConfig wifi_config{};
        bool wifi_config_valid{};
        esp_err_t axp517_result{ESP_ERR_INVALID_STATE};
        esp_err_t wifi_result{ESP_ERR_INVALID_STATE};
        esp_err_t lora_result{ESP_ERR_INVALID_STATE};
        esp_err_t camera_result{ESP_ERR_INVALID_STATE};
        esp_err_t esp32c5_result{ESP_ERR_INVALID_STATE};
        esp_err_t sd_card_result{ESP_ERR_INVALID_STATE};
        esp_err_t audio_result{ESP_ERR_INVALID_STATE};
    };

    Application application;

    void provideStatusBarCallback(status_info_t *status, void *context);

    void logHeapSnapshot(const char *stage)
    {
        struct HeapType
        {
            const char *name;
            std::uint32_t capabilities;
        };
        constexpr HeapType heap_types[] = {
            {"INTERNAL", MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT},
            {"DMA", MALLOC_CAP_DMA | MALLOC_CAP_8BIT},
            {"SPIRAM", MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT},
        };

        ESP_LOGI(kTag, "heap snapshot: %s", stage);
        for (const HeapType &heap : heap_types)
        {
            const std::uint32_t total = heap_caps_get_total_size(heap.capabilities);
            const std::uint32_t free = heap_caps_get_free_size(heap.capabilities);
            const std::uint32_t used = total > free ? total - free : 0;
            // Print tenths of a percent using integer arithmetic; this avoids
            // requiring printf floating-point support in ESP-IDF.
            const std::uint32_t usage_tenths = total != 0
                                                   ? static_cast<std::uint32_t>(
                                                         (static_cast<std::uint64_t>(used) * 1000U) / total)
                                                   : 0;
            ESP_LOGI(kTag,
                     "  %-8s total=%u, free=%u, used=%u, usage=%u.%u%%, largest=%u, minimum=%u",
                     heap.name,
                     total,
                     free,
                     used,
                     usage_tenths / 10U,
                     usage_tenths % 10U,
                     heap_caps_get_largest_free_block(heap.capabilities),
                     heap_caps_get_minimum_free_size(heap.capabilities));
        }
    }

    void heapMonitorTask(void *argument)
    {
        (void)argument;
        for (;;)
        {
            logHeapSnapshot("runtime (every 5s)");
            vTaskDelay(pdMS_TO_TICKS(5000));
        }
    }

    void logDeviceResult(const char *name, esp_err_t result)
    {
        if (result == ESP_OK)
        {
            ESP_LOGI(kTag, "%s initialization: OK", name);
        }
        else
        {
            ESP_LOGE(
                kTag,
                "%s initialization: FAILED (%s)",
                name,
                esp_err_to_name(result));
        }
    }

    void provideStatusBar(Application &app, status_info_t &status)
    {
        const bsp::Esp32c5Status wifi_status =
            app.esp32c5 != nullptr ? app.esp32c5->status() : bsp::Esp32c5Status{};
        status.wifi_connected = wifi_status.wifi_connected;
        status.wifi_rssi_dbm = -127;
        if (status.wifi_connected)
        {
            wifi_ap_record_t ap_info{};
            if (app.esp32c5 != nullptr && app.esp32c5->stationAccessPoint(ap_info) == ESP_OK)
                status.wifi_rssi_dbm = ap_info.rssi;
        }
        status.bluetooth_enabled = bluetooth_control_is_enabled();
        status.bluetooth_connected = bluetooth_control_is_connected();
        status.bluetooth_scanning = bluetooth_control_scan_is_active();
        status.battery_percent = -1;
        status.battery_charging = false;

        if (app.board.isPowerInitialized())
        {
            std::uint8_t battery_percent{};
            if (app.board.readBatteryPercentage(battery_percent) == ESP_OK)
                status.battery_percent = battery_percent;

            pdl::charge::Axp517PowerStatus power_status{};
            if (app.board.readPowerStatus(power_status) == ESP_OK)
                status.battery_charging = pdl::charge::isBatteryCharging(power_status);
        }
    }

    [[maybe_unused]] void provideStatusBarCallback(status_info_t *status, void *context)
    {
        if (status == nullptr || context == nullptr)
            return;
        provideStatusBar(*static_cast<Application *>(context), *status);
    }

    void initializeDevices(Application &app)
    {
        app.axp517_result = app.board.isPowerInitialized()
                                ? ESP_OK
                                : ESP_ERR_INVALID_STATE;
        logDeviceResult("AXP517", app.axp517_result);

        app.sd_card_result = app.board.isSdCardInitialized()
                                 ? ESP_OK
                                 : ESP_ERR_INVALID_STATE;
        logDeviceResult("SD card", app.sd_card_result);

        app.lora_result = app.board.isLoraInitialized()
                              ? ESP_OK
                              : ESP_ERR_INVALID_STATE;
        logDeviceResult("LoRa LR2021", app.lora_result);
        app.camera_result = app.board.isCameraInitialized()
                                ? ESP_OK
                                : ESP_ERR_INVALID_STATE;
        logDeviceResult("camera OV2710", app.camera_result);

        app.audio_result = app.board.isAudioInitialized()
                               ? ESP_OK
                               : ESP_ERR_INVALID_STATE;
        if (app.audio_result == ESP_OK)
        {
            auto audio_config = app.board.audioConfig();
            // Two microphones use ordinary stereo PCM, without appended DAC reference slots.
            audio_config.no_dac_reference = true;
            app.audio_result = app.board.reconfigureAudio(audio_config);
            if (app.audio_result == ESP_OK)
                app.audio_result = app.board.setAudioCaptureEnabled(false);
        }
        logDeviceResult("audio ES8389", app.audio_result);

        // ESP32-C5 is initialized by Board::initialize(); the application owns
        // only the Wi-Fi and Bluetooth operations that run after startup.
        app.esp32c5_result = app.esp32c5 != nullptr && app.esp32c5->isInitialized()
                                 ? ESP_OK
                                 : (app.esp32c5 != nullptr
                                        ? app.esp32c5->status().last_error
                                        : ESP_ERR_INVALID_STATE);
        logDeviceResult("ESP32-C5 SDIO", app.esp32c5_result);

        ESP_LOGI(
            kTag,
            "device initialization summary: AXP517=%s, LORA=%s, ESP32-C5=%s, WIFI=%s, camera=%s, SD=%s, ES8389=%s",
            esp_err_to_name(app.axp517_result),
            esp_err_to_name(app.lora_result),
            esp_err_to_name(app.esp32c5_result),
            esp_err_to_name(app.wifi_result),
            esp_err_to_name(app.camera_result),
            esp_err_to_name(app.sd_card_result),
            esp_err_to_name(app.audio_result));

        if (app.esp32c5_result == ESP_OK)
        {
            bsp::Esp32c5CoprocessorInfo info{};
            const esp_err_t info_result = app.esp32c5->coprocessorInfo(info);
            if (info_result == ESP_OK)
            {
                ESP_LOGI(
                    kTag,
                    "ESP32-C5 firmware: %lu.%lu.%lu, project=%s, IDF=%s",
                    static_cast<unsigned long>(info.firmware.major),
                    static_cast<unsigned long>(info.firmware.minor),
                    static_cast<unsigned long>(info.firmware.patch),
                    info.project_name.data(),
                    info.idf_version.data());
            }
            else
            {
                ESP_LOGE(
                    kTag,
                    "ESP32-C5 compatibility query failed: %s",
                    esp_err_to_name(info_result));
            }

            const esp_err_t wifi_config_result =
                bsp::Esp32c5Slave::makeWifiStationConfig(
                    "xinyuandianzi",
                    "AA15994823428",
                    app.wifi_config);
            if (wifi_config_result == ESP_OK)
            {
                app.wifi_config.automatic_reconnect = true;
                app.wifi_config.maximum_reconnect_attempts = 5;
                app.wifi_config_valid = true;
                app.wifi_result = app.esp32c5->startWifiStation(app.wifi_config);
            }
            else
            {
                app.wifi_result = wifi_config_result;
            }
            logDeviceResult("Wi-Fi station", app.wifi_result);
        }
    }
}

extern "C" void app_main(void)
{
    logHeapSnapshot("before board initialize");

    const esp_err_t board_result = application.board.initialize(); // Initializes all default peripherals
    logDeviceResult("board peripherals", board_result);

    const esp_err_t backlight_result = application.board.setBacklightBrightness(50);
    logDeviceResult("LCD backlight", backlight_result);

    application.esp32c5 = application.board.esp32c5();
    initializeDevices(application);

    factory::services::set_context(application.board, *application.esp32c5,
                                   &application.board.esp32c5Config(),
                                   &application.wifi_config,
                                   &application.wifi_config_valid,
                                   &application.esp32c5_result);
    const esp_err_t lvgl_result = factory::ui::initializeStandardLvgl(application.board);
    logDeviceResult("LVGL display", lvgl_result);
    if (lvgl_result == ESP_OK)
    {
        const esp_err_t ui_result = factory_ui_start();
        logDeviceResult("factory UI", ui_result);
    }
    else
    {
        ESP_LOGW(kTag, "factory UI not started because LVGL initialization failed");
    }
    logHeapSnapshot("after initializeStandardLvgl");
    if (lvgl_result == ESP_OK)
        status_bar_start_monitor(provideStatusBarCallback, &application);
}
