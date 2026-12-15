#include <cstdint>

#include <bsp/api/board.hpp>
#include <esp_err.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace
{
    constexpr char kTag[] = "axp517";
    bsp::Board board;
}

extern "C" void app_main(void)
{
    // Adjust these values for the connected battery and input source.
    // All other power settings use BSP defaults.
    bsp::T_PANEL_P4_BSP_NAMESPACE::PowerConfig config{};
    config.input_current_limit_ma = 1500;
    config.input_voltage_limit_mv = 4600;
    config.charge_voltage_mv = 4200;
    config.charge_current_ma = 512;
    ESP_ERROR_CHECK(board.initializePower(config));

    ESP_LOGI(kTag, "AXP517 initialized: input=%u mA / %u mV, charge=%u mV / %u mA",
             config.input_current_limit_ma, config.input_voltage_limit_mv,
             config.charge_voltage_mv, config.charge_current_ma);

    auto *axp517 = board.devices().axp517;
    ESP_ERROR_CHECK(axp517 != nullptr ? ESP_OK : ESP_ERR_INVALID_STATE);

    while (true)
    {
        // Allow ADC measurements to settle before the first read.
        vTaskDelay(pdMS_TO_TICKS(2000));

        pdl::charge::Axp517PowerStatus power{};
        std::uint8_t percent{};
        std::uint16_t battery_mv{};
        std::uint16_t vbus_mv{};
        const auto power_status = axp517->readPowerStatus(power);
        const auto percent_status = axp517->readBatteryPercentage(percent);
        const auto battery_status = axp517->readBatteryVoltageMv(battery_mv);
        const auto vbus_status = axp517->readVbusVoltageMv(vbus_mv);
        if (pdl::isError(power_status) || pdl::isError(percent_status) ||
            pdl::isError(battery_status) || pdl::isError(vbus_status))
        {
            ESP_LOGW(kTag, "Read failed: power=%s, percent=%s, battery=%s, VBUS=%s",
                     pdl::statusName(power_status), pdl::statusName(percent_status),
                     pdl::statusName(battery_status), pdl::statusName(vbus_status));
            continue;
        }

        ESP_LOGI(kTag, "Battery=%s, %u%%, %u mV, charging=%s, VBUS=%s / %u mV",
                 power.battery_present ? "present" : "absent",
                 static_cast<unsigned>(percent), static_cast<unsigned>(battery_mv),
                 pdl::charge::isBatteryCharging(power) ? "yes" : "no",
                 power.vbus_present ? "present" : "absent", static_cast<unsigned>(vbus_mv));
    }
}
