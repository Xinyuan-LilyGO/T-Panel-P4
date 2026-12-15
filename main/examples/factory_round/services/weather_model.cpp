#include "weather_model.hpp"

#include <cJSON.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <new>

namespace weather {
namespace {
using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;
const cJSON *item(const cJSON *object, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(object, key);
}
bool number(const cJSON *value, double &result, double minimum, double maximum)
{
    if (!cJSON_IsNumber(value) || !std::isfinite(value->valuedouble) ||
        value->valuedouble < minimum || value->valuedouble > maximum) return false;
    result = value->valuedouble;
    return true;
}
bool integer(const cJSON *value, int &result, int minimum, int maximum)
{
    double parsed;
    if (!number(value, parsed, minimum, maximum)) return false;
    result = static_cast<int>(std::lround(parsed));
    return true;
}
bool timestamp(const cJSON *value, int64_t &result)
{
    double parsed;
    if (!number(value, parsed, 1577836800.0, 4102444799.0)) return false;
    result = static_cast<int64_t>(parsed);
    return parsed == static_cast<double>(result);
}
std::optional<int> measurement(const cJSON *value, int minimum, int maximum)
{
    int parsed;
    if (!integer(value, parsed, minimum, maximum)) return std::nullopt;
    return parsed;
}
Kind kind(int code, bool daylight)
{
    if (code == 0) return daylight ? Kind::Sunny : Kind::ClearNight;
    if (code <= 2) return daylight ? Kind::PartlyCloudy : Kind::Cloudy;
    if (code == 3) return Kind::Cloudy;
    if (code == 45 || code == 48) return Kind::Fog;
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return Kind::Snow;
    if (code >= 95) return Kind::Thunder;
    if ((code >= 51 && code <= 67) || (code >= 80 && code <= 82)) return Kind::Rain;
    return Kind::Unknown;
}
Kind sample_kind(const cJSON *code_value, const cJSON *day_value)
{
    int code, daylight;
    if (!integer(code_value, code, 0, 99) || !integer(day_value, daylight, 0, 1)) return Kind::Unknown;
    return kind(code, daylight != 0);
}
const cJSON *at(const cJSON *object, const char *key, int index)
{
    const cJSON *values = item(object, key);
    return cJSON_IsArray(values) ? cJSON_GetArrayItem(values, index) : nullptr;
}
void local_time(int64_t timestamp, int offset, std::tm &result)
{
    const time_t local = static_cast<time_t>(timestamp + offset);
#ifdef _WIN32
    gmtime_s(&result, &local);
#else
    gmtime_r(&local, &result);
#endif
}
} // namespace

const char *condition(Kind value)
{
    switch (value) {
    case Kind::Sunny: return "SUNNY";
    case Kind::PartlyCloudy: return "CLOUDS";
    case Kind::Cloudy: return "CLOUDY";
    case Kind::Rain: return "RAIN";
    case Kind::ClearNight: return "CLEAR";
    case Kind::Fog: return "FOG";
    case Kind::Snow: return "SNOW";
    case Kind::Thunder: return "STORM";
    default: return "UNKNOWN";
    }
}
const char *weekday(int index)
{
    static const char *const names[] = {"MON", "TUE", "WED", "THU", "FRI", "SAT", "SUN"};
    return index >= 0 && index < 7 ? names[index] : "---";
}
const char *month(int number)
{
    static const char *const names[] = {"JANUARY", "FEBRUARY", "MARCH", "APRIL", "MAY", "JUNE",
        "JULY", "AUGUST", "SEPTEMBER", "OCTOBER", "NOVEMBER", "DECEMBER"};
    return number >= 1 && number <= 12 ? names[number - 1] : "---";
}
const char *wind_direction(int degrees)
{
    static const char *const names[] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    return names[((degrees + 22) / 45) % 8];
}
int days_in_month(int year, int month)
{
    static constexpr int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    return days[month - 1] + (month == 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
}
Date date_at(int64_t timestamp, int offset)
{
    std::tm time{};
    local_time(timestamp, offset, time);
    return {time.tm_year + 1900, time.tm_mon + 1, time.tm_mday, (time.tm_wday + 6) % 7};
}
bool parse_location(const char *json, Location &result)
{
    if (!json) return false;
    Json root(cJSON_Parse(json), cJSON_Delete);
    if (!root || !cJSON_IsTrue(item(root.get(), "success"))) return false;
    Location parsed{};
    if (!number(item(root.get(), "latitude"), parsed.latitude, -90, 90) ||
        !number(item(root.get(), "longitude"), parsed.longitude, -180, 180)) return false;
    const cJSON *city = item(root.get(), "city");
    if (!cJSON_IsString(city) || !city->valuestring[0]) city = item(root.get(), "region");
    if (!cJSON_IsString(city) || !city->valuestring[0]) city = item(root.get(), "country");
    if (!cJSON_IsString(city) || !city->valuestring[0]) return false;
    // Request English names; replace unsupported characters instead of exposing
    // missing glyphs or allowing control characters in the LVGL label.
    size_t index = 0;
    for (const unsigned char *p = reinterpret_cast<const unsigned char *>(city->valuestring);
         *p && index + 1 < sizeof(parsed.city); ++p)
        parsed.city[index++] = *p >= 32 && *p < 127 ? static_cast<char>(*p) : '?';
    result = parsed;
    return true;
}
bool parse_forecast(const char *json, const Location &location, Snapshot &result)
{
    if (!json) return false;
    Json root(cJSON_Parse(json), cJSON_Delete);
    if (!root || cJSON_IsTrue(item(root.get(), "error"))) return false;
    // Keep the working snapshot off the relatively small network-task stack.
    std::unique_ptr<Snapshot> next(new (std::nothrow) Snapshot{});
    if (!next) return false;
    next->location = location;
    if (!integer(item(root.get(), "utc_offset_seconds"), next->utc_offset_seconds, -43200, 50400)) return false;
    const cJSON *current = item(root.get(), "current");
    if (!timestamp(item(current, "time"), next->observed_at)) return false;
    next->temperature = measurement(item(current, "temperature_2m"), -100, 70);
    next->feels_like = measurement(item(current, "apparent_temperature"), -120, 100);
    next->humidity = measurement(item(current, "relative_humidity_2m"), 0, 100);
    next->wind_direction = measurement(item(current, "wind_direction_10m"), 0, 360);
    double speed;
    if (number(item(current, "wind_speed_10m"), speed, 0, 200))
        next->wind_speed = static_cast<float>(speed);
    next->kind = sample_kind(item(current, "weather_code"), item(current, "is_day"));
    next->today = date_at(next->observed_at, next->utc_offset_seconds);
    std::tm observed{};
    local_time(next->observed_at, next->utc_offset_seconds, observed);
    std::snprintf(next->updated_time, sizeof(next->updated_time), "%02d:%02d", observed.tm_hour, observed.tm_min);
    const cJSON *daily = item(root.get(), "daily");
    const int days = cJSON_GetArraySize(item(daily, "time"));
    int64_t previous_day = 0;
    for (int i = 0; i < days && i < static_cast<int>(kForecastDays); ++i) {
        int64_t time;
        if (!timestamp(at(daily, "time", i), time) || (i && time - previous_day != 86400)) return false;
        previous_day = time;
        auto &day = next->days[i];
        day.date = date_at(time, next->utc_offset_seconds);
        int code;
        if (integer(at(daily, "weather_code", i), code, 0, 99)) day.kind = kind(code, true);
        day.high = measurement(at(daily, "temperature_2m_max", i), -100, 70);
        day.low = measurement(at(daily, "temperature_2m_min", i), -100, 70);
        if (day.low && day.high && *day.low > *day.high) return false;
        if (i == 0 && (day.date.year != next->today.year || day.date.month != next->today.month ||
                       day.date.day != next->today.day)) return false;
    }
    const cJSON *hourly = item(root.get(), "hourly");
    const int count = cJSON_GetArraySize(item(hourly, "time"));
    if (count > 200) return false;
    size_t output = 0;
    int64_t previous_hour = 0;
    for (int i = 0; i < count && output < kForecastHours; ++i) {
        int64_t time;
        if (!timestamp(at(hourly, "time", i), time) || (i && time - previous_hour != 3600)) return false;
        previous_hour = time;
        // Use the UV sample for the hour containing the observation, even between whole hours.
        if (time <= next->observed_at) {
            double uv;
            if (next->observed_at - time < 3600 && number(at(hourly, "uv_index", i), uv, 0, 50))
                next->uv_index = static_cast<float>(uv);
            continue;
        }
        if (output == 0 && time - next->observed_at > 3600) return false;
        auto &hour = next->hours[output++];
        hour.temperature = measurement(at(hourly, "temperature_2m", i), -100, 70);
        hour.kind = sample_kind(at(hourly, "weather_code", i), at(hourly, "is_day", i));
        hour.date = date_at(time, next->utc_offset_seconds);
        std::tm local{};
        local_time(time, next->utc_offset_seconds, local);
        std::snprintf(hour.time, sizeof(hour.time), "%02d:%02d", local.tm_hour, local.tm_min);
    }
    if (!next->temperature && !next->feels_like && !next->humidity && !next->wind_speed &&
        !next->uv_index && next->kind == Kind::Unknown && !days && !output) return false;
    result = *next;
    return true;
}
} // namespace weather
