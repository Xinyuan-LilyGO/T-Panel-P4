#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace weather {
constexpr size_t kForecastDays = 7;
constexpr size_t kForecastHours = 12;

enum class Kind { Unknown, Sunny, PartlyCloudy, Cloudy, Rain, ClearNight, Fog, Snow, Thunder };

struct Date {
    int year{}, month{}, day{}, weekday{}; // Monday = 0.
};
struct Location {
    char city[80]{};
    double latitude{}, longitude{};
};
struct Day {
    Date date{};
    Kind kind{Kind::Unknown};
    std::optional<int> high, low;
};
struct Hour {
    Date date{};
    char time[6]{};
    Kind kind{Kind::Unknown};
    std::optional<int> temperature;
};
struct Snapshot {
    Location location{};
    Date today{};
    int64_t observed_at{};
    int utc_offset_seconds{};
    char updated_time[6]{};
    Kind kind{Kind::Unknown};
    std::optional<int> temperature, feels_like, humidity, wind_direction;
    std::optional<float> wind_speed; // m/s, explicitly requested from the provider.
    std::optional<float> uv_index;
    Day days[kForecastDays]{};
    Hour hours[kForecastHours]{}; // Whole hours after observed_at.
};

const char *condition(Kind kind);
const char *weekday(int monday_index);
const char *month(int number);
const char *wind_direction(int degrees);
int days_in_month(int year, int month);
Date date_at(int64_t timestamp, int utc_offset_seconds);
bool parse_location(const char *json, Location &result);
// Missing measurements stay empty. Invalid timestamps leave the output unchanged.
bool parse_forecast(const char *json, const Location &location, Snapshot &result);
} // namespace weather
