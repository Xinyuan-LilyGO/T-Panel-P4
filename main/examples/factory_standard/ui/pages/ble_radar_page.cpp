#include "page_common.h"
#include <app/services/bluetooth_control.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace
{
constexpr int kWidth = 664, kHeight = 440;
constexpr int kCenterX = kWidth / 2, kCenterY = kHeight / 2;
constexpr int kLabelWidth = 184, kLabelHeight = 38;
constexpr float kPi = 3.14159265f;

struct Marker
{
    lv_obj_t *root{}, *dot{}, *label{}, *name{}, *rssi{};
    bluetooth_scan_result_t device{};
    float x{}, y{}, target_x{}, target_y{};
    float label_x{}, label_y{}, target_label_x{}, target_label_y{};
    float layout_x{}, layout_y{};
    bool visible{}, stale{};
};
struct RadarUi
{
    lv_obj_t *toggle{}, *status{}, *plot{}, *empty{}, *detail{}, *sweep{};
    lv_timer_t *motion_timer{};
    lv_point_precise_t sweep_points[2]{};
    Marker markers[BLUETOOTH_SCAN_MAX_DEVICES]{};
    size_t count{}, selected{BLUETOOTH_SCAN_MAX_DEVICES};
    uint32_t motion_ms{};
    float sweep_angle{};
    bool scanning{};
} s_ui;

// The worker owns no page or LVGL pointers and may finish after navigation.
std::atomic<bool> s_starting{false}, s_requested{false};
std::atomic<esp_err_t> s_result{ESP_OK};
static const lv_font_t kNameFont = [] {
    lv_font_t font = lv_font_ShareTechMono1_12;
    font.fallback = &lv_font_source_han_sans_sc_16_cjk;
    return font;
}();

lv_obj_t *text(lv_obj_t *parent, const char *value, int x, int y, int width,
               const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = page_ui_label(parent, value, font, color);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_width(label, width);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_remove_flag(label, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(label, LV_OBJ_FLAG_GESTURE_BUBBLE);
    return label;
}

void set_text_if_changed(lv_obj_t *label, const char *value)
{
    if (std::strcmp(lv_label_get_text(label), value)) lv_label_set_text(label, value);
}

// Hash the advertising identity into a stable pseudo-random direction. Do
// not change this angle on refresh or present it as a measured bearing.
float device_angle(const bluetooth_scan_result_t &device)
{
    uint32_t hash = 2166136261U ^ device.address_type;
    for (const char *c = device.address; *c; ++c)
        hash = (hash ^ static_cast<uint8_t>(*c)) * 16777619U;
    hash ^= hash >> 16;
    hash *= 0x7feb352dU;
    hash ^= hash >> 15;
    return (hash % 3600U) * kPi / 1800.0f;
}

float device_radius(int rssi)
{
    // Signal strength only: -35 dBm is near the center, -100 dBm at the edge.
    const int bounded = std::clamp(rssi, -100, -35);
    return 24.0f + (-35 - bounded) * (160.0f / 65.0f);
}

unsigned estimated_distance_tenths(int rssi)
{
    // Generic log-distance model: -59 dBm at 1 m, path-loss exponent 2.
    // Transmit power and the environment are unknown, so show an estimate.
    // Format as integer tenths: the firmware's LVGL printf disables floats.
    return static_cast<unsigned>(std::lround(std::max(1.0f, 10.0f * std::pow(10.0f, (-59.0f - rssi) / 20.0f))));
}

void refresh_detail()
{
    if (s_ui.selected >= s_ui.count)
    {
        set_text_if_changed(s_ui.detail, "Tap a device to inspect / stronger signal = closer to center");
        return;
    }
    const auto &device = s_ui.markers[s_ui.selected].device;
    const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
    const unsigned distance = estimated_distance_tenths(device.rssi_dbm);
    char value[128];
    std::snprintf(value, sizeof(value), "%s / %d dBm / ~%u.%u m / seen %lu s ago", device.name, device.rssi_dbm,
                         distance / 10, distance % 10,
                         static_cast<unsigned long>((now - device.last_seen_ms) / 1000U));
    set_text_if_changed(s_ui.detail, value);
}

void marker_clicked(lv_event_t *event)
{
    auto *marker = static_cast<Marker *>(lv_event_get_user_data(event));
    s_ui.selected = static_cast<size_t>(marker - s_ui.markers);
    refresh_detail();
}

// Place labels separately from the measured radius so crowded names do not
// move the signal dots. Prefer their previous location to avoid label jitter.
void layout_labels()
{
    for (size_t i = 0; i < s_ui.count; ++i)
    {
        auto &marker = s_ui.markers[i];
        float best_score = std::numeric_limits<float>::max();
        int best_x = 0, best_y = 0;
        const auto candidate = [&](int x, int y) {
            x = std::clamp(x, 4, kWidth - kLabelWidth - 4);
            y = std::clamp(y, 4, kHeight - kLabelHeight - 4);
            const float dx = x + kLabelWidth * .5f - marker.target_x;
            const float dy = y + kLabelHeight * .5f - marker.target_y;
            float score = dx * dx + dy * dy;
            if (marker.visible)
            {
                const float old_dx = x - marker.target_label_x, old_dy = y - marker.target_label_y;
                score += .4f * (old_dx * old_dx + old_dy * old_dy);
            }
            for (size_t j = 0; j < i; ++j)
            {
                const auto &other = s_ui.markers[j];
                const float overlap_x = std::min(x + kLabelWidth + 4.0f, other.target_label_x + kLabelWidth + 4) -
                                        std::max(static_cast<float>(x), other.target_label_x);
                const float overlap_y = std::min(y + kLabelHeight + 4.0f, other.target_label_y + kLabelHeight + 4) -
                                        std::max(static_cast<float>(y), other.target_label_y);
                if (overlap_x > 0 && overlap_y > 0) score += 1000000 + overlap_x * overlap_y * 1000;
            }
            for (size_t j = 0; j <= s_ui.count; ++j)
            {
                const float px = j == s_ui.count ? kCenterX : s_ui.markers[j].target_x;
                const float py = j == s_ui.count ? kCenterY : s_ui.markers[j].target_y;
                if (px >= x - 10 && px <= x + kLabelWidth + 10 && py >= y - 10 && py <= y + kLabelHeight + 10)
                    score += 500000;
            }
            if (score < best_score) { best_score = score; best_x = x; best_y = y; }
        };
        if (s_ui.count > 8)
        {
            // A shared set of disjoint slots prevents greedy placement from
            // leaving unusable gaps when all twenty devices are visible.
            for (int y = 4; y <= kHeight - kLabelHeight - 4; y += kLabelHeight + 4)
                for (int x : {4, (kWidth - kLabelWidth) / 2, kWidth - kLabelWidth - 4}) candidate(x, y);
        }
        else
        {
            if (marker.visible) candidate(std::lround(marker.target_label_x), std::lround(marker.target_label_y));
            candidate(std::lround(marker.target_x + (marker.target_x >= kCenterX ? 14 : -kLabelWidth - 14)),
                      std::lround(marker.target_y - kLabelHeight / 2));
            // Try the same bounded slot set for sparse layouts too. Searching
            // every 28 x 22 pixel position caused periodic UI-thread spikes.
            for (int y = 4; y <= kHeight - kLabelHeight - 4; y += kLabelHeight + 4)
                for (int x : {4, (kWidth - kLabelWidth) / 2, kWidth - kLabelWidth - 4}) candidate(x, y);
        }
        marker.target_label_x = best_x;
        marker.target_label_y = best_y;
        marker.layout_x = marker.target_x;
        marker.layout_y = marker.target_y;
    }
}

void invalidate_leader(const Marker &marker)
{
    lv_area_t plot{};
    lv_obj_get_coords(s_ui.plot, &plot);
    const int x = std::lround(marker.x), y = std::lround(marker.y);
    const int end_x = std::lround(std::clamp(marker.x, marker.label_x, marker.label_x + kLabelWidth));
    const int end_y = std::lround(std::clamp(marker.y, marker.label_y, marker.label_y + kLabelHeight));
    const lv_area_t area{plot.x1 + std::min(x, end_x) - 2, plot.y1 + std::min(y, end_y) - 2,
                         plot.x1 + std::max(x, end_x) + 2, plot.y1 + std::max(y, end_y) + 2};
    lv_obj_invalidate_area(s_ui.plot, &area);
}

void draw_leaders(lv_event_t *event)
{
    lv_area_t area{};
    lv_obj_get_coords(s_ui.plot, &area);
    lv_layer_t *layer = lv_event_get_layer(event);
    for (size_t i = 0; i < s_ui.count; ++i)
    {
        const auto &marker = s_ui.markers[i];
        if (!marker.visible) continue;
        lv_draw_line_dsc_t line;
        lv_draw_line_dsc_init(&line);
        line.color = lv_color_hex(CYBER_MUTED);
        line.opa = LV_OPA_40;
        line.width = 1;
        line.p1 = {area.x1 + static_cast<int32_t>(std::lround(marker.x)),
                   area.y1 + static_cast<int32_t>(std::lround(marker.y))};
        line.p2 = {area.x1 + static_cast<int32_t>(std::lround(std::clamp(marker.x, marker.label_x, marker.label_x + kLabelWidth))),
                   area.y1 + static_cast<int32_t>(std::lround(std::clamp(marker.y, marker.label_y, marker.label_y + kLabelHeight)))};
        lv_draw_line(layer, &line);
    }
}

void motion_tick(lv_timer_t *)
{
    const uint32_t now = lv_tick_get();
    const uint32_t elapsed = now - s_ui.motion_ms;
    s_ui.motion_ms = now;
    const float blend = 1.0f - std::exp(-static_cast<float>(elapsed) / 110.0f);
    for (size_t i = 0; i < s_ui.count; ++i)
    {
        auto &marker = s_ui.markers[i];
        if (!marker.visible) continue;
        const int old_x = std::lround(marker.x), old_y = std::lround(marker.y);
        const int old_lx = std::lround(marker.label_x), old_ly = std::lround(marker.label_y);
        marker.x += blend * (marker.target_x - marker.x);
        marker.y += blend * (marker.target_y - marker.y);
        marker.label_x += blend * (marker.target_label_x - marker.label_x);
        marker.label_y += blend * (marker.target_label_y - marker.label_y);
        const int x = std::lround(marker.x), y = std::lround(marker.y);
        const int lx = std::lround(marker.label_x), ly = std::lround(marker.label_y);
        if (old_x != x || old_y != y || old_lx != lx || old_ly != ly)
        {
            Marker previous = marker;
            previous.x = old_x; previous.y = old_y;
            previous.label_x = old_lx; previous.label_y = old_ly;
            invalidate_leader(previous);
            if (old_x != x || old_y != y) lv_obj_set_pos(marker.dot, x - 6, y - 6);
            if (old_lx != lx || old_ly != ly) lv_obj_set_pos(marker.label, lx, ly);
            invalidate_leader(marker);
        }
    }
    if (s_ui.scanning)
    {
        s_ui.sweep_angle = std::fmod(s_ui.sweep_angle + elapsed * 2 * kPi / 4200.0f, 2 * kPi);
        s_ui.sweep_points[0] = {kCenterX, kCenterY};
        s_ui.sweep_points[1] = {kCenterX + static_cast<int32_t>(std::lround(202 * std::cos(s_ui.sweep_angle))),
                                kCenterY + static_cast<int32_t>(std::lround(202 * std::sin(s_ui.sweep_angle)))};
        lv_line_set_points(s_ui.sweep, s_ui.sweep_points, 2);
    }
}

void start_worker(void *)
{
    esp_err_t result = s_requested.load() ? bluetooth_control_set_enabled(true) : ESP_OK;
    if (result == ESP_OK)
    {
        for (unsigned attempt = 0; attempt < 50 && s_requested.load(); ++attempt)
        {
            result = bluetooth_control_scan_start();
            if (result != ESP_ERR_NOT_FINISHED) break;
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        if (result == ESP_ERR_NOT_FINISHED) result = ESP_ERR_TIMEOUT;
    }
    if (!s_requested.load())
    {
        (void)bluetooth_control_scan_stop();
        result = ESP_OK;
    }
    s_result.store(result);
    s_starting.store(false);
    vTaskDelete(nullptr);
}

void request_start()
{
    // Discovery outlives the page; reopening reuses a running scanner/worker.
    s_requested.store(true);
    if (bluetooth_control_scan_is_active()) return;
    if (s_starting.exchange(true)) return;
    s_result.store(ESP_OK);
    if (xTaskCreate(start_worker, "ble_radar_start", 4096, nullptr, 5, nullptr) != pdPASS)
    {
        s_result.store(ESP_ERR_NO_MEM);
        s_requested.store(false);
        s_starting.store(false);
    }
}

void update(Page *)
{
    const bool starting = s_starting.load();
    const bool active = bluetooth_control_scan_is_active();
    s_ui.scanning = active;
    if (active) lv_obj_remove_flag(s_ui.sweep, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s_ui.sweep, LV_OBJ_FLAG_HIDDEN);
    const esp_err_t result = s_result.load();
    set_text_if_changed(lv_obj_get_child(s_ui.toggle, 0), starting ? "STARTING..." : active ? "PAUSE" : "START SCAN");
    if (starting) lv_obj_add_state(s_ui.toggle, LV_STATE_DISABLED);
    else lv_obj_remove_state(s_ui.toggle, LV_STATE_DISABLED);

    bluetooth_scan_result_t devices[BLUETOOTH_SCAN_MAX_DEVICES]{};
    const size_t count = bluetooth_control_scan_get_results(devices, BLUETOOTH_SCAN_MAX_DEVICES);
    char status[128];
    if (starting) std::snprintf(status, sizeof(status), "Starting Bluetooth and scanner...");
    else if (result != ESP_OK)
        std::snprintf(status, sizeof(status), "SCAN FAILED / %s / tap START SCAN to retry", esp_err_to_name(result));
    else std::snprintf(status, sizeof(status), "%s / %u OF %u NAMED DEVICES%s", active ? "SCANNING" : "PAUSED",
                                static_cast<unsigned>(count), BLUETOOTH_SCAN_MAX_DEVICES,
                                count == BLUETOOTH_SCAN_MAX_DEVICES ? " / FULL - CLEAR TO RESCAN" : "");
    set_text_if_changed(s_ui.status, status);
    lv_obj_set_style_text_color(s_ui.status, lv_color_hex(result == ESP_OK ? CYBER_MUTED : CYBER_MAGENTA), 0);
    if (count) lv_obj_add_flag(s_ui.empty, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_remove_flag(s_ui.empty, LV_OBJ_FLAG_HIDDEN);
    set_text_if_changed(s_ui.empty, active || starting ? "Waiting for named BLE devices..." : "Tap START SCAN to find named BLE devices.");

    const uint32_t now = static_cast<uint32_t>(esp_timer_get_time() / 1000ULL);
    bool layout_changed = s_ui.count != count;
    s_ui.count = count;
    for (size_t i = 0; i < BLUETOOTH_SCAN_MAX_DEVICES; ++i)
    {
        Marker &marker = s_ui.markers[i];
        if (i >= count)
        {
            if (marker.visible) invalidate_leader(marker);
            lv_obj_add_flag(marker.root, LV_OBJ_FLAG_HIDDEN);
            marker.visible = false;
            continue;
        }
        const auto &device = devices[i];
        const uint32_t age = (now - device.last_seen_ms) / 1000U;
        const bool stale = age >= 10U;
        if (device.address_type != marker.device.address_type || std::strcmp(device.address, marker.device.address))
        {
            if (marker.visible) invalidate_leader(marker);
            marker.visible = false;
            if (s_ui.selected == i) s_ui.selected = BLUETOOTH_SCAN_MAX_DEVICES;
        }
        const bool new_marker = !marker.visible;
        const bool name_changed = new_marker || std::strcmp(device.name, marker.device.name);
        const bool signal_changed = new_marker || device.rssi_dbm != marker.device.rssi_dbm || stale != marker.stale;
        const float angle = device_angle(device), radius = device_radius(device.rssi_dbm);
        marker.target_x = kCenterX + radius * std::cos(angle);
        marker.target_y = kCenterY + radius * std::sin(angle);
        const float dx = marker.target_x - marker.layout_x, dy = marker.target_y - marker.layout_y;
        layout_changed |= new_marker || dx * dx + dy * dy >= 144;
        if (name_changed) lv_label_set_text(marker.name, device.name);
        if (signal_changed)
        {
            const unsigned distance = estimated_distance_tenths(device.rssi_dbm);
            lv_label_set_text_fmt(marker.rssi, "%d dBm / ~%u.%u m%s", device.rssi_dbm,
                             distance / 10, distance % 10, stale ? " / LOST" : "");
        }
        if (new_marker || stale != marker.stale)
        {
            lv_obj_set_style_bg_color(marker.dot, lv_color_hex(stale ? CYBER_MUTED : CYBER_YELLOW_GREEN), 0);
            lv_obj_set_style_text_color(marker.name, lv_color_hex(stale ? CYBER_MUTED : CYBER_TEXT), 0);
            lv_obj_set_style_text_color(marker.rssi, lv_color_hex(stale ? CYBER_MUTED : CYBER_YELLOW_GREEN), 0);
        }
        marker.device = device;
        marker.stale = stale;
    }
    if (layout_changed) layout_labels();
    for (size_t i = 0; i < count; ++i)
    {
        auto &marker = s_ui.markers[i];
        if (!marker.visible)
        {
            marker.x = marker.target_x;
            marker.y = marker.target_y;
            marker.label_x = marker.target_label_x;
            marker.label_y = marker.target_label_y;
            lv_obj_set_pos(marker.dot, std::lround(marker.x) - 6, std::lround(marker.y) - 6);
            lv_obj_set_pos(marker.label, std::lround(marker.label_x), std::lround(marker.label_y));
            lv_obj_remove_flag(marker.root, LV_OBJ_FLAG_HIDDEN);
            lv_obj_fade_in(marker.root, 180, 0);
            marker.visible = true;
        }
    }
    refresh_detail();
}

void toggle_clicked(lv_event_t *event)
{
    if (bluetooth_control_scan_is_active())
    {
        s_requested.store(false);
        s_result.store(bluetooth_control_scan_stop());
    }
    else request_start();
    update(static_cast<Page *>(lv_event_get_user_data(event)));
}

void clear_clicked(lv_event_t *event)
{
    bluetooth_control_scan_clear();
    s_ui.selected = BLUETOOTH_SCAN_MAX_DEVICES;
    update(static_cast<Page *>(lv_event_get_user_data(event)));
}

void radar_gesture(lv_event_t *event)
{
    lv_indev_t *input = lv_indev_active();
    if (input && lv_indev_get_gesture_dir(input) == LV_DIR_RIGHT)
        page_ui_back_gesture(static_cast<Page *>(lv_event_get_user_data(event)), GESTURE_RIGHT);
}

void create(Page *page)
{
    s_ui = {};
    s_result.store(ESP_OK);
    page_ui_setup(page, "BLE RADAR", "NEARBY DEVICES");
    s_ui.toggle = page_ui_button(page->root, nullptr, "START SCAN", 204, 52, toggle_clicked, page);
    lv_obj_set_pos(s_ui.toggle, 28, PAGE_UI_CONTENT_Y);
    lv_obj_t *clear = page_ui_button(page->root, nullptr, "CLEAR", 180, 52, clear_clicked, page);
    lv_obj_set_pos(clear, 248, PAGE_UI_CONTENT_Y);
    s_ui.status = text(page->root, "", 28, 192, 664, &lv_font_ShareTechMono1_16, CYBER_MUTED);
    s_ui.plot = page_ui_panel(page->root, 28, 212, kWidth, kHeight, CYBER_BG);
    page_ui_apply_panel_style(s_ui.plot, CYBER_BG);
    lv_obj_add_flag(s_ui.plot, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_ui.plot, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLL_CHAIN_VER |
        LV_OBJ_FLAG_SCROLL_CHAIN_HOR | LV_OBJ_FLAG_GESTURE_BUBBLE | LV_OBJ_FLAG_SCROLL_ELASTIC));
    lv_obj_add_event_cb(s_ui.plot, radar_gesture, LV_EVENT_GESTURE, page);
    lv_obj_add_event_cb(s_ui.plot, draw_leaders, LV_EVENT_DRAW_MAIN, nullptr);
    for (int radius : {64, 128, 204})
    {
        lv_obj_t *ring = page_ui_panel(s_ui.plot, kCenterX - radius, kCenterY - radius,
                                        radius * 2 + 1, radius * 2 + 1, CYBER_BG);
        lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, 0);
        lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(ring, 1, 0);
        lv_obj_set_style_border_color(ring, lv_color_hex(CYBER_MUTED), 0);
        lv_obj_set_style_border_opa(ring, LV_OPA_40, 0);
        lv_obj_remove_flag(ring, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_obj_t *horizontal = page_ui_panel(s_ui.plot, kCenterX - 204, kCenterY, 409, 1, CYBER_GRID);
    lv_obj_t *vertical = page_ui_panel(s_ui.plot, kCenterX, kCenterY - 204, 1, 409, CYBER_GRID);
    lv_obj_remove_flag(horizontal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(vertical, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *center = page_ui_panel(s_ui.plot, kCenterX - 3, kCenterY - 3, 7, 7, CYBER_YELLOW_GREEN);
    lv_obj_set_style_radius(center, LV_RADIUS_CIRCLE, 0);
    lv_obj_remove_flag(center, LV_OBJ_FLAG_CLICKABLE);
    s_ui.sweep = lv_line_create(s_ui.plot);
    lv_obj_set_style_line_color(s_ui.sweep, lv_color_hex(CYBER_YELLOW_GREEN), 0);
    lv_obj_set_style_line_opa(s_ui.sweep, LV_OPA_30, 0);
    lv_obj_set_style_line_width(s_ui.sweep, 1, 0);
    lv_obj_remove_flag(s_ui.sweep, LV_OBJ_FLAG_CLICKABLE);
    s_ui.empty = text(s_ui.plot, "", kCenterX - 192, kCenterY - 24, 384, &lv_font_ShareTechMono1_16, CYBER_TEXT);
    lv_label_set_long_mode(s_ui.empty, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_bg_color(s_ui.empty, lv_color_hex(CYBER_BG), 0);
    lv_obj_set_style_bg_opa(s_ui.empty, LV_OPA_90, 0);
    lv_obj_set_style_pad_ver(s_ui.empty, 8, 0);
    lv_obj_set_style_text_align(s_ui.empty, LV_TEXT_ALIGN_CENTER, 0);
    for (size_t i = 0; i < BLUETOOTH_SCAN_MAX_DEVICES; ++i)
    {
        Marker &marker = s_ui.markers[i];
        marker.root = page_ui_panel(s_ui.plot, 0, 0, kWidth, kHeight, CYBER_BG);
        lv_obj_set_style_bg_opa(marker.root, LV_OPA_TRANSP, 0);
        lv_obj_remove_flag(marker.root, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(marker.root, LV_OBJ_FLAG_GESTURE_BUBBLE);
        marker.dot = page_ui_panel(marker.root, 0, 0, 13, 13, CYBER_YELLOW_GREEN);
        lv_obj_set_style_radius(marker.dot, LV_RADIUS_CIRCLE, 0);
        marker.label = page_ui_panel(marker.root, 0, 0, kLabelWidth, kLabelHeight, CYBER_BG);
        lv_obj_set_style_radius(marker.label, 0, 0);
        lv_obj_set_style_bg_opa(marker.label, LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_opa(marker.label, LV_OPA_TRANSP, LV_STATE_PRESSED);
        marker.name = text(marker.label, "", 2, 0, kLabelWidth - 4, &kNameFont, CYBER_TEXT);
        lv_obj_set_height(marker.name, 18);
        lv_obj_set_style_text_letter_space(marker.name, 0, 0);
        marker.rssi = text(marker.label, "", 2, 20, kLabelWidth - 4, &lv_font_ShareTechMono1_12, CYBER_YELLOW_GREEN);
        lv_obj_set_style_text_letter_space(marker.rssi, 0, 0);
        for (lv_obj_t *target : {marker.dot, marker.label})
        {
            lv_obj_add_flag(target, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_flag(target, LV_OBJ_FLAG_GESTURE_BUBBLE);
            lv_obj_add_event_cb(target, marker_clicked, LV_EVENT_CLICKED, &marker);
        }
        lv_obj_add_flag(marker.root, LV_OBJ_FLAG_HIDDEN);
    }
    s_ui.detail = text(page->root, "", 28, 660, 664, &kNameFont, CYBER_TEXT);
    lv_obj_set_height(s_ui.detail, 20);
    lv_obj_set_style_text_letter_space(s_ui.detail, 0, 0);
    text(page->root, "Distance is approximate / random angle is not a measured bearing", 28, 688, 664,
         &lv_font_ShareTechMono1_16, CYBER_MUTED);
    s_ui.motion_ms = lv_tick_get();
    s_ui.motion_timer = lv_timer_create(motion_tick, 40, nullptr);
    lv_obj_fade_in(s_ui.plot, 240, 0);
    request_start();
    update(page);
}

void destroy(Page *)
{
    if (s_ui.motion_timer) lv_timer_del(s_ui.motion_timer);
    // Only release LVGL state. PAUSE or Bluetooth off explicitly stops scanning.
    s_ui = {};
}
void leave(Page *) { (void)ui_page_destroy(PAGE_BLE_RADAR); }
} // namespace

extern "C" void ble_radar_page_register(void)
{
    Page page{};
    page.id = PAGE_BLE_RADAR;
    page.name = "ble_radar";
    page.on_create = create;
    page.on_destroy = destroy;
    page.on_leave = leave;
    page.page_timer = update;
    page.timer_interval_ms = 500;
    page.on_gesture = page_ui_back_gesture;
    ui_page_register(&page);
}
