#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t settings_control_read_power(char *buffer, size_t buffer_size);
esp_err_t settings_control_get_charger_enabled(bool *enabled);
esp_err_t settings_control_set_charger_enabled(bool enabled);
esp_err_t settings_control_get_backlight_brightness(uint8_t *percent);
esp_err_t settings_control_set_backlight_brightness(uint8_t percent);
bool settings_control_is_sd_msc_enabled(void);
esp_err_t settings_control_set_sd_msc_enabled(bool enabled);
typedef struct {
    char name[16];
    char type[12];
    uint64_t capacity_bytes;
    uint64_t total_bytes;
    uint64_t free_bytes;
    uint32_t sector_size;
    uint32_t frequency_khz;
    unsigned bus_width;
    bool mounted;
    bool space_valid;
} settings_sd_info_t;

bool settings_control_is_sd_mounted(void);
esp_err_t settings_control_read_sd_info(settings_sd_info_t *info);
esp_err_t settings_control_run_check(char *buffer, size_t buffer_size);
esp_err_t settings_control_enter_ship_mode(void);
esp_err_t settings_control_enter_deep_sleep(void);
esp_err_t settings_control_enter_light_sleep(void);

#ifdef __cplusplus
}
#endif
