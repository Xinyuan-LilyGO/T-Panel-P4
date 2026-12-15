#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*bluetooth_control_event_cb_t)(void *user_data);

typedef struct
{
    bool enabled;
    bool connected;
    bool rssi_valid;
    int rssi_dbm;
    char advertised_name[32];
    char local_address[24];
    char host_identifier[64];
} bluetooth_control_info_t;

#define BLUETOOTH_SCAN_MAX_DEVICES 20U

typedef struct
{
    bool valid;
    uint8_t address_type;
    char name[32];
    char address[24];
    int rssi_dbm;
    int rssi_trend; /* -1: moving away, 0: stable, 1: moving closer */
    uint32_t last_seen_ms;
    uint8_t distance_class; /* 0: far, 1: medium, 2: near */
} bluetooth_scan_result_t;

bool bluetooth_control_is_enabled(void);
bool bluetooth_control_is_connected(void);
esp_err_t bluetooth_control_get_status(char *buffer, size_t buffer_size);
esp_err_t bluetooth_control_set_enabled(bool enabled);
/* Called when Bluetooth power, connection, advertising, or scan state changes. */
esp_err_t bluetooth_control_set_event_callback(bluetooth_control_event_cb_t callback,
                                               void *user_data);
esp_err_t bluetooth_control_get_info(bluetooth_control_info_t *info);
/* Start requires enabled Bluetooth. ESP_ERR_NOT_FINISHED means host sync is
 * still pending. Repeated start is idempotent; stopping retains the cache.
 * last_seen_ms uses the low 32 bits of esp_timer_get_time() / 1000. */
esp_err_t bluetooth_control_scan_start(void);
esp_err_t bluetooth_control_scan_stop(void);
bool bluetooth_control_scan_is_active(void);
void bluetooth_control_scan_clear(void);
/* Results include only devices with a nonblank advertised name. Nameless
 * reports still update already named devices; scan-response names are accepted. */
size_t bluetooth_control_scan_get_results(bluetooth_scan_result_t *results,
                                          size_t max_count);

#ifdef __cplusplus
}
#endif
