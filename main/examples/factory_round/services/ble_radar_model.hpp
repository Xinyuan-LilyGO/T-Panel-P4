#pragma once

#include "bluetooth_control.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace factory::ble_radar
{
struct AdvertisedName
{
    const uint8_t *data{};
    size_t length{};
    bool complete{};
};

// Read only Local Name AD structures (0x08 / 0x09). Unknown AD types or an
// invalid trailing field must not discard an earlier valid name. Lengths
// include the type byte, and are bounded by this individual HCI report.
inline AdvertisedName advertised_name(const uint8_t *data, size_t length)
{
    AdvertisedName name{};
    if (!data) return name;
    for (size_t offset = 0; offset < length;)
    {
        const size_t field_length = data[offset++];
        if (!field_length || field_length > length - offset) break;
        const uint8_t type = data[offset];
        if (field_length > 1 && (type == 0x09 || (type == 0x08 && !name.complete)))
            name = {data + offset + 1, field_length - 1, type == 0x09};
        offset += field_length;
    }
    return name;
}

// Bounded, allocation-free cache. Callers serialize reads and observations.
class Model
{
    struct Entry
    {
        bluetooth_scan_result_t result{};
        uint8_t address[6]{};
        uint8_t address_type{};
        float fast{}, slow{};
        uint32_t sample_ms{}, samples{};
        bool complete_name{};
    } entries_[BLUETOOTH_SCAN_MAX_DEVICES]{};

public:
    void clear() { for (auto &entry : entries_) entry = {}; }

    void observe(const uint8_t *address, uint8_t type, int rssi,
                 const uint8_t *name, size_t name_length, bool complete_name, uint32_t now)
    {
        // 127 denotes unavailable RSSI in HCI reports.
        if (rssi < -127 || rssi > 20) return;
        char display_name[sizeof(entries_[0].result.name)]{};
        bool has_name = false;
        if (name && name_length)
        {
            size_t length = name_length < sizeof(display_name) - 1 ? name_length : sizeof(display_name) - 1;
            // Do not leave a partial UTF-8 codepoint at the truncation boundary.
            if (length < name_length)
                while (length && (name[length] & 0xc0) == 0x80) --length;
            for (size_t i = 0; i < length; ++i)
            {
                display_name[i] = name[i] < 32 || name[i] == 127 ? ' ' : static_cast<char>(name[i]);
                if (name[i] > 32 && name[i] != 127) has_name = true;
            }
        }
        Entry *selected = nullptr;
        Entry *replacement = &entries_[0];
        for (auto &entry : entries_)
        {
            if (entry.result.valid && entry.address_type == type &&
                std::memcmp(entry.address, address, 6) == 0)
            {
                selected = &entry;
                break;
            }
            if (replacement->result.valid && (!entry.result.valid ||
                 now - entry.result.last_seen_ms > now - replacement->result.last_seen_ms))
                replacement = &entry;
        }
        const bool fresh = selected == nullptr || now - selected->result.last_seen_ms > 10000U;
        if (!selected)
        {
            // Anonymous reports do not consume named-device slots. A later
            // scan response with a name can still admit this address.
            if (!has_name) return;
            // Keep active identities in stable rows even in crowded areas.
            // Only reclaim an entry after 30 seconds without a report.
            if (replacement->result.valid && now - replacement->result.last_seen_ms < 30000U)
                return;
            selected = replacement;
            *selected = {};
            std::memcpy(selected->address, address, 6);
            selected->address_type = type;
            auto &result = selected->result;
            result.valid = true;
            result.address_type = type;
            std::snprintf(result.address, sizeof(result.address), "%02X:%02X:%02X:%02X:%02X:%02X",
                          address[5], address[4], address[3], address[2], address[1], address[0]);
        }
        auto &entry = *selected;
        auto &result = entry.result;
        result.last_seen_ms = now;
        if (has_name && (complete_name || !entry.complete_name))
        {
            std::memcpy(result.name, display_name, sizeof(result.name));
            entry.complete_name = complete_name;
        }
        if (fresh)
        {
            entry.fast = entry.slow = static_cast<float>(rssi);
            entry.samples = 1;
            result.rssi_trend = 0;
            entry.sample_ms = now;
            result.distance_class = rssi >= -60 ? 2 : rssi >= -78 ? 1 : 0;
        }
        else if (now - entry.sample_ms >= 250U)
        {
            // Limit sample rate so scan responses / the three advertising
            // channels do not count as independent movement observations.
            entry.fast += 0.30f * (rssi - entry.fast);
            entry.slow += 0.08f * (rssi - entry.slow);
            ++entry.samples;
            entry.sample_ms = now;
            const float delta = entry.fast - entry.slow;
            result.rssi_trend = entry.samples < 5 ? 0 : delta >= 3.0f ? 1 : delta <= -3.0f ? -1 : 0;
            // 3 dB hysteresis prevents bucket chatter near the thresholds.
            if (entry.fast >= -57) result.distance_class = 2;
            else if (entry.fast < -81) result.distance_class = 0;
            else if ((result.distance_class == 2 && entry.fast < -63) ||
                     (result.distance_class == 0 && entry.fast >= -75)) result.distance_class = 1;
        }
        result.rssi_dbm = static_cast<int>(std::lround(entry.fast));
    }

    size_t read(bluetooth_scan_result_t *results, size_t max_count) const
    {
        if (!results) return 0;
        size_t count = 0;
        for (const auto &entry : entries_)
            if (entry.result.valid && count < max_count) results[count++] = entry.result;
        return count;
    }
};
} // namespace factory::ble_radar
