/* Settings-page actions live in this service so main.cpp only owns startup. */
#include "set_control.hpp"
#include "service_context.hpp"

#include <array>
#include <cstdint>
#include <cstdio>

#include <esp_codec_dev.h>
#include <esp_log.h>
#include <esp_vfs_fat.h>
#include <sdmmc_cmd.h>

#include <bsp/api/board.hpp>
#include <bsp/api/slave_c5.hpp>
#include <ui/core/round_lvgl_port.hpp>

namespace
{
    constexpr char kTag[] = "factory";

    bsp::t_panel_p4_round::Board &board()
    {
        return *factory::services::board();
    }

    bsp::Esp32c5Slave &connectivity()
    {
        return *factory::services::connectivity();
    }

    bsp::Esp32c5Config &connectivity_config()
    {
        static bsp::Esp32c5Config fallback{};
        const auto &context = factory::services::context();
        return context.connectivity_config != nullptr ? *context.connectivity_config : fallback;
    }

    bsp::Esp32c5WifiStationConfig &wifi_config()
    {
        static bsp::Esp32c5WifiStationConfig fallback{};
        const auto &context = factory::services::context();
        return context.wifi_config != nullptr ? *context.wifi_config : fallback;
    }

    bool &wifi_config_valid()
    {
        static bool fallback = false;
        const auto &context = factory::services::context();
        return context.wifi_config_valid != nullptr ? *context.wifi_config_valid : fallback;
    }

    esp_err_t &connectivity_result()
    {
        static esp_err_t fallback = ESP_ERR_INVALID_STATE;
        const auto &context = factory::services::context();
        return context.connectivity_result != nullptr ? *context.connectivity_result : fallback;
    }
}

extern "C" esp_err_t settings_control_read_power(char *buffer, size_t buffer_size)
{
    if (buffer == nullptr || buffer_size == 0U || !board().isPowerInitialized())
        return ESP_ERR_INVALID_STATE;
    std::uint8_t percent{};
    std::uint16_t voltage{}, vbus{};
    std::int16_t current{};
    pdl::charge::Axp517PowerStatus power_status{};
    pdl::charge::Axp517FaultStatus fault_status{};
    if (board().readBatteryPercentage(percent) != ESP_OK ||
        board().readBatteryVoltageMv(voltage) != ESP_OK ||
        board().readBatteryCurrentMa(current) != ESP_OK ||
        board().readVbusVoltageMv(vbus) != ESP_OK ||
        board().readPowerStatus(power_status) != ESP_OK ||
        board().readPowerFaults(fault_status) != ESP_OK)
        return ESP_FAIL;
    const char *direction = "UNKNOWN";
    if (current < 0)
        direction = "DISCHARGING";
    else if (pdl::charge::isBatteryCharging(power_status))
        direction = "CHARGING";
    else
        direction = "STANDBY";
    const char *charge_state = "UNKNOWN";
    switch (power_status.charge_state)
    {
    case pdl::charge::Axp517ChargeState::trickle:
        charge_state = "TRICKLE";
        break;
    case pdl::charge::Axp517ChargeState::precharge:
        charge_state = "PRECHARGE";
        break;
    case pdl::charge::Axp517ChargeState::constant_current:
        charge_state = "CONSTANT CURRENT";
        break;
    case pdl::charge::Axp517ChargeState::constant_voltage:
        charge_state = "CONSTANT VOLTAGE";
        break;
    case pdl::charge::Axp517ChargeState::complete:
        charge_state = "COMPLETE";
        break;
    case pdl::charge::Axp517ChargeState::not_charging:
        charge_state = "NOT CHARGING";
        break;
    default:
        break;
    }
    const unsigned battery_power_mw = static_cast<unsigned>(voltage) *
                                      static_cast<unsigned>(current < 0 ? -current : current) / 1000U;
    std::snprintf(buffer, buffer_size,
                  "BATTERY\t%u%%\n"
                  "BAT VOLTAGE\t%umV\n"
                  "BAT CURRENT\t%dmA\n"
                  "BAT POWER\t%umW\n"
                  "VBUS VOLTAGE\t%umV\n"
                  "VBUS PRESENT\t%s\n"
                  "BAT PRESENT\t%s\n"
                  "DIRECTION\t%s\n"
                  "CHARGE STATE\t%s\n"
                  "THERMAL LIMIT\t%s\n"
                  "INPUT LIMIT\t%s\n"
                  "FAULT\t%s",
                  static_cast<unsigned>(percent), static_cast<unsigned>(voltage),
                  static_cast<int>(current), battery_power_mw,
                  static_cast<unsigned>(vbus), power_status.vbus_present ? "YES" : "NO",
                  power_status.battery_present ? "YES" : "NO", direction, charge_state,
                  power_status.thermal_regulation ? "YES" : "NO",
                  power_status.input_current_limited || power_status.input_voltage_limited ? "YES" : "NO",
                  fault_status.system_over_voltage || fault_status.battery_under_voltage ? "ACTIVE" : "NONE");
    return ESP_OK;
}

extern "C" esp_err_t settings_control_get_charger_enabled(bool *enabled)
{
    if (enabled == nullptr)
        return ESP_ERR_INVALID_ARG;
    return board().getChargerEnabled(*enabled);
}

extern "C" esp_err_t settings_control_set_charger_enabled(bool enabled)
{
    return board().setChargerEnabled(enabled);
}

extern "C" esp_err_t settings_control_get_backlight_brightness(std::uint8_t *percent)
{
    if (percent == nullptr)
        return ESP_ERR_INVALID_ARG;
    if (!board().isDisplayInitialized())
        return ESP_ERR_INVALID_STATE;
    *percent = board().backlightBrightness();
    return ESP_OK;
}

extern "C" esp_err_t settings_control_set_backlight_brightness(std::uint8_t percent)
{
    return board().setBacklightBrightness(percent);
}

extern "C" bool settings_control_is_sd_msc_enabled(void)
{
    return board().isUsbMscInitialized();
}

extern "C" bool settings_control_is_sd_mounted(void)
{
    return board().isSdCardMounted();
}

extern "C" esp_err_t settings_control_read_sd_info(settings_sd_info_t *info)
{
    if (!info)
        return ESP_ERR_INVALID_ARG;
    *info = {};
    const auto *card = board().sdCard();
    if (!card)
        return ESP_ERR_NOT_FOUND;

    info->capacity_bytes = static_cast<uint64_t>(card->csd.capacity) * card->csd.sector_size;
    info->sector_size = card->csd.sector_size;
    info->bus_width = 1U << card->log_bus_width;
    info->frequency_khz = card->real_freq_khz > 0 ? card->real_freq_khz : card->max_freq_khz;
    const char *type = card->is_mmc ? "MMC" : card->is_sdio ? "SDIO" :
                       (card->ocr & (1UL << 30)) ? "SDHC/SDXC" : "SDSC";
    std::snprintf(info->type, sizeof(info->type), "%s", type);
    std::snprintf(info->name, sizeof(info->name), "%.*s",
                  static_cast<int>(sizeof(card->cid.name)), card->cid.name);
    const char *path = board().sdCardMountPoint();
    info->mounted = path && !board().isUsbMscInitialized();
    if (info->mounted)
        info->space_valid = esp_vfs_fat_info(path, &info->total_bytes, &info->free_bytes) == ESP_OK &&
                            info->total_bytes && info->free_bytes <= info->total_bytes;
    return ESP_OK;
}

namespace
{
    bool appendCheckLine(char *buffer, size_t buffer_size, size_t &used,
                         const char *name, bool passed, const char *detail)
    {
        if (buffer == nullptr || buffer_size == 0U || name == nullptr || detail == nullptr ||
            used >= buffer_size)
            return false;
        const int written = std::snprintf(
            buffer + used, buffer_size - used, "%s\t%s%s\n", name,
            passed ? "OK" : "FAIL", detail[0] == '\0' ? "" : detail);
        if (written < 0 || static_cast<size_t>(written) >= buffer_size - used)
            return false;
        used += static_cast<size_t>(written);
        return true;
    }

    const char *checkErrorDetail(char *buffer, size_t buffer_size, esp_err_t error)
    {
        std::snprintf(buffer, buffer_size, " (%s)", esp_err_to_name(error));
        return buffer;
    }
}

extern "C" esp_err_t settings_control_run_check(char *buffer, size_t buffer_size)
{
    if (buffer == nullptr || buffer_size == 0U)
        return ESP_ERR_INVALID_ARG;

    size_t used = 0U;
    unsigned failed = 0U;
    char detail[96];
    bool passed = false;

    // A live panel and frame buffer prove that the display transport and
    // rendering pipeline were initialized. The result remains visible on the
    // screen while this check is running, so no destructive panel reset is
    // needed here.
    passed = board().isDisplayInitialized() &&
             board().displayPanel() != nullptr &&
             board().frameBuffer() != nullptr &&
             board().frameBufferCount() > 0U;
    detail[0] = '\0';
    if (!passed)
        checkErrorDetail(detail, sizeof(detail), ESP_ERR_INVALID_STATE);
    if (!appendCheckLine(buffer, buffer_size, used, "DISPLAY", passed, detail))
        return ESP_ERR_INVALID_SIZE;
    failed += passed ? 0U : 1U;

    auto *touch = board().touchController();
    std::array<std::uint8_t, 3> touch_id{};
    pdl::Status touch_status = pdl::Status::not_initialized;
    if (touch != nullptr)
    {
        touch_status = touch->native().readProductId(touch_id);
        if (pdl::isOk(touch_status))
        {
            bsp::TouchData touch_data{};
            touch_status = touch->readTouchData(touch_data);
        }
    }
    // GT911 reports `busy` when there is no fresh touch sample. That is the
    // normal idle state and still proves that the controller is responding.
    passed = pdl::isOk(touch_status) || touch_status == pdl::Status::busy;
    if (passed)
        std::snprintf(detail, sizeof(detail), " (ID %02X%02X)", touch_id[0], touch_id[1]);
    else
        std::snprintf(detail, sizeof(detail), " (%s)", pdl::statusName(touch_status));
    if (!appendCheckLine(buffer, buffer_size, used, "TOUCH", passed, detail))
        return ESP_ERR_INVALID_SIZE;
    failed += passed ? 0U : 1U;

    pdl::charge::Axp517PowerStatus power_status{};
    const esp_err_t axp_error = board().readPowerStatus(power_status);
    passed = axp_error == ESP_OK;
    if (passed)
        std::snprintf(detail, sizeof(detail), " (VBUS %s)",
                      power_status.vbus_present ? "PRESENT" : "ABSENT");
    else
        checkErrorDetail(detail, sizeof(detail), axp_error);
    if (!appendCheckLine(buffer, buffer_size, used, "AXP517", passed, detail))
        return ESP_ERR_INVALID_SIZE;
    failed += passed ? 0U : 1U;

    esp_err_t lora_error = ESP_OK;
    if (!board().isLoraInitialized())
        lora_error = board().initializeLora();
    if (lora_error == ESP_OK)
        lora_error = board().loraStandby();
    passed = lora_error == ESP_OK;
    if (passed)
        std::snprintf(detail, sizeof(detail), " (LR2021 READY)");
    else
        checkErrorDetail(detail, sizeof(detail), lora_error);
    if (!appendCheckLine(buffer, buffer_size, used, "LORA", passed, detail))
        return ESP_ERR_INVALID_SIZE;
    failed += passed ? 0U : 1U;

    const esp_codec_dev_handle_t codec = board().audioCodec();
    int codec_id_high = 0;
    int codec_id_low = 0;
    int codec_error = codec == nullptr
                          ? -1
                          : esp_codec_dev_read_reg(codec, 0xFD, &codec_id_high);
    if (codec_error == ESP_CODEC_DEV_OK)
        codec_error = esp_codec_dev_read_reg(codec, 0xFE, &codec_id_low);
    passed = codec_error == ESP_CODEC_DEV_OK;
    if (passed)
        std::snprintf(detail, sizeof(detail), " (ID %02X%02X)",
                      codec_id_high & 0xFF, codec_id_low & 0xFF);
    else
        std::snprintf(detail, sizeof(detail), " (CODEC ERROR %d)", codec_error);
    if (!appendCheckLine(buffer, buffer_size, used, "ES8389", passed, detail))
        return ESP_ERR_INVALID_SIZE;
    failed += passed ? 0U : 1U;

    sdmmc_card_t *card = board().sdCard();
    const esp_err_t sd_error = card == nullptr ? ESP_ERR_INVALID_STATE : sdmmc_get_status(card);
    passed = sd_error == ESP_OK;
    if (passed)
        std::snprintf(detail, sizeof(detail), " (%u-bit BUS)",
                      1U << card->log_bus_width);
    else
        checkErrorDetail(detail, sizeof(detail), sd_error);
    if (!appendCheckLine(buffer, buffer_size, used, "SD", passed, detail))
        return ESP_ERR_INVALID_SIZE;
    failed += passed ? 0U : 1U;

    std::uint16_t camera_id = 0U;
    esp_err_t camera_error = board().isCameraInitialized()
                                 ? board().readCameraProductId(camera_id)
                                 : board().initializeCamera();
    if (camera_error == ESP_OK && !board().isCameraInitialized())
        camera_error = ESP_ERR_INVALID_STATE;
    if (camera_error == ESP_OK)
        camera_error = board().readCameraProductId(camera_id);
    passed = camera_error == ESP_OK && camera_id == 0x2710U;
    if (passed)
        std::snprintf(detail, sizeof(detail), " (PID 0x%04X)", camera_id);
    else if (camera_error == ESP_OK)
        std::snprintf(detail, sizeof(detail), " (UNEXPECTED PID 0x%04X)", camera_id);
    else
        checkErrorDetail(detail, sizeof(detail), camera_error);
    if (!appendCheckLine(buffer, buffer_size, used, "OV2710", passed, detail))
        return ESP_ERR_INVALID_SIZE;
    failed += passed ? 0U : 1U;

    bsp::Esp32c5CoprocessorInfo coprocessor_info{};
    const esp_err_t c5_error = connectivity().isInitialized()
                                   ? connectivity().coprocessorInfo(coprocessor_info)
                                   : ESP_ERR_INVALID_STATE;
    passed = c5_error == ESP_OK;
    if (passed)
        std::snprintf(detail, sizeof(detail), " (FW %lu.%lu.%lu)",
                      static_cast<unsigned long>(coprocessor_info.firmware.major),
                      static_cast<unsigned long>(coprocessor_info.firmware.minor),
                      static_cast<unsigned long>(coprocessor_info.firmware.patch));
    else
        checkErrorDetail(detail, sizeof(detail), c5_error);
    if (!appendCheckLine(buffer, buffer_size, used, "ESP32C5", passed, detail))
        return ESP_ERR_INVALID_SIZE;
    failed += passed ? 0U : 1U;

    detail[0] = '\0';
    std::snprintf(detail, sizeof(detail), " (%u/%u PASSED)", 8U - failed, 8U);
    if (!appendCheckLine(buffer, buffer_size, used, "SUMMARY", failed == 0U, detail))
        return ESP_ERR_INVALID_SIZE;
    return ESP_OK;
}

extern "C" esp_err_t settings_control_set_sd_msc_enabled(bool enabled)
{
    bsp::t_panel_p4_round::SdCardConfig sd_config{};
    sd_config.maximum_frequency_khz = 10000U;

    if (enabled)
    {
        if (board().isUsbMscInitialized())
            return ESP_OK;
        using bsp::t_panel_p4_round::MusicState;
        const auto music = board().musicState();
        if (music == MusicState::starting || music == MusicState::playing ||
            music == MusicState::paused)
            return ESP_ERR_INVALID_STATE;

        /* USB MSC needs exclusive raw block-device access. The normal
         * application starts with the card mounted through FatFS, so release
         * that owner before handing the card to TinyUSB. */
        if (board().isSdCardMounted())
        {
            const esp_err_t unmount_result = board().deinitializeSdCard();
            if (unmount_result != ESP_OK)
                return unmount_result;
        }

        const esp_err_t msc_result = board().initializeUsbMsc();
        if (msc_result != ESP_OK)
        {
            /* Keep the application usable when TinyUSB or the USB cable is
             * unavailable: restore the normal mounted SD-card state. */
            const esp_err_t restore_result = settings_control_set_sd_msc_enabled(false);
            if (restore_result != ESP_OK)
                ESP_LOGE(kTag, "restore SD mount after MSC failure failed: %s",
                         esp_err_to_name(restore_result));
        }
        return msc_result;
    }

    const esp_err_t msc_result = board().deinitializeUsbMsc();
    if (msc_result != ESP_OK)
        return msc_result;
    if (board().isSdCardMounted())
        return ESP_OK;
    if (board().isSdCardInitialized())
    {
        const auto result = board().deinitializeSdCard();
        if (result != ESP_OK)
            return result;
    }
    return board().initializeSdCard(sd_config);
}

extern "C" esp_err_t settings_control_enter_ship_mode(void)
{
    return board().enterShipMode();
}

extern "C" esp_err_t settings_control_enter_deep_sleep(void)
{
    const bool connectivity_was_initialized = connectivity().isInitialized();
    const bool wifi_was_started = connectivity().status().wifi_started;
    const bool display_was_initialized = board().isDisplayInitialized();
    const bool touch_was_initialized = board().isTouchInitialized();
    const auto display_config = board().displayConfig();
    const auto touch_config = board().touchConfig();
    const auto display_brightness = board().backlightBrightness();
    const auto restore_connectivity = [&]()
    {
        if (!connectivity_was_initialized || connectivity().isInitialized())
            return ESP_OK;

        // Board teardown can fail after XL9555 has turned off the shared
        // C5/audio/LCD rail. Restore power before ESP-Hosted starts SDIO/RPC.
        const esp_err_t power_result = board().initializePower();
        if (power_result != ESP_OK)
        {
            connectivity_result() = power_result;
            ESP_LOGE(kTag, "restore power before ESP32-C5 recovery failed: %s",
                     esp_err_to_name(power_result));
            return power_result;
        }
        esp_err_t restore_result = connectivity().initialize(
            connectivity_config());
        if (restore_result == ESP_OK && wifi_was_started)
        {
            restore_result = wifi_config_valid()
                                 ? connectivity().startWifiStation(
                                       wifi_config())
                                 : ESP_ERR_INVALID_STATE;
        }
        connectivity_result() = restore_result;
        if (restore_result != ESP_OK)
            ESP_LOGE(kTag, "restore ESP32-C5 after sleep failure failed: %s",
                     esp_err_to_name(restore_result));
        return restore_result;
    };

    factory::ui::prepareRoundLvglPowerDown(true);
    esp_err_t result = ESP_OK;

    if (connectivity_was_initialized)
    {
        ESP_LOGI(kTag, "Stopping ESP32-C5 Wi-Fi and ESP-Hosted before deep sleep");
        result = connectivity().deinitialize();
        if (result != ESP_OK)
        {
            (void)restore_connectivity();
            factory::ui::resumeRoundLvglDisplay();
            return result;
        }
        connectivity_result() = ESP_ERR_INVALID_STATE;
    }

    result = board().enterDeepSleep();
    if (result != ESP_OK)
    {
        // A failed deep-sleep attempt may already have removed the display,
        // touch and PMIC. Recreate their saved bindings before resuming LVGL.
        esp_err_t restore_result = board().initializePower();
        const bool power_restored = restore_result == ESP_OK;
        if (restore_result == ESP_OK && display_was_initialized)
        {
            restore_result = board().initializeDisplay(display_config);
            if (restore_result == ESP_OK)
                restore_result = board().setBacklightBrightness(display_brightness);
        }
        if (restore_result == ESP_OK && touch_was_initialized &&
            !board().isTouchInitialized())
            restore_result = board().initializeTouch(touch_config);
        if (restore_result != ESP_OK)
            ESP_LOGE(kTag, "restore display/power after deep-sleep failure failed: %s",
                     esp_err_to_name(restore_result));
        if (power_restored)
        {
            (void)restore_connectivity();
        }
        if (restore_result == ESP_OK && board().isDisplayInitialized())
            factory::ui::resumeRoundLvglDisplay();
    }
    return result;
}

extern "C" esp_err_t settings_control_enter_light_sleep(void)
{
    factory::ui::prepareRoundLvglPowerDown(true);
    esp_err_t result = board().enterLightSleep();
    if (result != ESP_OK && !board().isTouchInitialized())
        (void)board().initializeTouch();
    if (board().isDisplayInitialized())
        factory::ui::resumeRoundLvglDisplay();
    return result;
}
