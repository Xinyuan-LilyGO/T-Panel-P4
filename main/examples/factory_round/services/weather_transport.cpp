#include "weather_control.hpp"
#include "service_context.hpp"
#include <esp_crt_bundle.h>
#include <esp_http_client.h>
#include <esp_log.h>
#include <esp_netif.h>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>

namespace weather {
namespace {
constexpr size_t kMaxResponse = 64 * 1024;
struct Response {
    char *data;
    size_t size{};
    bool overflow{};
};
esp_err_t http_event(esp_http_client_event_t *event)
{
    if (event->event_id != HTTP_EVENT_ON_DATA) return ESP_OK;
    auto *response = static_cast<Response *>(event->user_data);
    if (event->data_len < 0 || response->size + static_cast<size_t>(event->data_len) >= kMaxResponse) {
        response->overflow = true;
        return ESP_FAIL;
    }
    std::memcpy(response->data + response->size, event->data, event->data_len);
    response->size += event->data_len;
    response->data[response->size] = '\0';
    return ESP_OK;
}
bool get(const char *url, char *buffer)
{
    buffer[0] = '\0';
    Response response{buffer};
    esp_http_client_config_t config{};
    config.url = url;
    config.timeout_ms = 10000;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.event_handler = http_event;
    config.user_data = &response;
    config.disable_auto_redirect = true;
    config.buffer_size = 2048;
    config.user_agent = "T-Panel-P4/Weather";
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return false;
    const esp_err_t result = esp_http_client_perform(client);
    const int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (result != ESP_OK || status != 200 || response.overflow || response.size == 0) {
        ESP_LOGW("weather", "Request failed: %s, HTTP %d, response bytes %u",
                  esp_err_to_name(result), status, static_cast<unsigned>(response.size));
        return false;
    }
    return true;
}
} // namespace

bool fetch(Snapshot &snapshot, char *error, size_t error_size)
{
    auto fail = [&](const char *message) {
        std::snprintf(error, error_size, "%s", message);
        return false;
    };
    const auto *radio = factory::services::connectivity();
    esp_netif_ip_info_t ip{};
    if (!radio || !radio->status().wifi_connected || !radio->wifiStationNetif() ||
        esp_netif_get_ip_info(radio->wifiStationNetif(), &ip) != ESP_OK || ip.ip.addr == 0)
        return fail("CONNECT TO WI-FI / TAP REFRESH");
    std::unique_ptr<char[]> response(new (std::nothrow) char[kMaxResponse]);
    if (!response) return fail("NOT ENOUGH MEMORY");
    // The server locates the public egress IP; a private LAN address is not sent.
    if (!get("https://ipwho.is/?lang=en", response.get()))
        return fail("IP LOCATION UNAVAILABLE / TAP REFRESH");
    Location location{};
    if (!parse_location(response.get(), location)) return fail("INVALID IP LOCATION RESPONSE");
    char url[1024];
    const int size = std::snprintf(url, sizeof(url),
        "https://api.open-meteo.com/v1/forecast?latitude=%.6f&longitude=%.6f"
        "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,weather_code,wind_speed_10m,wind_direction_10m"
        "&daily=weather_code,temperature_2m_max,temperature_2m_min"
        "&hourly=temperature_2m,weather_code,is_day,uv_index&forecast_days=7"
        "&timezone=auto&wind_speed_unit=ms&timeformat=unixtime", location.latitude, location.longitude);
    if (size < 0 || static_cast<size_t>(size) >= sizeof(url)) return fail("INVALID WEATHER REQUEST");
    if (!get(url, response.get())) return fail("WEATHER SERVICE UNAVAILABLE / TAP REFRESH");
    if (!parse_forecast(response.get(), location, snapshot)) return fail("INVALID WEATHER RESPONSE");
    return true;
}
} // namespace weather
