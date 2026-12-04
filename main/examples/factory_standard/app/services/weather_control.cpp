#include "weather_control.hpp"
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <cstdio>
#include <memory>
#include <mutex>
#include <new>

namespace weather {
namespace {
std::mutex s_mutex;
Status s_status;
int64_t s_attempt_ms{};
bool s_attempted{};
constexpr int64_t kRefreshMs = 30 * 60 * 1000;
constexpr int64_t kRetryMs = 60 * 1000;

void failure(const char *message)
{
    std::lock_guard<std::mutex> lock(s_mutex);
    s_status.state = State::Failed;
    std::snprintf(s_status.message, sizeof(s_status.message), "%s", message);
    ++s_status.revision;
}
void worker(void *)
{
    std::unique_ptr<Snapshot> next(new (std::nothrow) Snapshot{});
    char error[80] = "WEATHER UNAVAILABLE";
    if (!next) failure("NOT ENOUGH MEMORY");
    else if (!fetch(*next, error, sizeof(error))) failure(error);
    else {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_status.data = *next;
        s_status.has_data = true;
        s_status.state = State::Ready;
        std::snprintf(s_status.message, sizeof(s_status.message), "UPDATED %s / IP LOCATION",
                      next->updated_time);
        ++s_status.data_revision;
        ++s_status.revision;
    }
    // vTaskDelete does not unwind C++ locals on ESP-IDF.
    next.reset();
    vTaskDelete(nullptr);
}
} // namespace

bool refresh(bool force)
{
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        const int64_t now = esp_timer_get_time() / 1000;
        if (s_status.state == State::Loading) return false;
        const int64_t interval = s_status.state == State::Failed ? kRetryMs : kRefreshMs;
        if (!force && s_attempted && now - s_attempt_ms < interval) return false;
        s_attempt_ms = now;
        s_attempted = true;
        s_status.state = State::Loading;
        std::snprintf(s_status.message, sizeof(s_status.message), "UPDATING IP LOCATION / WEATHER...");
        ++s_status.revision;
    }
    if (xTaskCreate(worker, "factory_weather", 12288, nullptr, 3, nullptr) != pdPASS) {
        failure("COULD NOT START WEATHER UPDATE");
        return false;
    }
    return true;
}
void read(Status &status)
{
    std::lock_guard<std::mutex> lock(s_mutex);
    status = s_status;
}
} // namespace weather
