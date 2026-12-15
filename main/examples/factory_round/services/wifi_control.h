#pragma once

#include <stdbool.h>
#include <stddef.h>

#include <esp_err.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*wifi_control_event_cb_t)(void *user_data);

bool wifi_control_is_enabled(void);
bool wifi_control_is_connected(void);
esp_err_t wifi_control_get_status(char *buffer, size_t buffer_size);
esp_err_t wifi_control_set_enabled(bool enabled);
esp_err_t wifi_control_scan(char *buffer, size_t buffer_size);
esp_err_t wifi_control_connect(const char *ssid, const char *password);
/* Called from the Wi-Fi/IP event loop whenever station state changes. */
esp_err_t wifi_control_set_event_callback(wifi_control_event_cb_t callback,
                                          void *user_data);

#ifdef __cplusplus
}
#endif
