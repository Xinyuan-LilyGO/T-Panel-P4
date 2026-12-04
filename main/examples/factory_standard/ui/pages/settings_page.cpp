#include "page_common.h"

#include <stdbool.h>
#include <cstdint>
#include <cstdio>
#include <string.h>
#include <atomic>
#include <initializer_list>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <app/services/bluetooth_control.h>
#include <app/services/set_control.hpp>
#include <app/services/wifi_control.h>

typedef enum
{
    SETTINGS_ACTION_NONE,
    SETTINGS_ACTION_SD_MSC,
    SETTINGS_ACTION_SHIP,
    SETTINGS_ACTION_SLEEP_MODE,
    SETTINGS_ACTION_DEEP_SLEEP,
    SETTINGS_ACTION_LIGHT_SLEEP,
    SETTINGS_ACTION_CHECK,
} settings_action_t;

static lv_obj_t *s_settings_popup;
static lv_obj_t *s_settings_popup_body;
static lv_obj_t *s_settings_popup_title;
static lv_obj_t *s_wifi_status;
static lv_timer_t *s_wifi_status_timer;
static lv_obj_t *s_bluetooth_status;
static lv_timer_t *s_bluetooth_status_timer;
static lv_obj_t *s_bluetooth_info_names[5];
static lv_obj_t *s_bluetooth_info_values[5];
static lv_obj_t *s_radio_visual[2];
static lv_obj_t *s_radio_icon[2];
static lv_obj_t *s_wifi_network;
static lv_obj_t *s_wifi_note;
static lv_obj_t *s_settings_popup_message;
static lv_obj_t *s_settings_popup_yes;
static lv_obj_t *s_settings_popup_no;
static lv_obj_t *s_settings_popup_alt;
static lv_obj_t *s_settings_popup_x;
static lv_obj_t *s_brightness_slider;
static lv_obj_t *s_brightness_value;
static lv_timer_t *s_monitor_timer;
static lv_obj_t *s_monitor_scroll;
static lv_obj_t *s_monitor_dashboard;
static lv_obj_t *s_monitor_names[12];
static lv_obj_t *s_monitor_values[12];
static lv_obj_t *s_monitor_details;
static lv_obj_t *s_monitor_details_button;
static lv_obj_t *s_monitor_gauge;
static lv_obj_t *s_monitor_percent;
static lv_obj_t *s_monitor_state;
static lv_obj_t *s_monitor_stage;
static lv_obj_t *s_monitor_source;
static lv_obj_t *s_monitor_source_voltage;
static lv_obj_t *s_monitor_flow;
static lv_obj_t *s_monitor_metrics[3];
static lv_obj_t *s_monitor_health;
static const char *const kPowerFields[] = {
    "BATTERY", "BAT VOLTAGE", "BAT CURRENT", "BAT POWER", "VBUS VOLTAGE",
    "VBUS PRESENT", "BAT PRESENT", "DIRECTION", "CHARGE STATE",
    "THERMAL LIMIT", "INPUT LIMIT", "FAULT"};
static lv_obj_t *s_charger_toggle;
static lv_obj_t *s_check_lines[8];
static lv_obj_t *s_check_names[8];
static lv_obj_t *s_check_values[8];
static const char *const kSdFields[] = {
    "TYPE", "NAME", "CAPACITY", "SECTOR SIZE", "BUS WIDTH", "FREQUENCY", "ACCESS"};
static lv_obj_t *s_sd_content;
static lv_obj_t *s_sd_dashboard;
static lv_obj_t *s_sd_details;
static lv_obj_t *s_sd_details_button;
static lv_obj_t *s_sd_info_values[7];
static lv_obj_t *s_sd_card_outline;
static lv_obj_t *s_sd_capacity;
static lv_obj_t *s_sd_name;
static lv_obj_t *s_sd_type;
static lv_obj_t *s_sd_target;
static lv_obj_t *s_sd_flow;
static lv_obj_t *s_sd_access;
static lv_obj_t *s_sd_note;
static lv_obj_t *s_sd_error;
static lv_obj_t *s_sd_msc_toggle;
static settings_action_t s_settings_action;
static lv_obj_t *s_wifi_toggle;
static lv_obj_t *s_bluetooth_toggle;
static lv_obj_t *s_wifi_scan;
static lv_obj_t *s_wifi_connect;
static lv_obj_t *s_wifi_ssid;
static lv_obj_t *s_wifi_password;
static lv_obj_t *s_wifi_keyboard;
static lv_obj_t *s_wifi_results;
static lv_obj_t *s_wifi_close;
static lv_timer_t *s_overview_timer;
static lv_obj_t *s_overview_wifi;
static lv_obj_t *s_overview_wifi_state;
static lv_obj_t *s_overview_bluetooth;
static lv_obj_t *s_overview_bluetooth_icon;
static lv_obj_t *s_overview_bluetooth_state;
static lv_obj_t *s_overview_battery;
static lv_obj_t *s_overview_power;
static lv_obj_t *s_overview_msc;
static constexpr uint32_t kSettingsMuted = 0x96909F;
static constexpr std::uint8_t kShipUiCount = 7U;
static constexpr std::uint8_t kFlowUiCapacity = 10U;
static constexpr std::uint8_t kShipUiStepIds[kShipUiCount] = {1U, 2U, 4U, 5U, 6U, 3U, 9U};
static lv_obj_t *s_ship_steps[kFlowUiCapacity];
static lv_obj_t *s_ship_names[kFlowUiCapacity];
static lv_obj_t *s_ship_lines[kFlowUiCapacity];
static bool s_ship_running;
static lv_timer_t *s_ship_refresh_timer;
static std::atomic<std::uint8_t> s_ship_state[kFlowUiCapacity];
static std::atomic<int> s_ship_result[kFlowUiCapacity];
static std::atomic<bool> s_ship_done;
static std::atomic<int> s_ship_overall_result;
static std::uint8_t s_flow_count = kShipUiCount;
static char s_wifi_scan_text[480];
static char s_wifi_ssids[16][33];
static size_t s_wifi_ssid_count;
static std::atomic<bool> s_wifi_scan_done;
static std::atomic<int> s_wifi_scan_result;
static std::atomic<bool> s_wifi_scan_running;
static lv_timer_t *s_wifi_scan_timer;
static constexpr std::size_t kCheckUiCount = 8U;
static lv_obj_t *settings_wifi_result_button(const char *ssid, const char *signal, lv_coord_t y);
static void settings_bluetooth_info_refresh(void);
static void settings_wifi_status_refresh(lv_timer_t *timer);

static void settings_overview_refresh(lv_timer_t *)
{
    char status[96]{};
    const bool wifi_enabled = wifi_control_is_enabled();
    lv_label_set_text(s_overview_wifi_state, wifi_enabled ? "ON" : "OFF");
    const char *network = wifi_enabled ? "NOT CONNECTED" : "DISABLED";
    if (wifi_enabled && wifi_control_get_status(status, sizeof(status)) == ESP_OK)
    {
        const char *ssid = strstr(status, "CONNECTED // ");
        if (ssid != NULL && strstr(status, "DISCONNECTED") == NULL)
            network = ssid + strlen("CONNECTED // ");
        else if (strstr(status, "DISCONNECTED") == NULL && strstr(status, "CONNECTED") != NULL)
            network = "CONNECTED";
    }
    lv_label_set_text(s_overview_wifi, network);
    const bool bluetooth_enabled = bluetooth_control_is_enabled();
    lv_obj_set_style_text_opa(s_overview_bluetooth_icon, bluetooth_enabled ? LV_OPA_COVER : 21, 0);
    lv_label_set_text(s_overview_bluetooth_state, bluetooth_enabled ? "ON" : "OFF");
    lv_label_set_text(s_overview_bluetooth, !bluetooth_enabled ? "DISABLED" :
                      bluetooth_control_scan_is_active() ?
                          (bluetooth_control_is_connected() ? "CONNECTED / SCAN" : "SCANNING") :
                      bluetooth_control_is_connected() ? "CONNECTED" : "ENABLED");
    lv_label_set_text(s_overview_msc, settings_control_is_sd_msc_enabled() ? "ON" : "OFF");

    char power[512]{};
    lv_label_set_text(s_overview_battery, "--%");
    lv_label_set_text(s_overview_power, "UNAVAILABLE");
    if (settings_control_read_power(power, sizeof(power)) != ESP_OK)
        return;
    const char *battery = strncmp(power, "BATTERY\t", 8) == 0 ? power + 8 : NULL;
    unsigned percent = 0;
    if (battery != NULL && std::sscanf(battery, "%u%%", &percent) == 1 && percent <= 100U)
        lv_label_set_text_fmt(s_overview_battery, "%u%%", percent);
    const char *vbus = strstr(power, "\nVBUS PRESENT\t");
    if (vbus != NULL)
        lv_label_set_text(s_overview_power,
                          strncmp(vbus + strlen("\nVBUS PRESENT\t"), "YES", 3) == 0
                              ? "USB POWER" : "BATTERY POWER");
}

static void settings_wifi_scan_worker(void *)
{
    s_wifi_scan_result.store(wifi_control_scan(s_wifi_scan_text, sizeof(s_wifi_scan_text)));
    s_wifi_scan_done.store(true);
    vTaskDelete(NULL);
}

static void settings_wifi_scan_refresh(lv_timer_t *timer)
{
    (void)timer;
    if (!s_wifi_scan_done.exchange(false))
        return;
    s_wifi_scan_running.store(false);
    lv_timer_pause(s_wifi_scan_timer);
    if (s_settings_popup == NULL || lv_obj_has_flag(s_settings_popup, LV_OBJ_FLAG_HIDDEN) ||
        lv_obj_has_flag(s_wifi_status, LV_OBJ_FLAG_HIDDEN))
        return;
    lv_obj_clear_state(s_wifi_toggle, LV_STATE_DISABLED);
    lv_obj_clear_state(s_wifi_scan, LV_STATE_DISABLED);
    lv_obj_clear_state(s_wifi_connect, LV_STATE_DISABLED);
    settings_wifi_status_refresh(NULL);
    const esp_err_t result = static_cast<esp_err_t>(s_wifi_scan_result.load());
    if (result != ESP_OK)
    {
        lv_label_set_text_fmt(s_wifi_note, "SCAN FAILED: %s",
                              esp_err_to_name(result));
        return;
    }
    lv_label_set_text(s_wifi_note, "SELECT A NETWORK TO CONNECT");
    lv_obj_clear_flag(s_wifi_results, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clean(s_wifi_results);
    lv_obj_scroll_to_y(s_wifi_results, 0, LV_ANIM_OFF);
    s_wifi_ssid_count = 0U;
    char *line = s_wifi_scan_text;
    while (*line != '\0' && s_wifi_ssid_count < 8U)
    {
        char *end = line;
        while (*end != '\0' && *end != '\n')
            ++end;
        char *details = strchr(line, '\t');
        if (details == NULL || details >= end)
            details = end;
        size_t length = (size_t)(details - line);
        while (length > 0U && (line[length - 1] == '\r' || line[length - 1] == ' '))
            --length;
        if (details < end && length > 0U && length < sizeof(s_wifi_ssids[0]))
        {
            memcpy(s_wifi_ssids[s_wifi_ssid_count], line, length);
            s_wifi_ssids[s_wifi_ssid_count][length] = '\0';
            char signal[32]{};
            const size_t signal_length = static_cast<size_t>(end - details - 1);
            std::snprintf(signal, sizeof(signal), "%.*s", static_cast<int>(signal_length), details + 1);
            settings_wifi_result_button(s_wifi_ssids[s_wifi_ssid_count], signal,
                                        (lv_coord_t)s_wifi_ssid_count * 48);
            ++s_wifi_ssid_count;
        }
        line = *end == '\n' ? end + 1 : end;
    }
    if (s_wifi_ssid_count == 0U)
        lv_label_set_text(s_wifi_note, "NO NETWORKS FOUND");
}

static const char *settings_ship_step_name(std::uint8_t step)
{
    static const char *const names[] = {
        "SD CARD", "CAMERA", "TOUCH", "AUDIO", "LORA", "DISPLAY", "FINALIZE"};
    return step < kShipUiCount ? names[step] : "UNKNOWN";
}

extern "C" void settings_ship_progress_reset(void)
{
    s_flow_count = kShipUiCount;
    for (std::uint8_t index = 0; index < kShipUiCount; ++index)
    {
        s_ship_state[index].store(0U);
        s_ship_result[index].store(ESP_OK);
        if (s_ship_steps[index] == NULL)
            continue;
        lv_label_set_text(s_ship_steps[index], "WAITING");
        lv_label_set_text(s_ship_names[index], settings_ship_step_name(index));
        lv_obj_set_style_text_color(s_ship_steps[index], lv_color_hex(CYBER_YELLOW_GREEN), 0);
        lv_obj_clear_flag(s_ship_names[index], LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ship_lines[index], LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_ship_steps[index], LV_OBJ_FLAG_HIDDEN);
    }
}

extern "C" void settings_sleep_progress_reset(std::uint8_t mode)
{
    static const char *const deep_names[] = {
        "CONFIG WAKEUP", "SD CARD", "CAMERA", "TOUCH", "AUDIO", "LORA",
        "DISPLAY", "RELEASE RESOURCES", "HOLD OUTPUTS LOW", "ENTER DEEP SLEEP"};
    // Light sleep uses a confirmation-only dialog. Its progress rows are
    // intentionally hidden; the action itself is confirmed with YES.
    s_flow_count = mode == 0U ? 10U : 0U;
    for (std::uint8_t index = 0; index < kFlowUiCapacity; ++index)
    {
        s_ship_state[index].store(0U);
        s_ship_result[index].store(ESP_OK);
        if (s_ship_steps[index] == NULL)
            continue;
        if (mode == 0U)
        {
            lv_label_set_text(s_ship_names[index], deep_names[index]);
            lv_label_set_text(s_ship_steps[index], "WAITING");
            lv_obj_set_style_text_color(s_ship_steps[index],
                                        lv_color_hex(CYBER_YELLOW_GREEN), 0);
            lv_obj_clear_flag(s_ship_names[index], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_ship_lines[index], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_ship_steps[index], LV_OBJ_FLAG_HIDDEN);
        }
        else
        {
            lv_obj_add_flag(s_ship_names[index], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_ship_lines[index], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_ship_steps[index], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

extern "C" void settings_sleep_progress_update(std::uint8_t step, bool complete,
                                                 esp_err_t result)
{
    if (step >= s_flow_count)
        return;
    s_ship_result[step].store(result);
    s_ship_state[step].store(complete ? 2U : 1U);
}

extern "C" void settings_ship_progress_update(std::uint8_t step, bool complete,
                                               esp_err_t result)
{
    for (std::uint8_t row = 0; row < kShipUiCount; ++row)
    {
        if (kShipUiStepIds[row] == step)
        {
            s_ship_result[row].store(result);
            s_ship_state[row].store(complete ? 2U : 1U);
            return;
        }
    }
}

static void settings_ship_ui_refresh(lv_timer_t *timer)
{
    (void)timer;
    for (std::uint8_t step = 0; step < s_flow_count; ++step)
    {
        if (s_ship_steps[step] == NULL)
            continue;
        const std::uint8_t state = s_ship_state[step].load();
        if (state == 0U)
            continue;
        const esp_err_t result = static_cast<esp_err_t>(s_ship_result[step].load());
        if (state == 1U)
        {
            lv_label_set_text(s_ship_steps[step], "RUNNING");
            lv_obj_set_style_text_color(s_ship_steps[step], lv_color_hex(CYBER_YELLOW), 0);
        }
        else if (result == ESP_OK)
        {
            lv_label_set_text(s_ship_steps[step], "COMPLETE");
            lv_obj_set_style_text_color(s_ship_steps[step], lv_color_hex(CYBER_GREEN), 0);
        }
        else
        {
            lv_label_set_text_fmt(s_ship_steps[step], "FAILED: %s", esp_err_to_name(result));
            lv_obj_set_style_text_color(s_ship_steps[step], lv_color_hex(CYBER_MAGENTA), 0);
        }
    }
    if (s_ship_done.load())
    {
        s_ship_running = false;
        const esp_err_t result = static_cast<esp_err_t>(s_ship_overall_result.load());
        lv_obj_set_height(s_settings_popup_message, 40);
        if (result == ESP_ERR_INVALID_STATE &&
            s_settings_action == SETTINGS_ACTION_LIGHT_SLEEP &&
            s_ship_result[3].load() == ESP_ERR_INVALID_STATE &&
            s_ship_state[0].load() == 0U && s_ship_state[1].load() == 0U &&
            s_ship_state[2].load() == 0U)
            lv_label_set_text(s_settings_popup_message,
                              "STOP RECORDING OR MUSIC\nBEFORE LIGHT SLEEP");
        else if (result != ESP_OK)
            lv_label_set_text_fmt(s_settings_popup_message,
                                  s_settings_action == SETTINGS_ACTION_SHIP
                                      ? "SHUTDOWN FAILED\n%s"
                                      : "SLEEP FAILED\n%s",
                                  esp_err_to_name(result));
        else if (s_settings_action == SETTINGS_ACTION_LIGHT_SLEEP)
            lv_label_set_text(s_settings_popup_message, "LIGHT SLEEP COMPLETE");
        else if (s_settings_action == SETTINGS_ACTION_SHIP)
            lv_label_set_text(s_settings_popup_message, "SHUTDOWN COMPLETE");
        else
            lv_label_set_text(s_settings_popup_message, "SLEEP COMPLETE");
        if (s_ship_refresh_timer != NULL)
            lv_timer_pause(s_ship_refresh_timer);
    }
}

static void settings_ship_worker(void *argument)
{
    (void)argument;
    const esp_err_t result = settings_control_enter_ship_mode();
    s_ship_overall_result.store(result);
    s_ship_done.store(true);
    vTaskDelete(NULL);
}

static void settings_sleep_worker(void *argument)
{
    const settings_action_t action = static_cast<settings_action_t>(
        reinterpret_cast<uintptr_t>(argument));
    const esp_err_t result = action == SETTINGS_ACTION_DEEP_SLEEP
                                 ? settings_control_enter_deep_sleep()
                                 : settings_control_enter_light_sleep();
    s_ship_overall_result.store(result);
    s_ship_done.store(true);
    vTaskDelete(NULL);
}

static void settings_ship_start(void)
{
    if (s_ship_running)
        return;
    s_ship_running = true;
    s_ship_done.store(false);
    if (s_ship_refresh_timer != NULL)
        lv_timer_resume(s_ship_refresh_timer);
    if (xTaskCreate(settings_ship_worker, "ship_mode", 4096, NULL, 5, NULL) != pdPASS)
    {
        s_ship_running = false;
        lv_timer_pause(s_ship_refresh_timer);
        lv_label_set_text(s_settings_popup_message, "SHUTDOWN FAILED: NO TASK MEMORY");
    }
}

static void settings_sleep_start(settings_action_t action)
{
    if (s_ship_running)
        return;
    s_ship_running = true;
    s_ship_done.store(false);
    if (s_ship_refresh_timer != NULL)
        lv_timer_resume(s_ship_refresh_timer);
    if (xTaskCreate(settings_sleep_worker, "sleep_mode", 8192,
                    reinterpret_cast<void *>(static_cast<uintptr_t>(action)), 5, NULL) != pdPASS)
    {
        s_ship_running = false;
        lv_timer_pause(s_ship_refresh_timer);
        lv_label_set_text(s_settings_popup_message, "SLEEP FAILED: NO TASK MEMORY");
    }
}

static void settings_wifi_keyboard_show(lv_obj_t *textarea)
{
    if (textarea == NULL || s_wifi_keyboard == NULL)
        return;
    lv_keyboard_set_textarea(s_wifi_keyboard, textarea);
    lv_obj_clear_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_wifi_keyboard);
    lv_obj_add_state(textarea, LV_STATE_FOCUSED);
    lv_textarea_set_cursor_pos(textarea, LV_TEXTAREA_CURSOR_LAST);
}

static void settings_wifi_keyboard_event_cb(lv_event_t *event)
{
    const lv_event_code_t code = lv_event_get_code(event);
    if (code != LV_EVENT_READY && code != LV_EVENT_CANCEL)
        return;
    if (s_wifi_keyboard != NULL)
    {
        lv_obj_add_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN);
        lv_keyboard_set_textarea(s_wifi_keyboard, NULL);
    }
    if (s_wifi_password != NULL)
        lv_obj_clear_state(s_wifi_password, LV_STATE_FOCUSED);
    if (code == LV_EVENT_READY && s_wifi_note != NULL)
        lv_label_set_text(s_wifi_note, "PASSWORD READY - PRESS CONNECT");
}

static void settings_panel_style(lv_obj_t *panel, uint32_t color)
{
    lv_obj_set_style_bg_color(panel,
                              color == CYBER_PANEL
                                  ? page_ui_card_background_color()
                                  : lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(panel, 0, 0);
    lv_obj_set_style_radius(panel, 0, 0);
    lv_obj_set_style_pad_all(panel, 0, 0);
    lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
}

static lv_obj_t *settings_button(lv_obj_t *parent, const char *text,
                                 lv_coord_t x, lv_coord_t y, lv_coord_t width,
                                 lv_coord_t height, lv_event_cb_t callback,
                                 void *user_data, uint32_t color)
{
    lv_obj_t *button = page_ui_button(parent, NULL, text, width, height,
                                      callback, user_data);
    lv_obj_set_pos(button, x, y);
    lv_obj_set_style_bg_color(button, lv_color_hex(CYBER_PANEL), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(color), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(button, LV_OPA_40, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(button, 0, 0);
    lv_obj_set_style_radius(button, 0, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(button, 0), lv_color_hex(color), 0);
    lv_obj_set_size(lv_obj_get_child(button, 0), LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_align(lv_obj_get_child(button, 0), LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_text_align(lv_obj_get_child(button, 0), LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_shadow_width(button, 8, 0);
    lv_obj_set_style_shadow_color(button, lv_color_hex(color), 0);
    lv_obj_set_style_shadow_opa(button, LV_OPA_20, 0);
    page_ui_add_top_left_bottom_right_brackets(
        button, width, height, color, 2);
    return button;
}

static void settings_check_rows_hide(void)
{
    for (std::size_t index = 0; index < kCheckUiCount; ++index)
    {
        if (s_check_lines[index] != NULL)
            lv_obj_add_flag(s_check_lines[index], LV_OBJ_FLAG_HIDDEN);
        if (s_check_names[index] != NULL)
            lv_obj_add_flag(s_check_names[index], LV_OBJ_FLAG_HIDDEN);
        if (s_check_values[index] != NULL)
            lv_obj_add_flag(s_check_values[index], LV_OBJ_FLAG_HIDDEN);
    }
}

static bool settings_check_rows_show(char *check_text)
{
    if (check_text == NULL)
        return false;

    std::size_t index = 0U;
    char *save = NULL;
    char *line = strtok_r(check_text, "\n", &save);
    while (line != NULL && index < kCheckUiCount)
    {
        char *separator = strchr(line, '\t');
        if (separator != NULL)
        {
            *separator = '\0';
            const char *value = separator + 1;
            const bool passed = strncmp(value, "OK", 2) == 0 &&
                                (value[2] == '\0' || value[2] == ' ' || value[2] == '(');
            lv_label_set_text(s_check_names[index], line);
            lv_label_set_text(s_check_values[index], value);
            lv_obj_set_style_text_color(s_check_values[index],
                                        lv_color_hex(passed ? CYBER_GREEN : CYBER_MAGENTA), 0);
            lv_obj_clear_flag(s_check_names[index], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_check_values[index], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_check_lines[index], LV_OBJ_FLAG_HIDDEN);
            ++index;
        }
        line = strtok_r(NULL, "\n", &save);
    }
    return index == kCheckUiCount;
}

static void settings_popup_close_cb(lv_event_t *event)
{
    (void)event;
    if (s_ship_running)
        return;
    if (s_settings_popup != NULL)
        lv_obj_add_flag(s_settings_popup, LV_OBJ_FLAG_HIDDEN);
    settings_check_rows_hide();
    if (s_wifi_status != NULL)
        lv_obj_add_flag(s_wifi_status, LV_OBJ_FLAG_HIDDEN);
    if (s_bluetooth_status != NULL)
        lv_obj_add_flag(s_bluetooth_status, LV_OBJ_FLAG_HIDDEN);
    if (s_wifi_status_timer != NULL)
        lv_timer_pause(s_wifi_status_timer);
    if (s_bluetooth_status_timer != NULL)
        lv_timer_pause(s_bluetooth_status_timer);
    s_settings_action = SETTINGS_ACTION_NONE;
    if (s_monitor_timer != NULL)
    {
        lv_timer_del(s_monitor_timer);
        s_monitor_timer = NULL;
    }
    if (s_wifi_keyboard != NULL)
    {
        lv_obj_add_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN);
        lv_keyboard_set_textarea(s_wifi_keyboard, NULL);
    }
    if (s_overview_timer != NULL)
    {
        settings_overview_refresh(NULL);
        lv_timer_resume(s_overview_timer);
    }
}

static void settings_monitor_measurement(lv_obj_t *label, const char *value)
{
    const size_t digits = strspn(value, "-0123456789");
    if (digits > 0U && value[digits] != '\0')
    {
        char formatted[48];
        std::snprintf(formatted, sizeof(formatted), "%.*s %s",
                      static_cast<int>(digits), value, value + digits);
        lv_label_set_text(label, formatted);
    }
    else
        lv_label_set_text(label, value);
}

static void settings_monitor_refresh(void)
{
    char values[12][40];
    for (auto &value : values)
        std::snprintf(value, sizeof(value), "--");
    char power_text[512]{};
    const bool available = settings_control_read_power(power_text, sizeof(power_text)) == ESP_OK;
    if (available)
    {
        char *save = NULL;
        char *line = strtok_r(power_text, "\n", &save);
        while (line != NULL)
        {
            char *separator = strchr(line, '\t');
            if (separator != NULL)
            {
                *separator = '\0';
                for (size_t i = 0; i < 12U; ++i)
                    if (strcmp(line, kPowerFields[i]) == 0)
                        std::snprintf(values[i], sizeof(values[i]), "%s", separator + 1);
            }
            line = strtok_r(NULL, "\n", &save);
        }
    }
    const bool battery_present = strcmp(values[6], "YES") == 0;
    const bool battery_absent = strcmp(values[6], "NO") == 0;
    const bool usb = strcmp(values[5], "YES") == 0;
    const bool battery_source = strcmp(values[5], "NO") == 0 && battery_present;
    const bool charging = battery_present && strcmp(values[7], "CHARGING") == 0;
    const bool discharging = battery_present && strcmp(values[7], "DISCHARGING") == 0;
    const bool fault = strcmp(values[11], "ACTIVE") == 0;
    const bool thermal = strcmp(values[9], "YES") == 0;
    const bool limited = strcmp(values[10], "YES") == 0;
    unsigned percent = 0;
    const bool valid_percent = battery_present && std::sscanf(values[0], "%u%%", &percent) == 1 && percent <= 100U;
    const uint32_t accent = fault || (valid_percent && percent <= 15U) ? CYBER_MAGENTA :
                            thermal || limited ? CYBER_YELLOW : CYBER_YELLOW_GREEN;
    lv_arc_set_value(s_monitor_gauge, valid_percent ? static_cast<int>(percent) : 0);
    lv_obj_set_style_arc_color(s_monitor_gauge, lv_color_hex(accent), LV_PART_INDICATOR);
    if (valid_percent)
        lv_label_set_text_fmt(s_monitor_percent, "%u%%", percent);
    else
        lv_label_set_text(s_monitor_percent, "--%");
    lv_obj_set_style_text_color(s_monitor_percent, lv_color_hex(accent), 0);
    const char *state = !available ? "UNAVAILABLE" : battery_absent ? "NO BATTERY" :
                        !battery_present ? "UNKNOWN" : charging ? "CHARGING" :
                        discharging ? "DISCHARGING" : strcmp(values[8], "COMPLETE") == 0 ? "FULL" :
                        strcmp(values[7], "STANDBY") == 0 ? "STANDBY" : "UNKNOWN";
    lv_label_set_text(s_monitor_state, fault ? "POWER FAULT" : thermal ? "THERMAL LIMIT" :
                      limited ? "INPUT LIMITED" : state);
    lv_obj_set_style_text_color(s_monitor_state, lv_color_hex(!available || fault ? CYBER_MAGENTA :
                                thermal || limited ? CYBER_YELLOW : CYBER_TEXT), 0);
    if (fault || thermal || limited)
        lv_label_set_text_fmt(s_monitor_stage, "%s / %s", state, values[8]);
    else
        lv_label_set_text(s_monitor_stage, !available ? "WAITING FOR POWER DATA" :
            battery_absent ? "BATTERY NOT DETECTED" : discharging ? "BATTERY SUPPLY" :
            strcmp(state, "FULL") == 0 ? "USB SUPPLY / CHARGE COMPLETE" : values[8]);
    lv_label_set_text(s_monitor_source, usb ? "USB INPUT" : battery_source ? "BATTERY" : "SOURCE UNKNOWN");
    settings_monitor_measurement(s_monitor_source_voltage, usb ? values[4] : battery_source ? values[1] : "--");
    lv_label_set_text(s_monitor_flow, usb || battery_source ? LV_SYMBOL_RIGHT "  " LV_SYMBOL_RIGHT : "--");
    lv_obj_set_style_text_color(s_monitor_flow, lv_color_hex(usb ? CYBER_CYAN : CYBER_YELLOW_GREEN), 0);
    for (size_t i = 0; i < 3U; ++i)
        settings_monitor_measurement(s_monitor_metrics[i], battery_present ? values[i + 1] : "--");
    const bool healthy = strcmp(values[11], "NONE") == 0 && strcmp(values[9], "NO") == 0 &&
                         strcmp(values[10], "NO") == 0;
    lv_label_set_text(s_monitor_health, fault ? "FAULT ACTIVE / CHECK POWER" :
                      thermal && limited ? "THERMAL + INPUT LIMIT" : thermal ? "THERMAL REGULATION" :
                      limited ? "INPUT CURRENT / VOLTAGE LIMIT" : healthy || !available ? "" : "DIAGNOSTICS INCOMPLETE");
    lv_obj_set_style_text_color(s_monitor_health,
        lv_color_hex(fault ? CYBER_MAGENTA : thermal || limited ? CYBER_YELLOW : healthy ? kSettingsMuted : CYBER_MAGENTA), 0);
    for (size_t i = 0; i < 12U; ++i)
    {
        lv_label_set_text(s_monitor_values[i], values[i]);
        const bool warning = (i == 11U && fault) || (i == 9U && thermal) || (i == 10U && limited);
        lv_obj_set_style_text_color(s_monitor_values[i], lv_color_hex(warning ? CYBER_MAGENTA : CYBER_TEXT), 0);
    }
}

static void settings_monitor_details_cb(lv_event_t *)
{
    const bool expand = lv_obj_has_flag(s_monitor_details, LV_OBJ_FLAG_HIDDEN);
    if (expand)
    {
        lv_obj_clear_flag(s_monitor_details, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_monitor_dashboard, LV_OBJ_FLAG_HIDDEN);
    }
    else
    {
        lv_obj_add_flag(s_monitor_details, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_monitor_dashboard, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_scroll_to_y(s_monitor_scroll, 0, LV_ANIM_OFF);
    lv_label_set_text(lv_obj_get_child(s_monitor_details_button, 0), expand ? "BACK TO OVERVIEW" : "DETAILS  +");
}

static void settings_charger_toggle_refresh(void)
{
    if (s_charger_toggle == NULL)
        return;

    bool enabled = false;
    const esp_err_t result = settings_control_get_charger_enabled(&enabled);
    lv_obj_t *label = lv_obj_get_child(s_charger_toggle, 0);
    if (label == NULL)
        return;

    if (result == ESP_OK)
    {
        lv_label_set_text(label, enabled ? "CHARGER ON / DISABLE" : "CHARGER OFF / ENABLE");
        lv_obj_set_style_text_color(label, lv_color_hex(CYBER_YELLOW_GREEN), 0);
        lv_obj_clear_state(s_charger_toggle, LV_STATE_DISABLED);
    }
    else
    {
        lv_label_set_text(label, "CHARGER STATE UNKNOWN");
        lv_obj_set_style_text_color(label, lv_color_hex(CYBER_MAGENTA), 0);
        lv_obj_add_state(s_charger_toggle, LV_STATE_DISABLED);
    }
}

static void settings_charger_toggle_cb(lv_event_t *event)
{
    (void)event;
    bool enabled = false;
    if (settings_control_get_charger_enabled(&enabled) != ESP_OK)
    {
        settings_charger_toggle_refresh();
        return;
    }

    const esp_err_t result = settings_control_set_charger_enabled(!enabled);
    if (result != ESP_OK)
    {
        lv_obj_t *label = lv_obj_get_child(s_charger_toggle, 0);
        if (label != NULL)
        {
            lv_label_set_text_fmt(label, "CHARGER FAILED: %s", esp_err_to_name(result));
            lv_obj_set_style_text_color(label, lv_color_hex(CYBER_MAGENTA), 0);
        }
        return;
    }
    settings_charger_toggle_refresh();
    settings_monitor_refresh();
}

static void settings_monitor_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (s_settings_popup == NULL || lv_obj_has_flag(s_settings_popup, LV_OBJ_FLAG_HIDDEN))
        return;
    settings_monitor_refresh();
    settings_charger_toggle_refresh();
}

static void settings_sd_info_refresh(void)
{
    char info_text[384]{};
    char values[7][64];
    for (auto &value : values)
        std::snprintf(value, sizeof(value), "--");
    const bool available = settings_control_read_sd_info(info_text, sizeof(info_text)) == ESP_OK;
    if (available)
    {
        char *save = NULL;
        for (char *line = strtok_r(info_text, "\n", &save); line != NULL; line = strtok_r(NULL, "\n", &save))
        {
            char *separator = strchr(line, '\t');
            if (separator == NULL)
                continue;
            *separator = '\0';
            for (size_t i = 0; i < 7U; ++i)
                if (strcmp(line, kSdFields[i]) == 0)
                    std::snprintf(values[i], sizeof(values[i]), "%s", separator + 1);
        }
    }
    unsigned long long capacity_mb = 0;
    int capacity_end = 0;
    if (available && values[2][0] != '-' &&
        std::sscanf(values[2], "%llu MB%n", &capacity_mb, &capacity_end) == 1 &&
        capacity_end > 0 && values[2][capacity_end] == '\0' && capacity_mb > 0ULL)
    {
        char capacity[48];
        if (capacity_mb >= 1024ULL)
            std::snprintf(capacity, sizeof(capacity), "%llu.%llu GiB", capacity_mb / 1024ULL,
                          (capacity_mb % 1024ULL) * 10ULL / 1024ULL);
        else
            std::snprintf(capacity, sizeof(capacity), "%llu MiB", capacity_mb);
        lv_label_set_text(s_sd_capacity, capacity);
        // The service reports binary megabytes; label the diagnostic value accordingly.
        std::snprintf(values[2], sizeof(values[2]), "%llu MiB", capacity_mb);
    }
    else
        lv_label_set_text(s_sd_capacity, "--");
    lv_obj_set_style_text_color(s_sd_capacity, lv_color_hex(available ? CYBER_YELLOW_GREEN : CYBER_MAGENTA), 0);
    lv_obj_set_style_line_color(s_sd_card_outline, lv_color_hex(available ? CYBER_YELLOW_GREEN : kSettingsMuted), 0);
    lv_label_set_text(s_sd_name, !available ? "CARD NOT READY" :
                      strcmp(values[1], "--") == 0 ? "UNIDENTIFIED CARD" : values[1]);
    lv_label_set_text(s_sd_type, !available ? "INSERT / CHECK SD CARD" :
                      strcmp(values[0], "--") == 0 ? "" : values[0]);
    const bool msc = settings_control_is_sd_msc_enabled();
    const bool local = available && strcmp(values[6], "FAT MOUNT") == 0 && !msc;
    const bool raw = available && strcmp(values[6], "RAW") == 0 && !msc;
    lv_label_set_text(s_sd_target, !available ? "UNAVAILABLE" : msc ? "USB EXPORT" : local || raw ? "DEVICE" : "UNKNOWN");
    lv_label_set_text(s_sd_flow, available && (msc || local || raw) ? LV_SYMBOL_RIGHT "  " LV_SYMBOL_RIGHT : "--");
    lv_obj_set_style_text_color(s_sd_flow, lv_color_hex(msc ? CYBER_CYAN : CYBER_YELLOW_GREEN), 0);
    lv_label_set_text(s_sd_access, !available ? "CARD UNAVAILABLE" : msc ? "USB MSC ENABLED" :
                      local ? "LOCAL FILE ACCESS" : raw ? "RAW CARD ACCESS" : "ACCESS UNKNOWN");
    lv_obj_set_style_text_color(s_sd_access, lv_color_hex(!available ? CYBER_MAGENTA : msc ? CYBER_CYAN : CYBER_TEXT), 0);
    lv_label_set_text(s_sd_note, !available ? "CARD MISSING OR INITIALIZATION FAILED" :
                      msc ? "EJECT ON HOST BEFORE DISABLING" : local ? "FILES AVAILABLE ON DEVICE" :
                      raw ? "FILESYSTEM NOT MOUNTED" : "CHECK CARD ACCESS MODE");
    for (size_t i = 0; i < 7U; ++i)
        lv_label_set_text(s_sd_info_values[i], values[i]);
    lv_label_set_text(lv_obj_get_child(s_sd_msc_toggle, 0), msc ? "USB MSC ON / DISABLE" : "USB MSC OFF / ENABLE");
    // The service can initialize a newly inserted card when enabling MSC.
    // Keep retry and stop available even when the last metadata read failed.
    lv_obj_clear_state(s_sd_msc_toggle, LV_STATE_DISABLED);
}

static void settings_sd_details_cb(lv_event_t *)
{
    const bool details = lv_obj_has_flag(s_sd_details, LV_OBJ_FLAG_HIDDEN);
    if (details)
    {
        lv_obj_add_flag(s_sd_dashboard, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_sd_details, LV_OBJ_FLAG_HIDDEN);
    }
    else
    {
        lv_obj_add_flag(s_sd_details, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(s_sd_dashboard, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_scroll_to_y(s_sd_content, 0, LV_ANIM_OFF);
    lv_label_set_text(lv_obj_get_child(s_sd_details_button, 0), details ? "BACK TO OVERVIEW" : "DETAILS  +");
}

static void settings_sd_msc_toggle_cb(lv_event_t *event)
{
    (void)event;
    const bool enabled = !settings_control_is_sd_msc_enabled();
    const esp_err_t result = settings_control_set_sd_msc_enabled(enabled);
    settings_sd_info_refresh();
    if (result != ESP_OK)
        lv_label_set_text_fmt(s_sd_error, "MSC %s FAILED\n%s", enabled ? "ENABLE" : "DISABLE", esp_err_to_name(result));
    else
        lv_label_set_text(s_sd_error, "");
}

static void settings_popup_x_cb(lv_event_t *event)
{
    settings_popup_close_cb(event);
}

static void settings_wifi_input_cb(lv_event_t *event)
{
    if (s_wifi_keyboard == NULL || s_settings_popup == NULL)
        return;
    lv_obj_t *textarea = static_cast<lv_obj_t *>(lv_event_get_target(event));
    if (textarea == NULL)
        return;
    lv_obj_clear_flag(s_settings_popup, LV_OBJ_FLAG_HIDDEN);
    settings_wifi_keyboard_show(textarea);
}

static void settings_wifi_toggle_cb(lv_event_t *event)
{
    (void)event;
    const esp_err_t result = wifi_control_set_enabled(!wifi_control_is_enabled());
    if (result == ESP_OK)
    {
        lv_label_set_text(s_wifi_note,
                          wifi_control_is_enabled() ? "WIFI: ENABLED" : "WIFI: DISABLED");
        if (!wifi_control_is_enabled())
            lv_obj_add_flag(s_wifi_results, LV_OBJ_FLAG_HIDDEN);
        settings_wifi_status_refresh(NULL);
    }
    else
        lv_label_set_text_fmt(s_wifi_note, "TOGGLE FAILED: %s",
                              esp_err_to_name(result));
}

static void settings_bluetooth_toggle_cb(lv_event_t *event)
{
    (void)event;
    lv_obj_clear_flag(s_settings_popup_message, LV_OBJ_FLAG_HIDDEN);
    const esp_err_t result = bluetooth_control_set_enabled(!bluetooth_control_is_enabled());
    if (result == ESP_OK)
    {
        lv_label_set_text(s_settings_popup_message,
                          bluetooth_control_is_enabled() ? "BLE: ENABLED" : "BLE: DISABLED");
        lv_label_set_text(lv_obj_get_child(s_bluetooth_toggle, 0),
                          bluetooth_control_is_enabled() ? "BLE ON / DISABLE" : "BLE OFF / ENABLE");
        char status_text[32];
        if (bluetooth_control_get_status(status_text, sizeof(status_text)) == ESP_OK)
            lv_label_set_text(s_bluetooth_status, status_text);
        settings_bluetooth_info_refresh();
    }
    else
        lv_label_set_text_fmt(s_settings_popup_message, "BLE TOGGLE FAILED\n%s",
                              esp_err_to_name(result));
}

static void settings_bluetooth_info_refresh(void)
{
    bluetooth_control_info_t info{};
    const bool available = bluetooth_control_get_info(&info) == ESP_OK;
    const bool enabled = bluetooth_control_is_enabled();
    lv_obj_set_style_text_opa(s_radio_icon[1], enabled ? LV_OPA_COVER : 21, 0);
    lv_label_set_text(s_bluetooth_status, !available ? "UNAVAILABLE" : !enabled ? "RADIO OFF" :
                      info.connected ? "CONNECTED" : bluetooth_control_scan_is_active() ? "SCANNING" : "ADVERTISING");

    char rssi_text[24];
    if (available && enabled && info.connected && info.rssi_valid)
        std::snprintf(rssi_text, sizeof(rssi_text), "%d dBm", info.rssi_dbm);
    else
        std::snprintf(rssi_text, sizeof(rssi_text), "--");

    const char *values[] = {
        available && info.advertised_name[0] ? info.advertised_name : "--",
        available && info.local_address[0] ? info.local_address : "--",
        !available ? "UNKNOWN" : info.connected ? "CONNECTED" : "NO CENTRAL",
        available && info.connected && info.host_identifier[0] ? info.host_identifier : "--",
        rssi_text,
    };
    for (size_t index = 0; index < 5U; ++index)
        lv_label_set_text(s_bluetooth_info_values[index], values[index]);
}

static void settings_bluetooth_status_refresh(lv_timer_t *timer)
{
    (void)timer;
    if (s_settings_popup == NULL ||
        lv_obj_has_flag(s_settings_popup, LV_OBJ_FLAG_HIDDEN) ||
        lv_obj_has_flag(s_bluetooth_status, LV_OBJ_FLAG_HIDDEN))
        return;

    char status_text[32];
    if (bluetooth_control_get_status(status_text, sizeof(status_text)) == ESP_OK)
        lv_label_set_text(s_bluetooth_status, status_text);
    lv_label_set_text(lv_obj_get_child(s_bluetooth_toggle, 0),
                      bluetooth_control_is_enabled() ? "BLE ON / DISABLE" : "BLE OFF / ENABLE");
    settings_bluetooth_info_refresh();
}

static void settings_wifi_status_refresh(lv_timer_t *timer)
{
    (void)timer;
    if (s_settings_popup == NULL ||
        lv_obj_has_flag(s_settings_popup, LV_OBJ_FLAG_HIDDEN) ||
        lv_obj_has_flag(s_wifi_status, LV_OBJ_FLAG_HIDDEN))
        return;
    char status[96]{};
    const bool enabled = wifi_control_is_enabled();
    const bool available = wifi_control_get_status(status, sizeof(status)) == ESP_OK;
    const bool connected = available && strstr(status, "CONNECTED") && !strstr(status, "DISCONNECTED");
    const char *network = strstr(status, "CONNECTED // ");
    lv_label_set_text(s_wifi_status, s_wifi_scan_running.load() ? "SCANNING" : !available ? "UNAVAILABLE" :
                      !enabled ? "RADIO OFF" : connected ? "CONNECTED" : "NOT CONNECTED");
    lv_label_set_text(s_wifi_network, connected ? (network ? network + 13 : "NETWORK CONNECTED") :
                      enabled ? "SELECT OR ENTER A NETWORK" : "ENABLE WI-FI TO CONNECT");
    lv_obj_set_style_text_opa(s_radio_icon[0], enabled ? LV_OPA_COVER : 21, 0);
    lv_label_set_text(lv_obj_get_child(s_wifi_toggle, 0), enabled ? "WIFI ON / DISABLE" : "WIFI OFF / ENABLE");
    for (auto *button : {s_wifi_scan, s_wifi_connect})
    {
        if (!enabled || s_wifi_scan_running.load()) lv_obj_add_state(button, LV_STATE_DISABLED);
        else lv_obj_clear_state(button, LV_STATE_DISABLED);
    }
}

static void settings_wifi_result_cb(lv_event_t *event);

static lv_obj_t *settings_wifi_result_button(const char *ssid, const char *signal, lv_coord_t y)
{
    lv_obj_t *row = page_ui_button(s_wifi_results, NULL, ssid, 512, 46,
                                   settings_wifi_result_cb,
                                   s_wifi_ssids[s_wifi_ssid_count]);
    lv_obj_set_pos(row, 0, y);
    lv_obj_set_style_bg_color(row, lv_color_hex(CYBER_BG), 0);
    lv_obj_set_style_bg_color(row, lv_color_hex(CYBER_PANEL), LV_STATE_PRESSED);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_radius(row, 0, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(row, 0),
                                lv_color_hex(CYBER_YELLOW_GREEN), 0);
    lv_obj_set_style_text_font(lv_obj_get_child(row, 0),
                               &lv_font_ShareTechMono1_16, 0);
    lv_obj_t *name = lv_obj_get_child(row, 0);
    lv_obj_set_size(name, 316, LV_SIZE_CONTENT);
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(name, LV_ALIGN_LEFT_MID, 12, 0);
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_t *rssi = page_ui_label(row, signal, &lv_font_ShareTechMono1_16, CYBER_CYAN);
    lv_obj_align(rssi, LV_ALIGN_RIGHT_MID, -12, 0);
    lv_obj_remove_flag(rssi, LV_OBJ_FLAG_CLICKABLE);
    return row;
}

static void settings_wifi_scan_cb(lv_event_t *event)
{
    (void)event;
    if (s_wifi_scan_running.exchange(true))
        return;
    lv_label_set_text(s_wifi_note, "SCANNING NEARBY NETWORKS...");
    settings_wifi_status_refresh(NULL);
    lv_obj_add_flag(s_wifi_results, LV_OBJ_FLAG_HIDDEN);
    s_wifi_scan_done.store(false);
    s_wifi_scan_result.store(ESP_ERR_NOT_FINISHED);
    if (xTaskCreate(settings_wifi_scan_worker, "wifi_scan", 4096, NULL, 5, NULL) != pdPASS)
    {
        s_wifi_scan_running.store(false);
        lv_label_set_text(s_wifi_note, "SCAN FAILED: NO TASK MEMORY");
        settings_wifi_status_refresh(NULL);
    }
    else if (s_wifi_scan_timer != NULL)
    {
        lv_obj_add_state(s_wifi_toggle, LV_STATE_DISABLED);
        lv_obj_add_state(s_wifi_scan, LV_STATE_DISABLED);
        lv_obj_add_state(s_wifi_connect, LV_STATE_DISABLED);
        lv_timer_resume(s_wifi_scan_timer);
    }
}

static void settings_wifi_result_cb(lv_event_t *event)
{
    const char *ssid = static_cast<const char *>(lv_event_get_user_data(event));
    if (ssid == NULL)
        return;
    lv_textarea_set_text(s_wifi_ssid, ssid);
    lv_textarea_set_text(s_wifi_password, "");
    settings_wifi_keyboard_show(s_wifi_password);
    lv_label_set_text(s_wifi_note, "ENTER PASSWORD TO CONNECT");
}

static void settings_wifi_connect_cb(lv_event_t *event)
{
    (void)event;
    const esp_err_t result = wifi_control_connect(
        lv_textarea_get_text(s_wifi_ssid), lv_textarea_get_text(s_wifi_password));
    if (result == ESP_OK)
    {
        lv_label_set_text(s_wifi_note, "CONNECTION REQUESTED");
        settings_wifi_status_refresh(NULL);
    }
    else
        lv_label_set_text_fmt(s_wifi_note, "CONNECT FAILED: %s",
                              esp_err_to_name(result));
}

static void settings_sleep_confirm(settings_action_t action);

static void settings_popup_no_cb(lv_event_t *event)
{
    if (s_settings_action == SETTINGS_ACTION_SLEEP_MODE)
        settings_sleep_confirm(SETTINGS_ACTION_DEEP_SLEEP);
    else
        settings_popup_close_cb(event);
}

static void settings_popup_yes_cb(lv_event_t *event)
{
    (void)event;
    switch (s_settings_action)
    {
    case SETTINGS_ACTION_SLEEP_MODE:
        settings_sleep_confirm(SETTINGS_ACTION_LIGHT_SLEEP);
        return;
    case SETTINGS_ACTION_SD_MSC:
    {
        const bool enabled = !settings_control_is_sd_msc_enabled();
        const esp_err_t result = settings_control_set_sd_msc_enabled(enabled);
        if (result != ESP_OK)
        {
            lv_label_set_text_fmt(s_settings_popup_message, "SD-MSC FAILED\n%s",
                                  esp_err_to_name(result));
            return;
        }
        break;
    }
    case SETTINGS_ACTION_DEEP_SLEEP:
        lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(s_settings_popup_alt, 24, 490);
        lv_obj_set_size(s_settings_popup_alt, 512, 48);
        lv_label_set_text(lv_obj_get_child(s_settings_popup_alt, 0), "CLOSE");
        lv_obj_clear_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_settings_popup_message, "DEEP SLEEP IN PROGRESS");
        settings_sleep_start(SETTINGS_ACTION_DEEP_SLEEP);
        return;
    case SETTINGS_ACTION_LIGHT_SLEEP:
        lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(s_settings_popup_alt, 24, 490);
        lv_obj_set_size(s_settings_popup_alt, 512, 48);
        lv_label_set_text(lv_obj_get_child(s_settings_popup_alt, 0), "CLOSE");
        lv_obj_clear_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_settings_popup_message, "LIGHT SLEEP IN PROGRESS");
        settings_sleep_start(SETTINGS_ACTION_LIGHT_SLEEP);
        return;
    case SETTINGS_ACTION_SHIP:
    {
        lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(s_settings_popup_alt, 24, 490);
        lv_obj_set_size(s_settings_popup_alt, 512, 48);
        lv_label_set_text(lv_obj_get_child(s_settings_popup_alt, 0), "CLOSE");
        lv_obj_clear_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_settings_popup_message, "SHUTDOWN IN PROGRESS");
        settings_ship_start();
        return;
    }
    case SETTINGS_ACTION_CHECK:
        // CHECK is handled directly by settings_system_cb.
        break;
    case SETTINGS_ACTION_NONE:
        break;
    }
    settings_popup_close_cb(NULL);
}

static void settings_popup_show(const char *title, const char *body,
                                settings_action_t action, bool confirm)
{
    if (s_settings_popup == NULL)
        return;
    s_settings_action = action;
    if (s_overview_timer != NULL)
        lv_timer_pause(s_overview_timer);
    lv_obj_clear_flag(s_settings_popup, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_settings_popup);
    lv_label_set_text(s_settings_popup_title, title);
    if (s_wifi_status != NULL)
        lv_obj_add_flag(s_wifi_status, LV_OBJ_FLAG_HIDDEN);
    if (s_bluetooth_status != NULL)
        lv_obj_add_flag(s_bluetooth_status, LV_OBJ_FLAG_HIDDEN);
    if (s_wifi_status_timer != NULL)
        lv_timer_pause(s_wifi_status_timer);
    if (s_bluetooth_status_timer != NULL)
        lv_timer_pause(s_bluetooth_status_timer);
    settings_check_rows_hide();
    lv_label_set_text(s_settings_popup_message, body);
    lv_obj_clear_flag(s_settings_popup_message, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_pos(s_settings_popup_message, 24, 72);
    lv_obj_set_height(s_settings_popup_message, 250);
    lv_obj_set_style_text_font(s_settings_popup_message, &lv_font_ShareTechMono1_16, 0);
    lv_obj_set_style_text_color(s_settings_popup_message, lv_color_hex(CYBER_TEXT), 0);
    lv_obj_add_flag(s_wifi_toggle, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_bluetooth_toggle, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_wifi_scan, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_wifi_connect, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_wifi_ssid, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_wifi_password, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_wifi_results, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_wifi_close, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_monitor_scroll, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_monitor_details_button, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_charger_toggle, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_settings_popup_x, LV_OBJ_FLAG_HIDDEN);
    for (auto *visual : s_radio_visual)
        lv_obj_add_flag(visual, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_wifi_note, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_wifi_network, LV_OBJ_FLAG_HIDDEN);
    for (size_t index = 0; index < 5U; ++index)
    {
        lv_obj_add_flag(s_bluetooth_info_names[index], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_bluetooth_info_values[index], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_flag(s_sd_msc_toggle, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_sd_content, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_sd_details_button, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_sd_error, LV_OBJ_FLAG_HIDDEN);
    for (size_t index = 0; index < kFlowUiCapacity; ++index)
    {
        lv_obj_add_flag(s_ship_names[index], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ship_steps[index], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ship_lines[index], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_t *yes = s_settings_popup_yes;
    lv_obj_t *no = s_settings_popup_no;
    const bool single_confirm = confirm &&
        (action == SETTINGS_ACTION_SHIP || action == SETTINGS_ACTION_DEEP_SLEEP ||
         action == SETTINGS_ACTION_LIGHT_SLEEP);
    lv_obj_set_pos(yes, 24, 490);
    lv_obj_set_size(yes, single_confirm ? 512 : 204, 48);
    lv_obj_set_pos(no, 272, 490);
    lv_obj_set_size(no, 204, 48);
    lv_obj_set_size(s_settings_popup_alt, 204, 48);
    if (confirm)
    {
        lv_label_set_text(lv_obj_get_child(yes, 0), "YES");
        lv_label_set_text(lv_obj_get_child(no, 0), "NO");
        lv_obj_set_pos(yes, 24, 490);
        lv_obj_set_size(yes, single_confirm ? 512 : 204, 48);
        lv_obj_set_pos(no, 272, 490);
        lv_obj_set_size(no, 204, 48);
        lv_obj_clear_flag(yes, LV_OBJ_FLAG_HIDDEN);
        if (single_confirm)
            lv_obj_add_flag(no, LV_OBJ_FLAG_HIDDEN);
        else
            lv_obj_clear_flag(no, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
    }
    else
    {
        lv_obj_clear_flag(yes, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(no, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(lv_obj_get_child(yes, 0), "OK");
        lv_label_set_text(lv_obj_get_child(no, 0), "CLOSE");
    }
}

static void settings_sleep_confirm(settings_action_t action)
{
    const bool deep = action == SETTINGS_ACTION_DEEP_SLEEP;
    settings_popup_show(deep ? "DEEP SLEEP" : "LIGHT SLEEP",
                        deep ? "ENTER DEEP SLEEP NOW?\nRESET REQUIRED TO WAKE."
                             : "ENTER LIGHT SLEEP NOW?",
                        action, true);
}

static void settings_connection_cb(lv_event_t *event)
{
    const char *kind = static_cast<const char *>(lv_event_get_user_data(event));
    const bool wifi = kind != NULL && kind[0] == 'W';
    settings_popup_show(wifi ? "WI-FI" : "BLUETOOTH", "", SETTINGS_ACTION_NONE, false);
    lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_settings_popup_message, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_radio_visual[wifi ? 0 : 1], LV_OBJ_FLAG_HIDDEN);
    if (!wifi)
    {
        lv_obj_clear_flag(s_bluetooth_status, LV_OBJ_FLAG_HIDDEN);
        for (size_t index = 0; index < 5U; ++index)
        {
            lv_obj_clear_flag(s_bluetooth_info_names[index], LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_bluetooth_info_values[index], LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_clear_flag(s_bluetooth_toggle, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(s_settings_popup_message, 24, 438);
        lv_obj_set_height(s_settings_popup_message, 42);
        settings_bluetooth_status_refresh(NULL);
        lv_timer_resume(s_bluetooth_status_timer);
        return;
    }
    for (auto *object : {s_wifi_status, s_wifi_network, s_wifi_note, s_wifi_toggle,
                         s_wifi_scan, s_wifi_connect, s_wifi_ssid, s_wifi_password})
        lv_obj_clear_flag(object, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_wifi_note, "SCAN OR ENTER AN SSID");
    lv_obj_set_pos(s_wifi_ssid, 24, 192);
    lv_obj_set_pos(s_wifi_password, 24, 244);
    lv_obj_set_size(s_wifi_ssid, 512, 44);
    lv_obj_set_size(s_wifi_password, 512, 44);
    lv_obj_set_pos(s_wifi_results, 24, 326);
    lv_obj_set_size(s_wifi_results, 512, 96);
    lv_obj_set_pos(s_wifi_scan, 24, 434);
    lv_obj_set_size(s_wifi_scan, 244, 44);
    lv_obj_set_pos(s_wifi_connect, 292, 434);
    lv_obj_set_size(s_wifi_connect, 244, 44);
    // A scan may finish while the popup is closed or after this page is recreated.
    for (auto *button : {s_wifi_toggle, s_wifi_scan, s_wifi_connect})
    {
        if (s_wifi_scan_running.load()) lv_obj_add_state(button, LV_STATE_DISABLED);
        else lv_obj_clear_state(button, LV_STATE_DISABLED);
    }
    if (s_wifi_scan_running.load()) lv_timer_resume(s_wifi_scan_timer);
    settings_wifi_status_refresh(NULL);
    lv_timer_resume(s_wifi_status_timer);
}

static void settings_monitor_cb(lv_event_t *event)
{
    (void)event;
    settings_popup_show("POWER MONITOR", "", SETTINGS_ACTION_NONE, false);
    lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_settings_popup_message, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_monitor_scroll, LV_OBJ_FLAG_HIDDEN);
    lv_obj_scroll_to_y(s_monitor_scroll, 0, LV_ANIM_OFF);
    lv_obj_add_flag(s_monitor_details, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_monitor_dashboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_monitor_details_button, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(lv_obj_get_child(s_monitor_details_button, 0), "DETAILS  +");
    lv_obj_clear_flag(s_charger_toggle, LV_OBJ_FLAG_HIDDEN);
    settings_monitor_refresh();
    settings_charger_toggle_refresh();
    if (s_monitor_timer != NULL)
        lv_timer_del(s_monitor_timer);
    s_monitor_timer = lv_timer_create(settings_monitor_timer_cb, 1000, NULL);
}

static void settings_sd_msc_cb(lv_event_t *event)
{
    (void)event;
    settings_popup_show("SD CARD / MSC", "", SETTINGS_ACTION_NONE, false);
    lv_obj_add_flag(s_settings_popup_message, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_sd_content, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_sd_dashboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_sd_details, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_sd_details_button, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(lv_obj_get_child(s_sd_details_button, 0), "DETAILS  +");
    lv_obj_scroll_to_y(s_sd_content, 0, LV_ANIM_OFF);
    lv_obj_clear_flag(s_sd_error, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_sd_error, "");
    lv_obj_clear_flag(s_sd_msc_toggle, LV_OBJ_FLAG_HIDDEN);
    settings_sd_info_refresh();
}

static void settings_brightness_changed_cb(lv_event_t *event)
{
    lv_obj_t *slider = static_cast<lv_obj_t *>(lv_event_get_target(event));
    if (slider == NULL)
        return;

    const auto percent = static_cast<std::uint8_t>(lv_slider_get_value(slider));
    const esp_err_t result = settings_control_set_backlight_brightness(percent);
    if (result == ESP_OK)
    {
        lv_label_set_text_fmt(s_brightness_value, "%u%%", static_cast<unsigned>(percent));
        lv_obj_set_style_text_color(s_brightness_value,
                                    lv_color_hex(CYBER_YELLOW_GREEN), 0);
        return;
    }

    std::uint8_t current{};
    if (settings_control_get_backlight_brightness(&current) == ESP_OK)
    {
        lv_slider_set_value(slider, current, LV_ANIM_OFF);
        lv_label_set_text_fmt(s_brightness_value, "%u%%", static_cast<unsigned>(current));
    }
    else
        lv_label_set_text(s_brightness_value, "ERROR");
    lv_obj_set_style_text_color(s_brightness_value, lv_color_hex(CYBER_MAGENTA), 0);
}

static void settings_brightness_refresh(void)
{
    std::uint8_t percent{};
    const esp_err_t result = settings_control_get_backlight_brightness(&percent);
    if (result == ESP_OK)
    {
        lv_slider_set_value(s_brightness_slider, percent, LV_ANIM_OFF);
        lv_label_set_text_fmt(s_brightness_value, "%u%%", static_cast<unsigned>(percent));
        lv_obj_clear_state(s_brightness_slider, LV_STATE_DISABLED);
        lv_obj_set_style_text_color(s_brightness_value,
                                    lv_color_hex(CYBER_YELLOW_GREEN), 0);
    }
    else
    {
        lv_label_set_text(s_brightness_value, "N/A");
        lv_obj_add_state(s_brightness_slider, LV_STATE_DISABLED);
        lv_obj_set_style_text_color(s_brightness_value, lv_color_hex(CYBER_MAGENTA), 0);
    }
}

static void settings_system_cb(lv_event_t *event)
{
    const settings_action_t action = (settings_action_t)(uintptr_t)lv_event_get_user_data(event);
    if (action == SETTINGS_ACTION_CHECK)
    {
        char check_text[768];
        const esp_err_t result = settings_control_run_check(check_text, sizeof(check_text));
        if (result != ESP_OK)
        {
            std::snprintf(check_text, sizeof(check_text),
                          "CHECK FAILED\n%s", esp_err_to_name(result));
        }
        settings_popup_show("HARDWARE CHECK", check_text, SETTINGS_ACTION_NONE, false);
        if (result == ESP_OK && settings_check_rows_show(check_text))
        {
            lv_obj_add_flag(s_settings_popup_message, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
        }
        else if (result != ESP_OK)
        {
            lv_obj_set_style_text_color(s_settings_popup_message,
                                        lv_color_hex(CYBER_MAGENTA), 0);
        }
        return;
    }
    const char *title = "SYSTEM ACTION";
    const char *body = "CONFIRM OPERATION";
    switch (action)
    {
    case SETTINGS_ACTION_SD_MSC:
        title = "SD-MSC";
        body = settings_control_is_sd_msc_enabled() ? "DISABLE SD-MSC MODE?" : "ENABLE SD-MSC MODE?";
        break;
    case SETTINGS_ACTION_SHIP:
        title = "SHUTDOWN";
        body = "SHUT DOWN NOW?";
        break;
    case SETTINGS_ACTION_SLEEP_MODE:
        settings_popup_show("SLEEP MODE", "SELECT SLEEP MODE", action, true);
        // Split the 512 px content width evenly with a 24 px middle gap.
        lv_obj_set_size(s_settings_popup_yes, 244, 48);
        lv_obj_set_pos(s_settings_popup_no, 292, 490);
        lv_obj_set_size(s_settings_popup_no, 244, 48);
        lv_label_set_text(lv_obj_get_child(s_settings_popup_yes, 0), "LIGHT SLEEP");
        lv_label_set_text(lv_obj_get_child(s_settings_popup_no, 0), "DEEP SLEEP");
        return;
    case SETTINGS_ACTION_DEEP_SLEEP:
    case SETTINGS_ACTION_LIGHT_SLEEP:
        settings_sleep_confirm(action);
        return;
    case SETTINGS_ACTION_CHECK:
        title = "HARDWARE CHECK";
        body = "RUN HARDWARE CHECK?";
        break;
    case SETTINGS_ACTION_NONE:
        break;
    }
    settings_popup_show(title, body, action, true);
}

static lv_obj_t *settings_card(lv_obj_t *root, lv_coord_t x, lv_coord_t y,
                               lv_coord_t width, lv_coord_t height,
                               lv_event_cb_t callback, void *user_data,
                               uint32_t accent = 0U)
{
    lv_obj_t *card = page_ui_panel(root, x, y, width, height, CYBER_PANEL);
    page_ui_apply_card_style(card, accent);
    lv_obj_add_flag(card, LV_OBJ_FLAG_GESTURE_BUBBLE);
    if (callback != NULL)
    {
        lv_obj_add_event_cb(card, callback, LV_EVENT_CLICKED, user_data);
        lv_obj_set_style_bg_color(card, lv_color_hex(CYBER_PURPEL), LV_STATE_PRESSED);
        static const lv_style_prop_t properties[] = {LV_STYLE_BG_COLOR, LV_STYLE_PROP_INV};
        static lv_style_transition_dsc_t transition;
        lv_style_transition_dsc_init(&transition, properties, lv_anim_path_ease_out, 120, 0, NULL);
        lv_obj_set_style_transition(card, &transition, LV_STATE_DEFAULT);
        lv_obj_set_style_transition(card, &transition, LV_STATE_PRESSED);
    }
    else
        lv_obj_remove_flag(card, LV_OBJ_FLAG_CLICKABLE);
    return card;
}

static lv_obj_t *settings_text(lv_obj_t *parent, const char *text, lv_coord_t x,
                               lv_coord_t y, const lv_font_t *font, uint32_t color,
                               lv_coord_t width = 0, lv_text_align_t align = LV_TEXT_ALIGN_LEFT)
{
    lv_obj_t *label = page_ui_label(parent, text, font, color);
    lv_obj_set_pos(label, x, y);
    lv_obj_remove_flag(label, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(label, LV_OBJ_FLAG_GESTURE_BUBBLE);
    if (width > 0)
    {
        lv_obj_set_width(label, width);
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
    }
    lv_obj_set_style_text_align(label, align, 0);
    return label;
}

static void settings_section(lv_obj_t *root, const char *name, lv_coord_t y, lv_coord_t line_x)
{
    settings_text(root, name, 28, y, &lv_font_ShareTechMono1_20, CYBER_TEXT);
    lv_obj_t *rule = page_ui_panel(root, line_x, y + 11, 692 - line_x, 1, CYBER_PURPEL);
    settings_panel_style(rule, CYBER_PURPEL);
    lv_obj_remove_flag(rule, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(rule, LV_OBJ_FLAG_GESTURE_BUBBLE);
}

static void settings_display_icon_draw_cb(lv_event_t *event)
{
    lv_obj_t *object = static_cast<lv_obj_t *>(lv_event_get_target(event));
    lv_area_t area{};
    lv_obj_get_coords(object, &area);
    lv_layer_t *layer = lv_event_get_layer(event);
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.color = lv_color_hex(CYBER_YELLOW_GREEN);
    arc.width = 2;
    arc.center = {area.x1 + 16, area.y1 + 16};
    arc.radius = 7;
    arc.start_angle = 0;
    arc.end_angle = 360;
    lv_draw_arc(layer, &arc);
    static const lv_point_precise_t rays[][2] = {
        {{16, 0}, {16, 4}}, {{25, 7}, {28, 4}}, {{28, 16}, {32, 16}},
        {{25, 25}, {28, 28}}, {{16, 28}, {16, 32}}, {{4, 28}, {7, 25}},
        {{0, 16}, {4, 16}}, {{4, 4}, {7, 7}}};
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = lv_color_hex(CYBER_YELLOW_GREEN);
    line.width = 2;
    for (const auto &ray : rays)
    {
        line.p1 = {area.x1 + ray[0].x, area.y1 + ray[0].y};
        line.p2 = {area.x1 + ray[1].x, area.y1 + ray[1].y};
        lv_draw_line(layer, &line);
    }
}

static lv_obj_t *settings_action_card(lv_obj_t *root, const char *name, const char *symbol,
                                      lv_coord_t x, lv_coord_t y, lv_event_cb_t callback,
                                      void *user_data, uint32_t color)
{
    lv_obj_t *card = settings_card(root, x, y, 324, 54, callback, user_data);
    settings_text(card, symbol, 18, 13, &lv_font_ShareTechMono1_24, color);
    settings_text(card, name, 62, 13, &lv_font_ShareTechMono1_24, color, 228);
    settings_text(card, LV_SYMBOL_RIGHT, 296, 18, &lv_font_ShareTechMono1_16, color);
    return card;
}

static void settings_popup_create(lv_obj_t *root)
{
    s_settings_popup = lv_obj_create(root);
    // Keep dialogs anchored to the settings viewport.
    lv_obj_add_flag(s_settings_popup, LV_OBJ_FLAG_FLOATING);
    lv_obj_remove_flag(s_settings_popup, LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_set_size(s_settings_popup, 720, 720);
    lv_obj_set_pos(s_settings_popup, 0, 0);
    lv_obj_set_style_bg_color(s_settings_popup, lv_color_hex(CYBER_BG), 0);
    lv_obj_set_style_bg_opa(s_settings_popup, LV_OPA_70, 0);
    lv_obj_set_style_border_width(s_settings_popup, 0, 0);
    lv_obj_set_style_pad_all(s_settings_popup, 0, 0);
    lv_obj_remove_flag(s_settings_popup, LV_OBJ_FLAG_SCROLLABLE);

    s_settings_popup_body = lv_obj_create(s_settings_popup);
    lv_obj_set_size(s_settings_popup_body, 560, 560);
    lv_obj_set_pos(s_settings_popup_body, 80, 58);
    settings_panel_style(s_settings_popup_body, CYBER_PANEL);
    page_ui_add_top_left_bottom_right_brackets(
        s_settings_popup_body, 560, 560, CYBER_YELLOW, 7);

    s_settings_popup_title = page_ui_label(s_settings_popup_body, "", &lv_font_ShareTechMono1_24, CYBER_YELLOW);
    lv_obj_set_pos(s_settings_popup_title, 24, 22);
    s_wifi_status = page_ui_label(s_settings_popup_body, "WIFI OFF",
                                  &lv_font_ShareTechMono1_16, CYBER_MUTED);
    lv_obj_set_pos(s_wifi_status, 270, 25);
    lv_obj_set_size(s_wifi_status, 220, 24);
    lv_obj_set_style_text_align(s_wifi_status, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(s_wifi_status, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_add_flag(s_wifi_status, LV_OBJ_FLAG_HIDDEN);
    s_wifi_status_timer = lv_timer_create(settings_wifi_status_refresh, 1000, NULL);
    lv_timer_pause(s_wifi_status_timer);
    s_bluetooth_status = page_ui_label(s_settings_popup_body, "BLE OFF",
                                       &lv_font_ShareTechMono1_16, CYBER_MUTED);
    lv_obj_set_pos(s_bluetooth_status, 270, 25);
    lv_obj_set_size(s_bluetooth_status, 220, 24);
    lv_obj_set_style_text_align(s_bluetooth_status, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(s_bluetooth_status, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_add_flag(s_bluetooth_status, LV_OBJ_FLAG_HIDDEN);
    s_bluetooth_status_timer = lv_timer_create(settings_bluetooth_status_refresh, 1000, NULL);
    lv_timer_pause(s_bluetooth_status_timer);
    for (size_t index = 0; index < 2; ++index)
    {
        s_radio_visual[index] = lv_obj_create(s_settings_popup_body);
        settings_panel_style(s_radio_visual[index], CYBER_BG);
        lv_obj_set_pos(s_radio_visual[index], 24, 72);
        lv_obj_set_size(s_radio_visual[index], 112, 112);
        lv_obj_set_style_radius(s_radio_visual[index], LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_border_width(s_radio_visual[index], 1, 0);
        lv_obj_set_style_border_color(s_radio_visual[index], lv_color_hex(CYBER_PURPEL), 0);
        s_radio_icon[index] = page_ui_label(s_radio_visual[index], index == 0 ? LV_SYMBOL_WIFI : LV_SYMBOL_BLUETOOTH,
                                          &lv_font_ShareTechMono1_32, CYBER_YELLOW_GREEN);
        lv_obj_center(s_radio_icon[index]);
        lv_obj_add_flag(s_radio_visual[index], LV_OBJ_FLAG_HIDDEN);
    }
    for (auto *label : {s_wifi_status, s_bluetooth_status})
    {
        lv_obj_set_pos(label, 160, 86);
        lv_obj_set_size(label, 376, 40);
        lv_obj_set_style_text_font(label, &lv_font_ShareTechMono1_28, 0);
        lv_obj_set_style_text_color(label, lv_color_hex(CYBER_YELLOW_GREEN), 0);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
    }
    s_wifi_network = settings_text(s_settings_popup_body, "", 160, 134,
                                  &lv_font_ShareTechMono1_16, kSettingsMuted, 376);
    s_wifi_note = settings_text(s_settings_popup_body, "", 24, 298,
                               &lv_font_ShareTechMono1_16, kSettingsMuted, 512);
    lv_obj_add_flag(s_wifi_network, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_wifi_note, LV_OBJ_FLAG_HIDDEN);
    static const char *const bluetooth_info_names[] = {
        "ADVERTISED NAME", "LOCAL ADDRESS", "CENTRAL LINK", "CENTRAL IDENTIFIER", "LINK RSSI"};
    const lv_coord_t xs[] = {24, 24, 24, 24, 360};
    const lv_coord_t ys[] = {216, 278, 336, 398, 336};
    const lv_coord_t widths[] = {512, 512, 312, 512, 176};
    for (size_t index = 0; index < 5U; ++index)
    {
        s_bluetooth_info_names[index] = settings_text(s_settings_popup_body, bluetooth_info_names[index],
            xs[index], ys[index], &lv_font_ShareTechMono1_16, kSettingsMuted, widths[index]);
        s_bluetooth_info_values[index] = settings_text(s_settings_popup_body, "--",
            xs[index], ys[index] + 19, index == 0 || index == 2 || index == 4 ? &lv_font_ShareTechMono1_24 : &lv_font_ShareTechMono1_16,
            index == 2 || index == 4 ? CYBER_CYAN : CYBER_TEXT, widths[index]);
        lv_obj_add_flag(s_bluetooth_info_names[index], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_bluetooth_info_values[index], LV_OBJ_FLAG_HIDDEN);
    }
    s_settings_popup_message = page_ui_label(s_settings_popup_body, "", &lv_font_ShareTechMono1_16, CYBER_TEXT);
    lv_obj_set_pos(s_settings_popup_message, 24, 72);
    lv_obj_set_width(s_settings_popup_message, 510);
    lv_obj_set_height(s_settings_popup_message, 250);
    lv_label_set_long_mode(s_settings_popup_message, LV_LABEL_LONG_MODE_WRAP);
    s_settings_popup_x = settings_button(s_settings_popup_body, LV_SYMBOL_CLOSE, 492, 22, 44, 40,
                                         settings_popup_x_cb, NULL, CYBER_YELLOW_GREEN);
    lv_obj_set_style_border_width(s_settings_popup_x, 0, 0);
    lv_obj_add_flag(s_settings_popup_x, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *close_label = lv_obj_get_child(s_settings_popup_x, 0);
    if (close_label != NULL)
    {
        lv_obj_set_size(close_label, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_align(close_label, LV_ALIGN_CENTER, 0, 0);
        lv_obj_set_style_text_align(close_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(close_label, &lv_font_ShareTechMono1_20, 0);
    }
    s_monitor_scroll = lv_obj_create(s_settings_popup_body);
    lv_obj_set_size(s_monitor_scroll, 512, 352);
    lv_obj_set_pos(s_monitor_scroll, 24, 72);
    settings_panel_style(s_monitor_scroll, CYBER_PANEL);
    lv_obj_set_style_bg_opa(s_monitor_scroll, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_monitor_scroll, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_monitor_scroll, LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_set_scroll_dir(s_monitor_scroll, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_monitor_scroll, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_style_pad_bottom(s_monitor_scroll, 6, 0);
    lv_obj_add_flag(s_monitor_scroll, LV_OBJ_FLAG_HIDDEN);

    s_monitor_dashboard = page_ui_panel(s_monitor_scroll, 0, 0, 512, 346, CYBER_PANEL);
    lv_obj_set_style_bg_opa(s_monitor_dashboard, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(s_monitor_dashboard, LV_OBJ_FLAG_CLICKABLE);
    s_monitor_gauge = lv_arc_create(s_monitor_dashboard);
    lv_obj_set_pos(s_monitor_gauge, 4, 0);
    lv_obj_set_size(s_monitor_gauge, 160, 160);
    lv_arc_set_rotation(s_monitor_gauge, 135);
    lv_arc_set_bg_angles(s_monitor_gauge, 0, 270);
    lv_arc_set_range(s_monitor_gauge, 0, 100);
    lv_arc_set_value(s_monitor_gauge, 0);
    lv_obj_remove_style(s_monitor_gauge, NULL, LV_PART_KNOB);
    lv_obj_remove_flag(s_monitor_gauge, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s_monitor_gauge, 10, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_monitor_gauge, 10, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_monitor_gauge, lv_color_hex(CYBER_PURPEL), LV_PART_MAIN);
    lv_obj_set_style_arc_opa(s_monitor_gauge, LV_OPA_40, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_monitor_gauge, lv_color_hex(CYBER_YELLOW_GREEN), LV_PART_INDICATOR);
    s_monitor_percent = settings_text(s_monitor_dashboard, "--%", 12, 48,
        &lv_font_ShareTechMono1_50, CYBER_YELLOW_GREEN, 144, LV_TEXT_ALIGN_CENTER);
    settings_text(s_monitor_dashboard, "BATTERY", 24, 101, &lv_font_ShareTechMono1_16,
                  kSettingsMuted, 120, LV_TEXT_ALIGN_CENTER);
    s_monitor_state = settings_text(s_monitor_dashboard, "--", 192, 30,
        &lv_font_ShareTechMono1_28, CYBER_TEXT, 320);
    s_monitor_stage = settings_text(s_monitor_dashboard, "--", 192, 70,
        &lv_font_ShareTechMono1_16, kSettingsMuted, 320);

    lv_obj_t *flow = page_ui_panel(s_monitor_dashboard, 0, 171, 512, 62, CYBER_BG);
    s_monitor_source = settings_text(flow, "--", 16, 8, &lv_font_ShareTechMono1_20, CYBER_TEXT, 190);
    s_monitor_source_voltage = settings_text(flow, "--", 16, 35, &lv_font_ShareTechMono1_16, kSettingsMuted, 190);
    s_monitor_flow = settings_text(flow, LV_SYMBOL_RIGHT "  " LV_SYMBOL_RIGHT, 213, 19,
        &lv_font_ShareTechMono1_20, CYBER_CYAN, 86, LV_TEXT_ALIGN_CENTER);
    settings_text(flow, "DEVICE", 326, 8, &lv_font_ShareTechMono1_20, CYBER_TEXT, 170, LV_TEXT_ALIGN_RIGHT);
    settings_text(flow, "T-PANEL P4", 326, 35, &lv_font_ShareTechMono1_16, kSettingsMuted, 170, LV_TEXT_ALIGN_RIGHT);
    static const char *const metrics[] = {"BAT VOLTAGE", "BAT CURRENT", "BAT POWER"};
    for (size_t i = 0; i < 3U; ++i)
    {
        const lv_coord_t x = static_cast<lv_coord_t>(i) * 176;
        settings_text(s_monitor_dashboard, metrics[i], x, 254,
                      &lv_font_ShareTechMono1_16, kSettingsMuted, 160);
        s_monitor_metrics[i] = settings_text(s_monitor_dashboard, "--", x, 280,
            &lv_font_ShareTechMono1_24, CYBER_TEXT, 160);
    }
    s_monitor_health = settings_text(s_monitor_dashboard, "--", 0, 324,
        &lv_font_ShareTechMono1_16, kSettingsMuted, 512);
    s_monitor_details_button = lv_button_create(s_settings_popup_body);
    lv_obj_set_pos(s_monitor_details_button, 24, 434);
    lv_obj_set_size(s_monitor_details_button, 512, 42);
    settings_panel_style(s_monitor_details_button, CYBER_PANEL);
    lv_obj_set_style_bg_opa(s_monitor_details_button, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(s_monitor_details_button, 0, 0);
    lv_obj_set_style_bg_opa(s_monitor_details_button, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(s_monitor_details_button, lv_color_hex(CYBER_PURPEL), LV_STATE_PRESSED);
    lv_obj_add_event_cb(s_monitor_details_button, settings_monitor_details_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *details_label = settings_text(s_monitor_details_button, "DETAILS  +", 0, 0,
        &lv_font_ShareTechMono1_16, CYBER_YELLOW_GREEN);
    lv_obj_center(details_label);
    lv_obj_add_flag(s_monitor_details_button, LV_OBJ_FLAG_HIDDEN);
    s_monitor_details = page_ui_panel(s_monitor_scroll, 0, 0, 512, 432, CYBER_BG);
    lv_obj_remove_flag(s_monitor_details, LV_OBJ_FLAG_CLICKABLE);
    for (size_t index = 0; index < 12U; ++index)
    {
        const lv_coord_t row_y = static_cast<lv_coord_t>(index) * 36 + 8;
        s_monitor_names[index] = settings_text(s_monitor_details, kPowerFields[index], 12, row_y,
            &lv_font_ShareTechMono1_16, kSettingsMuted, 224);
        s_monitor_values[index] = settings_text(s_monitor_details, "--", 242, row_y,
            &lv_font_ShareTechMono1_16, CYBER_TEXT, 258, LV_TEXT_ALIGN_RIGHT);
    }
    lv_obj_add_flag(s_monitor_details, LV_OBJ_FLAG_HIDDEN);
    s_charger_toggle = settings_button(s_settings_popup_body, "CHARGER ON / DISABLE", 24, 486, 512, 48,
                                       settings_charger_toggle_cb, NULL, CYBER_YELLOW_GREEN);
    lv_obj_add_flag(s_charger_toggle, LV_OBJ_FLAG_HIDDEN);
    static lv_point_precise_t check_separator_points[] = {{0, 0}, {512, 0}};
    for (std::size_t index = 0; index < kCheckUiCount; ++index)
    {
        const lv_coord_t row_y = 74 + static_cast<lv_coord_t>(index) * 40;
        s_check_names[index] = lv_label_create(s_settings_popup_body);
        lv_obj_set_pos(s_check_names[index], 24, row_y);
        lv_obj_set_size(s_check_names[index], 260, 32);
        lv_obj_set_style_text_font(s_check_names[index], &lv_font_ShareTechMono1_20, 0);
        lv_obj_set_style_text_color(s_check_names[index], lv_color_hex(CYBER_TEXT), 0);
        lv_obj_set_style_text_align(s_check_names[index], LV_TEXT_ALIGN_LEFT, 0);
        s_check_values[index] = lv_label_create(s_settings_popup_body);
        lv_obj_set_pos(s_check_values[index], 300, row_y);
        lv_obj_set_size(s_check_values[index], 236, 32);
        lv_obj_set_style_text_font(s_check_values[index], &lv_font_ShareTechMono1_20, 0);
        lv_obj_set_style_text_color(s_check_values[index], lv_color_hex(CYBER_GREEN), 0);
        lv_obj_set_style_text_align(s_check_values[index], LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(s_check_values[index], LV_LABEL_LONG_MODE_DOTS);
        s_check_lines[index] = lv_line_create(s_settings_popup_body);
        lv_obj_set_pos(s_check_lines[index], 24, row_y + 34);
        lv_obj_set_size(s_check_lines[index], 512, 1);
        lv_line_set_points(s_check_lines[index], check_separator_points, 2);
        lv_obj_set_style_line_width(s_check_lines[index], 1, 0);
        lv_obj_set_style_line_color(s_check_lines[index], lv_color_hex(CYBER_YELLOW_GREEN), 0);
        lv_obj_set_style_line_opa(s_check_lines[index], LV_OPA_30, 0);
        lv_obj_add_flag(s_check_names[index], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_check_values[index], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_check_lines[index], LV_OBJ_FLAG_HIDDEN);
    }
    s_sd_content = lv_obj_create(s_settings_popup_body);
    lv_obj_set_pos(s_sd_content, 24, 72);
    lv_obj_set_size(s_sd_content, 512, 324);
    settings_panel_style(s_sd_content, CYBER_PANEL);
    lv_obj_set_style_bg_opa(s_sd_content, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(s_sd_content, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s_sd_content, LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_set_scroll_dir(s_sd_content, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_sd_content, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_add_flag(s_sd_content, LV_OBJ_FLAG_HIDDEN);
    s_sd_dashboard = page_ui_panel(s_sd_content, 0, 0, 512, 320, CYBER_PANEL);
    lv_obj_set_style_bg_opa(s_sd_dashboard, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(s_sd_dashboard, LV_OBJ_FLAG_CLICKABLE);

    static const lv_point_precise_t card_outline[] = {
        {2, 2}, {94, 2}, {134, 42}, {134, 170}, {2, 170}, {2, 2}};
    s_sd_card_outline = lv_line_create(s_sd_dashboard);
    lv_line_set_points(s_sd_card_outline, card_outline, 6);
    lv_obj_set_pos(s_sd_card_outline, 6, 4);
    lv_obj_set_style_line_width(s_sd_card_outline, 3, 0);
    lv_obj_set_style_line_color(s_sd_card_outline, lv_color_hex(CYBER_YELLOW_GREEN), 0);
    for (lv_coord_t i = 0; i < 5; ++i)
    {
        lv_obj_t *contact = page_ui_panel(s_sd_dashboard, 22 + i * 14, 22, 8, 28, CYBER_YELLOW_GREEN);
        lv_obj_set_style_radius(contact, 1, 0);
        lv_obj_remove_flag(contact, LV_OBJ_FLAG_CLICKABLE);
    }
    settings_text(s_sd_dashboard, "SD", 18, 72, &lv_font_ShareTechMono1_50,
                  CYBER_TEXT, 112, LV_TEXT_ALIGN_CENTER);
    settings_text(s_sd_dashboard, "STORAGE", 18, 133, &lv_font_ShareTechMono1_12,
                  kSettingsMuted, 112, LV_TEXT_ALIGN_CENTER);
    settings_text(s_sd_dashboard, "TOTAL CAPACITY", 184, 8,
                  &lv_font_ShareTechMono1_16, kSettingsMuted);
    s_sd_capacity = settings_text(s_sd_dashboard, "--", 184, 32,
        &lv_font_ShareTechMono1_50, CYBER_YELLOW_GREEN, 328);
    s_sd_name = settings_text(s_sd_dashboard, "--", 184, 98,
        &lv_font_ShareTechMono1_24, CYBER_TEXT, 328);
    s_sd_type = settings_text(s_sd_dashboard, "--", 184, 132,
        &lv_font_ShareTechMono1_16, kSettingsMuted, 328);
    lv_obj_t *sd_path = page_ui_panel(s_sd_dashboard, 0, 192, 512, 62, CYBER_BG);
    lv_obj_remove_flag(sd_path, LV_OBJ_FLAG_CLICKABLE);
    settings_text(sd_path, LV_SYMBOL_SD_CARD, 16, 18, &lv_font_ShareTechMono1_24, CYBER_YELLOW_GREEN);
    settings_text(sd_path, "SD CARD", 54, 21, &lv_font_ShareTechMono1_20, CYBER_TEXT, 140);
    s_sd_flow = settings_text(sd_path, "--", 210, 21, &lv_font_ShareTechMono1_20,
        CYBER_YELLOW_GREEN, 90, LV_TEXT_ALIGN_CENTER);
    s_sd_target = settings_text(sd_path, "--", 310, 21, &lv_font_ShareTechMono1_20,
        CYBER_TEXT, 186, LV_TEXT_ALIGN_RIGHT);
    s_sd_access = settings_text(s_sd_dashboard, "--", 0, 272,
        &lv_font_ShareTechMono1_24, CYBER_TEXT, 512);
    s_sd_note = settings_text(s_sd_dashboard, "--", 0, 304,
        &lv_font_ShareTechMono1_16, kSettingsMuted, 512);

    s_sd_details = page_ui_panel(s_sd_content, 0, 0, 512, 308, CYBER_BG);
    lv_obj_remove_flag(s_sd_details, LV_OBJ_FLAG_CLICKABLE);
    for (size_t index = 0; index < 7U; ++index)
    {
        const lv_coord_t row_y = 12 + static_cast<lv_coord_t>(index) * 42;
        settings_text(s_sd_details, kSdFields[index], 12, row_y,
            &lv_font_ShareTechMono1_16, kSettingsMuted, 180);
        s_sd_info_values[index] = settings_text(s_sd_details, "--", 198, row_y,
            &lv_font_ShareTechMono1_20, CYBER_TEXT, 302, LV_TEXT_ALIGN_RIGHT);
    }
    lv_obj_add_flag(s_sd_details, LV_OBJ_FLAG_HIDDEN);
    s_sd_error = settings_text(s_settings_popup_body, "", 24, 400,
        &lv_font_ShareTechMono1_16, CYBER_MAGENTA, 512);
    lv_obj_add_flag(s_sd_error, LV_OBJ_FLAG_HIDDEN);
    s_sd_details_button = lv_button_create(s_settings_popup_body);
    lv_obj_set_pos(s_sd_details_button, 24, 434);
    lv_obj_set_size(s_sd_details_button, 512, 42);
    settings_panel_style(s_sd_details_button, CYBER_PANEL);
    lv_obj_set_style_bg_opa(s_sd_details_button, LV_OPA_TRANSP, 0);
    lv_obj_set_style_shadow_width(s_sd_details_button, 0, 0);
    lv_obj_set_style_bg_opa(s_sd_details_button, LV_OPA_30, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(s_sd_details_button, lv_color_hex(CYBER_PURPEL), LV_STATE_PRESSED);
    lv_obj_add_event_cb(s_sd_details_button, settings_sd_details_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sd_details_label = settings_text(s_sd_details_button, "DETAILS  +", 0, 0,
        &lv_font_ShareTechMono1_16, CYBER_YELLOW_GREEN);
    lv_obj_center(sd_details_label);
    lv_obj_add_flag(s_sd_details_button, LV_OBJ_FLAG_HIDDEN);
    static lv_point_precise_t ship_separator_points[] = {{0, 0}, {512, 0}};
    for (std::uint8_t index = 0; index < kFlowUiCapacity; ++index)
    {
        const lv_coord_t row_y = 112 + (lv_coord_t)index * 36;
        s_ship_names[index] = lv_label_create(s_settings_popup_body);
        lv_obj_set_pos(s_ship_names[index], 24, row_y);
        lv_obj_set_size(s_ship_names[index], 260, 30);
        lv_obj_set_style_text_font(s_ship_names[index], &lv_font_ShareTechMono1_20, 0);
        lv_obj_set_style_text_color(s_ship_names[index], lv_color_hex(CYBER_TEXT), 0);
        lv_obj_set_style_text_align(s_ship_names[index], LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_text(s_ship_names[index], settings_ship_step_name(index));
        s_ship_steps[index] = lv_label_create(s_settings_popup_body);
        lv_obj_set_pos(s_ship_steps[index], 300, row_y);
        lv_obj_set_size(s_ship_steps[index], 236, 30);
        lv_obj_set_style_text_font(s_ship_steps[index], &lv_font_ShareTechMono1_20, 0);
        lv_obj_set_style_text_color(s_ship_steps[index], lv_color_hex(CYBER_YELLOW_GREEN), 0);
        lv_obj_set_style_text_align(s_ship_steps[index], LV_TEXT_ALIGN_RIGHT, 0);
        s_ship_lines[index] = lv_line_create(s_settings_popup_body);
        lv_obj_set_pos(s_ship_lines[index], 24, row_y + 32);
        lv_obj_set_size(s_ship_lines[index], 512, 1);
        lv_line_set_points(s_ship_lines[index], ship_separator_points, 2);
        lv_obj_set_style_line_width(s_ship_lines[index], 1, 0);
        lv_obj_set_style_line_color(s_ship_lines[index], lv_color_hex(CYBER_YELLOW_GREEN), 0);
        lv_obj_set_style_line_opa(s_ship_lines[index], LV_OPA_30, 0);
        lv_obj_add_flag(s_ship_names[index], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ship_steps[index], LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_ship_lines[index], LV_OBJ_FLAG_HIDDEN);
    }
    s_sd_msc_toggle = settings_button(s_settings_popup_body, "USB MSC OFF / ENABLE", 24, 486, 512, 48,
                                      settings_sd_msc_toggle_cb, NULL, CYBER_YELLOW);
    lv_obj_add_flag(s_sd_msc_toggle, LV_OBJ_FLAG_HIDDEN);

    s_settings_popup_yes = settings_button(s_settings_popup_body, "YES", 24, 350, 204, 48,
                                           settings_popup_yes_cb, NULL, CYBER_GREEN);
    s_settings_popup_no = settings_button(s_settings_popup_body, "NO", 272, 350, 204, 48,
                                          settings_popup_no_cb, NULL, CYBER_MAGENTA);
    s_settings_popup_alt = settings_button(s_settings_popup_body, "CLOSE", 272, 350, 204, 48,
                                           settings_popup_close_cb, NULL, CYBER_MAGENTA);
    lv_obj_add_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);

    s_wifi_toggle = settings_button(s_settings_popup_body, "WIFI ON", 24, 486, 512, 48,
                                    settings_wifi_toggle_cb, NULL, CYBER_YELLOW_GREEN);
    s_bluetooth_toggle = settings_button(s_settings_popup_body, "BLE ON", 24, 486, 512, 48,
                                         settings_bluetooth_toggle_cb, NULL, CYBER_YELLOW_GREEN);
    lv_obj_add_flag(s_bluetooth_toggle, LV_OBJ_FLAG_HIDDEN);
    s_wifi_scan = settings_button(s_settings_popup_body, "SCAN", 24, 382, 512, 48,
                                  settings_wifi_scan_cb, NULL, CYBER_YELLOW_GREEN);
    s_wifi_connect = settings_button(s_settings_popup_body, "CONNECT", 24, 434, 512, 48,
                                     settings_wifi_connect_cb, NULL, CYBER_YELLOW_GREEN);
    s_wifi_close = settings_button(s_settings_popup_body, "CLOSE", 368, 490, 168, 48,
                                   settings_popup_close_cb, NULL, CYBER_MAGENTA);
    lv_obj_add_flag(s_wifi_close, LV_OBJ_FLAG_HIDDEN);
    // The shared button style has no disabled appearance; dim the whole action,
    // including its label and corner brackets, while a radio action is unavailable.
    lv_obj_set_style_opa(s_wifi_scan, LV_OPA_30, LV_STATE_DISABLED);
    lv_obj_set_style_opa(s_wifi_connect, LV_OPA_30, LV_STATE_DISABLED);
    s_wifi_ssid = lv_textarea_create(s_settings_popup_body);
    lv_obj_set_size(s_wifi_ssid, 512, 48);
    lv_obj_set_pos(s_wifi_ssid, 24, 72);
    lv_textarea_set_placeholder_text(s_wifi_ssid, "SSID");
    lv_textarea_set_one_line(s_wifi_ssid, true);
    lv_textarea_set_max_length(s_wifi_ssid, 32);
    lv_obj_set_style_text_font(s_wifi_ssid, &lv_font_ShareTechMono1_16, 0);
    lv_obj_set_style_text_color(s_wifi_ssid, lv_color_hex(CYBER_YELLOW_GREEN), 0);
    lv_obj_set_style_border_width(s_wifi_ssid, 0, 0);
    lv_obj_set_style_bg_color(s_wifi_ssid, lv_color_hex(CYBER_BG), 0);
    lv_obj_clear_flag(s_wifi_ssid, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_HIDDEN |
                                                              LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_add_flag(s_wifi_ssid, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_wifi_ssid, settings_wifi_input_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_wifi_ssid, settings_wifi_input_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_wifi_ssid, settings_wifi_input_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_wifi_ssid, settings_wifi_input_cb, LV_EVENT_FOCUSED, NULL);
    s_wifi_password = lv_textarea_create(s_settings_popup_body);
    lv_obj_set_size(s_wifi_password, 512, 48);
    lv_obj_set_pos(s_wifi_password, 24, 128);
    lv_textarea_set_placeholder_text(s_wifi_password, "PASSWORD");
    lv_textarea_set_one_line(s_wifi_password, true);
    lv_textarea_set_max_length(s_wifi_password, 64);
    lv_textarea_set_password_mode(s_wifi_password, true);
    lv_obj_set_style_text_font(s_wifi_password, &lv_font_ShareTechMono1_16, 0);
    lv_obj_set_style_text_color(s_wifi_password, lv_color_hex(CYBER_YELLOW_GREEN), 0);
    lv_obj_set_style_border_width(s_wifi_password, 0, 0);
    lv_obj_set_style_bg_color(s_wifi_password, lv_color_hex(CYBER_BG), 0);
    lv_obj_clear_flag(s_wifi_password, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_HIDDEN |
                                                                  LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_add_flag(s_wifi_password, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_wifi_password, settings_wifi_input_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_wifi_password, settings_wifi_input_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_wifi_password, settings_wifi_input_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_wifi_password, settings_wifi_input_cb, LV_EVENT_FOCUSED, NULL);
    s_wifi_results = lv_obj_create(s_settings_popup_body);
    s_wifi_scan_timer = lv_timer_create(settings_wifi_scan_refresh, 100, NULL);
    lv_timer_pause(s_wifi_scan_timer);
    /* Keep the result viewport above the fixed credential fields.  The
     * viewport scrolls internally when more than four rows are returned. */
    lv_obj_set_size(s_wifi_results, 512, 180);
    lv_obj_set_pos(s_wifi_results, 24, 190);
    lv_obj_set_style_bg_color(s_wifi_results, lv_color_hex(CYBER_BG), 0);
    lv_obj_set_style_bg_opa(s_wifi_results, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_wifi_results, 0, 0);
    lv_obj_set_style_pad_all(s_wifi_results, 0, 0);
    lv_obj_set_style_radius(s_wifi_results, 0, 0);
    lv_obj_add_flag(s_wifi_results, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s_wifi_results, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_wifi_results, LV_SCROLLBAR_MODE_OFF);
    lv_obj_add_flag(s_wifi_results, LV_OBJ_FLAG_HIDDEN);
    s_wifi_keyboard = lv_keyboard_create(root);
    lv_obj_add_flag(s_wifi_keyboard, LV_OBJ_FLAG_FLOATING);
    lv_obj_remove_flag(s_wifi_keyboard, LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_set_size(s_wifi_keyboard, 720, 360 - PAGE_UI_BOTTOM_MARGIN);
    /* Keep the keyboard top at mid-screen and reserve the bottom margin. */
    lv_obj_align(s_wifi_keyboard, LV_ALIGN_BOTTOM_MID, 0, -PAGE_UI_BOTTOM_MARGIN);
    page_ui_apply_keyboard_style(s_wifi_keyboard);
    lv_obj_add_event_cb(s_wifi_keyboard, settings_wifi_keyboard_event_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_wifi_keyboard, settings_wifi_keyboard_event_cb, LV_EVENT_CANCEL, NULL);
    lv_obj_add_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_settings_popup, LV_OBJ_FLAG_HIDDEN);
    s_ship_refresh_timer = lv_timer_create(settings_ship_ui_refresh, 100, NULL);
    lv_timer_pause(s_ship_refresh_timer);
}

static void settings_page_create(Page *page)
{
    lv_obj_set_style_bg_color(page->root, lv_color_hex(CYBER_BG), 0);
    lv_obj_set_style_pad_all(page->root, 0, 0);
    lv_obj_set_scrollbar_mode(page->root, LV_SCROLLBAR_MODE_OFF);
    lv_obj_remove_flag(page->root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(page->root, LV_DIR_NONE);
    lv_obj_scroll_to_y(page->root, 0, LV_ANIM_OFF);

    page_ui_header(page, "SETTINGS", "T-PANEL / P4");
    settings_section(page->root, "CONNECTION", 128, 156);

    lv_obj_t *wifi = settings_card(page->root, 28, 160, 324, 110,
                                    settings_connection_cb, (void *)"WIFI", CYBER_PURPEL);
    settings_text(wifi, LV_SYMBOL_WIFI, 18, 19, &lv_font_ShareTechMono1_28, CYBER_YELLOW_GREEN);
    settings_text(wifi, "WI-FI", 64, 16, &lv_font_ShareTechMono1_28, CYBER_TEXT);
    s_overview_wifi_state = settings_text(wifi, "OFF", 260, 20,
                                          &lv_font_ShareTechMono1_16, CYBER_YELLOW_GREEN,
                                          44, LV_TEXT_ALIGN_RIGHT);
    s_overview_wifi = settings_text(wifi, "NOT CONNECTED", 20, 68,
                                    &lv_font_ShareTechMono1_20, kSettingsMuted, 256);
    settings_text(wifi, LV_SYMBOL_RIGHT, 294, 70, &lv_font_ShareTechMono1_16, CYBER_YELLOW_GREEN);

    lv_obj_t *bluetooth = settings_card(page->root, 368, 160, 324, 110,
                                         settings_connection_cb, (void *)"BT");
    s_overview_bluetooth_icon = settings_text(bluetooth, LV_SYMBOL_BLUETOOTH, 18, 20,
                                              &lv_font_ShareTechMono1_28, CYBER_YELLOW_GREEN);
    settings_text(bluetooth, "BLUETOOTH", 62, 16, &lv_font_ShareTechMono1_24, CYBER_TEXT);
    s_overview_bluetooth = settings_text(bluetooth, "NOT CONNECTED", 20, 68,
                                          &lv_font_ShareTechMono1_16, kSettingsMuted, 206);
    s_overview_bluetooth_state = settings_text(bluetooth, "OFF", 228, 68,
                                               &lv_font_ShareTechMono1_20, kSettingsMuted,
                                               44, LV_TEXT_ALIGN_RIGHT);
    settings_text(bluetooth, LV_SYMBOL_RIGHT, 294, 70, &lv_font_ShareTechMono1_16, kSettingsMuted);

    lv_obj_t *display = settings_card(page->root, 28, 288, 664, 116, NULL, NULL, CYBER_YELLOW_GREEN);
    lv_obj_t *sun = page_ui_panel(display, 18, 18, 32, 32, CYBER_BG);
    lv_obj_set_style_bg_opa(sun, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(sun, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(sun, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(sun, settings_display_icon_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    settings_text(display, "DISPLAY BRIGHTNESS", 64, 16, &lv_font_ShareTechMono1_24, CYBER_TEXT);
    s_brightness_value = settings_text(display, "--%", 526, 10, &lv_font_ShareTechMono1_32,
                                        CYBER_YELLOW_GREEN, 118, LV_TEXT_ALIGN_RIGHT);
    settings_text(display, "MIN", 20, 74, &lv_font_ShareTechMono1_16, kSettingsMuted);
    settings_text(display, "MAX", 612, 74, &lv_font_ShareTechMono1_16, kSettingsMuted);
    s_brightness_slider = lv_slider_create(display);
    lv_obj_set_pos(s_brightness_slider, 68, 78);
    lv_obj_set_size(s_brightness_slider, 528, 8);
    lv_slider_set_range(s_brightness_slider, 0, 100);
    lv_obj_set_ext_click_area(s_brightness_slider, 18);
    // A horizontal brightness drag must not trigger the page's return gesture.
    lv_obj_remove_flag(s_brightness_slider, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_set_style_bg_color(s_brightness_slider, lv_color_hex(CYBER_PURPEL), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_brightness_slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_brightness_slider, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_brightness_slider, lv_color_hex(CYBER_YELLOW_GREEN), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_brightness_slider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s_brightness_slider, 0, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_brightness_slider, lv_color_hex(CYBER_YELLOW_GREEN), LV_PART_KNOB);
    lv_obj_set_style_radius(s_brightness_slider, 0, LV_PART_KNOB);
    lv_obj_set_style_pad_hor(s_brightness_slider, 4, LV_PART_KNOB);
    lv_obj_set_style_pad_ver(s_brightness_slider, 11, LV_PART_KNOB);
    lv_obj_add_event_cb(s_brightness_slider, settings_brightness_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);
    settings_brightness_refresh();

    lv_obj_t *monitor = settings_card(page->root, 28, 422, 664, 70, settings_monitor_cb, NULL);
    settings_text(monitor, LV_SYMBOL_BATTERY_FULL, 18, 23, &lv_font_ShareTechMono1_24, CYBER_YELLOW_GREEN);
    settings_text(monitor, "POWER MONITOR", 64, 10, &lv_font_ShareTechMono1_24, CYBER_TEXT);
    settings_text(monitor, "CHARGE / BATTERY STATUS", 64, 39, &lv_font_ShareTechMono1_16, kSettingsMuted);
    s_overview_battery = settings_text(monitor, "--%", 510, 10, &lv_font_ShareTechMono1_28,
                                       CYBER_YELLOW_GREEN, 102, LV_TEXT_ALIGN_RIGHT);
    s_overview_power = settings_text(monitor, "UNAVAILABLE", 450, 41, &lv_font_ShareTechMono1_16,
                                     kSettingsMuted, 162, LV_TEXT_ALIGN_RIGHT);
    settings_text(monitor, LV_SYMBOL_RIGHT, 638, 28, &lv_font_ShareTechMono1_16, kSettingsMuted);

    settings_section(page->root, "SYSTEM", 510, 112);
    lv_obj_t *msc = settings_action_card(page->root, "SD-MSC", LV_SYMBOL_SD_CARD, 28, 544,
                                          settings_sd_msc_cb, NULL, CYBER_TEXT);
    lv_obj_add_flag(lv_obj_get_child(msc, 2), LV_OBJ_FLAG_HIDDEN);
    s_overview_msc = settings_text(msc, "OFF", 260, 18, &lv_font_ShareTechMono1_16,
                                   kSettingsMuted, 44, LV_TEXT_ALIGN_RIGHT);
    settings_action_card(page->root, "HARDWARE CHECK", LV_SYMBOL_OK, 368, 544,
                          settings_system_cb, (void *)(uintptr_t)SETTINGS_ACTION_CHECK, CYBER_TEXT);
    lv_obj_t *sleep = settings_action_card(page->root, "SLEEP", LV_SYMBOL_POWER, 28, 610,
                                           settings_system_cb, (void *)(uintptr_t)SETTINGS_ACTION_SLEEP_MODE, CYBER_TEXT);
    lv_obj_set_style_text_color(lv_obj_get_child(sleep, 0), lv_color_hex(CYBER_YELLOW_GREEN), 0);
    settings_action_card(page->root, "SHUTDOWN", LV_SYMBOL_POWER, 368, 610,
                          settings_system_cb, (void *)(uintptr_t)SETTINGS_ACTION_SHIP, CYBER_MAGENTA);
    lv_obj_t *footer_rule = page_ui_panel(page->root, 28, 720 - PAGE_UI_BOTTOM_MARGIN - 30,
                                          664, 1, CYBER_PURPEL);
    settings_panel_style(footer_rule, CYBER_PURPEL);
    lv_obj_remove_flag(footer_rule, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *firmware = settings_text(page->root, "FW v1.0.0", 0, 0,
                                       &lv_font_ShareTechMono1_16, kSettingsMuted);
    lv_obj_align(firmware, LV_ALIGN_BOTTOM_LEFT, 28, -PAGE_UI_BOTTOM_MARGIN);
    lv_obj_t *hardware = settings_text(page->root, "HW T-PANEL-P4-STANDARD", 0, 0,
                                       &lv_font_ShareTechMono1_16, kSettingsMuted,
                                       292, LV_TEXT_ALIGN_RIGHT);
    lv_obj_align(hardware, LV_ALIGN_BOTTOM_RIGHT, -28, -PAGE_UI_BOTTOM_MARGIN);
    settings_popup_create(page->root);
    settings_overview_refresh(NULL);
    s_overview_timer = lv_timer_create(settings_overview_refresh, 1000, NULL);
}

static void settings_page_destroy(Page *page)
{
    (void)page;
    lv_timer_t **timers[] = {&s_overview_timer, &s_wifi_status_timer,
                             &s_bluetooth_status_timer, &s_wifi_scan_timer};
    for (lv_timer_t **timer : timers)
    {
        if (*timer != NULL)
        {
            lv_timer_del(*timer);
            *timer = NULL;
        }
    }
    if (s_ship_refresh_timer != NULL)
    {
        lv_timer_del(s_ship_refresh_timer);
        s_ship_refresh_timer = NULL;
    }
    if (s_monitor_timer != NULL)
    {
        lv_timer_del(s_monitor_timer);
        s_monitor_timer = NULL;
    }
    s_settings_popup = NULL;
    s_overview_bluetooth_icon = NULL;
    s_brightness_slider = NULL;
    s_brightness_value = NULL;
}

static void settings_page_leave(Page *page)
{
    (void)page;
    (void)ui_page_destroy(PAGE_SET);
}

static void settings_page_gesture(Page *page, GestureDirection direction)
{
    if (!s_ship_running)
        page_ui_back_gesture(page, direction);
}

extern "C" void settings_page_register(void)
{
    Page page{};

    page.id = PAGE_SET;

    page.name = "settings";

    page.on_create = settings_page_create;

    page.on_destroy = settings_page_destroy;

    page.on_leave = settings_page_leave;
    page.on_gesture = settings_page_gesture;
    ui_page_register(&page);
}
