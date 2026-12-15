#include "page_common.h"
#include "../assets/image/app_icons.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <esp_heap_caps.h>
#include <src/core/lv_obj_event_private.h>
#include <src/misc/lv_area_private.h>
#include <freertos/task.h>
#include <services/service_context.hpp>
#include <services/wifi_control.h>
#include <services/bluetooth_control.h>
#include <services/set_control.hpp>
#include <services/music_audio.h>

namespace factory::ui
{
    namespace
    {
        constexpr const char *kPowerKeys[] = {
            "BATTERY", "DIRECTION", "BAT VOLTAGE", "BAT CURRENT", "BAT POWER", "VBUS VOLTAGE",
            "CHARGE STATE", "BAT PRESENT", "VBUS PRESENT", "THERMAL LIMIT", "INPUT LIMIT", "FAULT"};
        constexpr size_t kPowerCount = sizeof(kPowerKeys) / sizeof(kPowerKeys[0]);
        constexpr size_t SETTINGS_POWER_TEXT_SIZE = 512U;
        constexpr lv_coord_t kPanelWidth = 480;
        constexpr lv_coord_t kOptionsX = 120;
        constexpr lv_coord_t kOptionsY = 150;
        constexpr lv_coord_t kOptionsHeight = 400;
        // A centered 480x480 panel (including its halo) fits inside 720x720 round glass.
        constexpr lv_coord_t kPopupSize = 480;
        constexpr lv_coord_t kPopupContentWidth = kPopupSize - 48;
        constexpr lv_coord_t kPopupActionY = 414;
        constexpr lv_coord_t kCardHeight = 88;
        constexpr lv_coord_t kRowGap = 12;

        struct SetUi
        {
            lv_obj_t *root{};
            lv_obj_t *wifi{}, *bluetooth{}, *usb{}, *wifi_detail{}, *bluetooth_detail{}, *usb_detail{};
            lv_obj_t *brightness{}, *volume{};
            lv_obj_t *brightness_value{}, *volume_value{};
            lv_timer_t *timer{};
        };

        SetUi s_set;

        static lv_obj_t *page_ui_design_panel(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                                               lv_coord_t width, lv_coord_t height,
                                               lv_coord_t radius = 18, lv_opa_t opacity = 31)
        {
            lv_obj_t *panel = lv_obj_create(parent);
            lv_obj_remove_style_all(panel);
            lv_obj_set_pos(panel, x, y);
            lv_obj_set_size(panel, width, height);
            lv_obj_set_style_radius(panel, radius, 0);
            lv_obj_set_style_bg_color(panel, lv_color_hex(BG_COLOR_WHITE), 0);
            lv_obj_set_style_bg_opa(panel, opacity, 0);
            lv_obj_set_style_border_width(panel, 0, 0);
            lv_obj_set_style_pad_all(panel, 0, 0);
            lv_obj_remove_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
            return panel;
        }

        static lv_obj_t *page_ui_design_label(lv_obj_t *parent, const char *text,
                                               const lv_font_t *font, lv_coord_t x,
                                               lv_coord_t y, lv_coord_t width,
                                               lv_opa_t opacity = LV_OPA_COVER)
        {
            lv_obj_t *label = page_ui_label(parent, text, font, BG_COLOR_WHITE);
            lv_obj_set_pos(label, x, y);
            lv_obj_set_width(label, width);
            lv_obj_set_style_text_opa(label, opacity, 0);
            return label;
        }

        static lv_obj_t *page_ui_design_image(lv_obj_t *parent, const lv_image_dsc_t *image,
                                               lv_coord_t x, lv_coord_t y)
        {
            if (image == nullptr)
                return nullptr;
            lv_obj_t *object = lv_image_create(parent);
            lv_image_set_src(object, image);
            lv_obj_set_pos(object, x, y);
            return object;
        }

        static void page_ui_design_header(lv_obj_t *root, const char *title,
                                           const char *subtitle, bool back)
        {
            (void)back;
            lv_obj_t *heading = page_ui_label(root, title, &lv_font_Inter_18pt_ExtraBold_36,
                                               BG_COLOR_WHITE);
            lv_obj_align(heading, LV_ALIGN_TOP_MID, 0, 38);
            lv_obj_t *sub = page_ui_label(root, subtitle, &lv_font_Inter_18pt_Thin_16,
                                           BG_COLOR_WHITE);
            lv_obj_align(sub, LV_ALIGN_TOP_MID, 0, 84);
        }

        static void page_ui_apply_icon_style(lv_obj_t *object)
        {
            page_ui_apply_panel_style(object, BG_COLOR_BOTTOM);
        }

        static void settings_level_changed(lv_event_t *event)
        {
            lv_obj_t *control = static_cast<lv_obj_t *>(lv_event_get_target(event));
            const lv_event_code_t code = lv_event_get_code(event);
            if (code != LV_EVENT_VALUE_CHANGED && code != LV_EVENT_RELEASED &&
                code != LV_EVENT_PRESS_LOST && code != LV_EVENT_CLICKED)
                return;
            if (control == s_set.brightness)
            {
                const int value = lv_arc_get_value(control);
                (void)settings_control_set_backlight_brightness(static_cast<uint8_t>(value));
                if (s_set.brightness_value != nullptr)
                    lv_label_set_text_fmt(s_set.brightness_value, "%d%%", value);
            }
            else if (control == s_set.volume)
            {
                const int value = lv_arc_get_value(control);
                music_audio_set_volume_percent(value);
                if (s_set.volume_value != nullptr)
                    lv_label_set_text_fmt(s_set.volume_value, "%d%%", value);
            }
        }

        static void page_ui_level_create(lv_obj_t *root, lv_obj_t *&arc,
                                          esp_err_t (*get_value)(uint8_t *), bool brightness)
        {
            arc = lv_arc_create(root);
            lv_obj_remove_style_all(arc);
            lv_obj_set_size(arc, 680, 680);
            lv_obj_center(arc);
            // Match the music page's thin, rounded outer-ring control. Mirror
            // the same 40-degree track to the left for brightness.
            lv_arc_set_bg_angles(arc, brightness ? 250 : 70, brightness ? 290 : 110);
            lv_arc_set_rotation(arc, 270);
            // Mirrored tracks both increase toward the upper icon.
            lv_arc_set_mode(arc, brightness ? LV_ARC_MODE_NORMAL : LV_ARC_MODE_REVERSE);
            lv_arc_set_range(arc, brightness ? 5 : 0, 100);
            uint8_t value = 50;
            if (get_value != nullptr)
                (void)get_value(&value);
            else
            {
                value = music_audio_get_volume_percent();
                if (value == 0U)
                    value = 65U;
            }
            lv_arc_set_value(arc, value);
            lv_obj_set_style_arc_color(arc, lv_color_hex(BG_COLOR_WHITE), LV_PART_MAIN);
            lv_obj_set_style_arc_opa(arc, LV_OPA_50, LV_PART_MAIN);
            lv_obj_set_style_arc_width(arc, 10, LV_PART_MAIN);
            lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
            lv_obj_set_style_arc_color(arc, lv_color_hex(BG_COLOR_WHITE), LV_PART_INDICATOR);
            lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_INDICATOR);
            lv_obj_set_style_arc_width(arc, 10, LV_PART_INDICATOR);
            lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
            lv_obj_set_style_bg_color(arc, lv_color_hex(BG_COLOR_WHITE), LV_PART_KNOB);
            lv_obj_set_style_bg_opa(arc, LV_OPA_COVER, LV_PART_KNOB);
            lv_obj_set_style_radius(arc, LV_RADIUS_CIRCLE, LV_PART_KNOB);
            lv_obj_set_style_pad_all(arc, 3, LV_PART_KNOB);
            lv_obj_add_flag(arc, static_cast<lv_obj_flag_t>(
                                    LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_ADV_HITTEST));
            lv_obj_add_flag(arc, LV_OBJ_FLAG_GESTURE_BUBBLE);
            lv_obj_add_event_cb(arc, settings_level_changed, LV_EVENT_ALL, nullptr);
        }

        static lv_obj_t *levelPercentage(lv_obj_t *root, lv_obj_t *arc, lv_coord_t x)
        {
            auto *label = page_ui_design_label(root, "", &lv_font_Inter_18pt_Regular_16,
                                               x, 349, 64, 204);
            lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_CLIP);
            lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_add_flag(label, LV_OBJ_FLAG_GESTURE_BUBBLE);
            lv_label_set_text_fmt(label, "%d%%", static_cast<int>(lv_arc_get_value(arc)));
            return label;
        }

        lv_obj_t *setLabel(lv_obj_t *parent, const char *text,
                           const lv_font_t *font, uint32_t color)
        {
            return page_ui_label(parent, text, font, color);
        }

        void stylePanel(lv_obj_t *object, lv_coord_t radius = 22)
        {
            if (object == nullptr)
                return;
            page_ui_apply_icon_style(object);
            lv_obj_set_style_bg_grad(object, nullptr, 0);
            lv_obj_set_style_bg_color(object, lv_color_hex(BG_COLOR_WHITE), 0);
            lv_obj_set_style_bg_opa(object, 31, 0);
            lv_obj_set_style_border_width(object, 0, 0);
            lv_obj_set_style_shadow_width(object, 0, 0);
            lv_obj_set_style_radius(object, radius, LV_PART_MAIN);
            lv_obj_remove_flag(object, LV_OBJ_FLAG_SCROLLABLE);
        }

        lv_obj_t *s_settings_menu{};
        lv_obj_t *s_flow_scroll{};
        lv_obj_t *s_check_scroll{};

        lv_obj_t *settings_ui_button(lv_obj_t *parent, const char *, const char *text,
                                     lv_coord_t width, lv_coord_t height,
                                     lv_event_cb_t callback, void *data)
        {
            lv_obj_t *button = lv_obj_create(parent);
            lv_obj_set_size(button, width, height);
            stylePanel(button, 18);
            lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_bg_color(button, lv_color_hex(BG_COLOR_SETTINGS_ACTIVE), LV_STATE_PRESSED);
            lv_obj_set_style_bg_opa(button, LV_OPA_30, LV_STATE_PRESSED);
            if (callback != nullptr)
                lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, data);
            lv_obj_t *label = setLabel(button, text, &lv_font_Inter_18pt_Regular_16, BG_COLOR_WHITE);
            lv_obj_center(label);
            return button;
        }

        typedef enum
        {
            SETTINGS_ACTION_NONE,
            SETTINGS_ACTION_SHIP,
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
        static lv_obj_t *s_bluetooth_info_values[5];
        static lv_obj_t *s_bluetooth_card;
        static lv_obj_t *s_wifi_card;
        static lv_obj_t *s_bluetooth_signal[4];
        static lv_obj_t *s_power_gauge;
        static lv_obj_t *s_action_card;
        static lv_obj_t *s_action_disc;
        static lv_obj_t *s_action_title;
        static lv_obj_t *s_action_detail;
        static lv_obj_t *s_settings_popup_message;
        static lv_obj_t *s_settings_popup_yes;
        static lv_obj_t *s_settings_popup_no;
        static lv_obj_t *s_settings_popup_alt;
        enum class PowerView { None, Monitor, SleepMenu, SleepAction, Shutdown };
        static PowerView s_power_view{PowerView::None};
        static lv_timer_t *s_monitor_timer;
        static lv_obj_t *s_monitor_panel;
        static lv_obj_t *s_monitor_values[kPowerCount];
        static lv_obj_t *s_check_lines[9];
        static lv_obj_t *s_check_names[9];
        static lv_obj_t *s_check_values[9];
        enum class SdRequest { Read, Share, Mount };
        static SdRequest s_sd_next{SdRequest::Read};
        struct SdResult
        {
            settings_sd_info_t info{};
            esp_err_t operation{ESP_OK};
            esp_err_t read{ESP_OK};
        };

        // The worker owns the result until the release/acquire handoff.
        static SdResult s_sd_result;
        static std::atomic<bool> s_sd_done{};
        static bool s_sd_busy{};
        static lv_timer_t *s_sd_timer;
        static lv_obj_t *s_sd_panel, *s_sd_name, *s_sd_space, *s_sd_fill, *s_sd_notice;
        static lv_obj_t *s_sd_values[4];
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
        static constexpr std::size_t kCheckUiCount = 9U;
        static lv_obj_t *settings_wifi_result_button(const char *ssid, lv_coord_t y);
        static void settings_bluetooth_info_refresh(void);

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
            lv_obj_clear_state(s_wifi_toggle, LV_STATE_DISABLED);
            lv_obj_clear_state(s_wifi_scan, LV_STATE_DISABLED);
            lv_obj_clear_state(s_wifi_connect, LV_STATE_DISABLED);
            lv_label_set_text(lv_obj_get_child(s_wifi_toggle, 0),
                              wifi_control_is_enabled() ? "Turn Wi-Fi off" : "Turn Wi-Fi on");
            char status_text[96];
            if (wifi_control_get_status(status_text, sizeof(status_text)) == ESP_OK)
                lv_label_set_text(s_wifi_status, status_text);
            const esp_err_t result = static_cast<esp_err_t>(s_wifi_scan_result.load());
            if (result != ESP_OK)
            {
                lv_label_set_text_fmt(s_wifi_status, "WIFI SCAN FAILED\n%s",
                                      esp_err_to_name(result));
                return;
            }
            lv_label_set_text(s_wifi_status, "SELECT A NETWORK TO CONNECT");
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
                if (details != end && length > 0U && length < sizeof(s_wifi_ssids[0]))
                {
                    memcpy(s_wifi_ssids[s_wifi_ssid_count], line, length);
                    s_wifi_ssids[s_wifi_ssid_count][length] = '\0';
                    settings_wifi_result_button(s_wifi_ssids[s_wifi_ssid_count],
                                                (lv_coord_t)s_wifi_ssid_count * 32);
                    ++s_wifi_ssid_count;
                }
                line = *end == '\n' ? end + 1 : end;
            }
            if (s_wifi_ssid_count == 0U)
                lv_label_set_text(s_wifi_status, "NO NETWORKS FOUND");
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
            lv_obj_clear_flag(s_flow_scroll, LV_OBJ_FLAG_HIDDEN);
            lv_obj_scroll_to_y(s_flow_scroll, 0, LV_ANIM_OFF);
            for (std::uint8_t index = 0; index < kShipUiCount; ++index)
            {
                s_ship_state[index].store(0U);
                s_ship_result[index].store(ESP_OK);
                if (s_ship_steps[index] == NULL)
                    continue;
                lv_label_set_text(s_ship_steps[index], "WAITING");
                lv_label_set_text(s_ship_names[index], settings_ship_step_name(index));
                lv_obj_set_style_text_color(s_ship_steps[index], lv_color_hex(BG_COLOR_WHITE), 0);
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
            // Light sleep keeps the progress rows hidden while the service
            // suspends the device, then displays its result after wakeup.
            s_flow_count = mode == 0U ? 10U : 0U;
            if (mode == 0U)
            {
                lv_obj_clear_flag(s_flow_scroll, LV_OBJ_FLAG_HIDDEN);
                lv_obj_scroll_to_y(s_flow_scroll, 0, LV_ANIM_OFF);
            }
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
                                                lv_color_hex(BG_COLOR_WHITE), 0);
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
                    lv_obj_set_style_text_color(s_ship_steps[step], lv_color_hex(BG_COLOR_WHITE), 0);
                }
                else if (result == ESP_OK)
                {
                    lv_label_set_text(s_ship_steps[step], "COMPLETE");
                    lv_obj_set_style_text_color(s_ship_steps[step], lv_color_hex(TEXT_COLOR_SUCCESS), 0);
                }
                else
                {
                    lv_label_set_text_fmt(s_ship_steps[step], "FAILED: %s", esp_err_to_name(result));
                    lv_obj_set_style_text_color(s_ship_steps[step], lv_color_hex(TEXT_COLOR_ERROR), 0);
                }
            }
            if (s_ship_done.load())
            {
                s_ship_running = false;
                const esp_err_t result = static_cast<esp_err_t>(s_ship_overall_result.load());
                lv_obj_set_height(s_settings_popup_message, 60);
                if (result == ESP_ERR_INVALID_STATE &&
                    s_settings_action == SETTINGS_ACTION_LIGHT_SLEEP)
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
            // Make room for the keyboard while keeping both input fields visible.
            lv_obj_add_flag(s_wifi_card, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_wifi_results, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_wifi_toggle, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_wifi_scan, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_wifi_connect, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_pos(s_wifi_ssid, 24, 72);
            lv_obj_set_pos(s_wifi_password, 24, 128);
            lv_obj_clear_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(s_wifi_keyboard);
            lv_obj_add_state(textarea, LV_STATE_FOCUSED);
            lv_textarea_set_cursor_pos(textarea, LV_TEXTAREA_CURSOR_LAST);
        }

        static void settings_wifi_keyboard_hide()
        {
            if (!s_wifi_keyboard || lv_obj_has_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN))
                return;
            lv_obj_add_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN);
            lv_keyboard_set_textarea(s_wifi_keyboard, NULL);
            if (s_wifi_password != NULL)
                lv_obj_clear_state(s_wifi_password, LV_STATE_FOCUSED);
            if (s_wifi_ssid != NULL)
                lv_obj_clear_state(s_wifi_ssid, LV_STATE_FOCUSED);
            lv_obj_clear_flag(s_wifi_card, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_pos(s_wifi_ssid, 24, 168);
            lv_obj_set_pos(s_wifi_password, 24, 222);
            lv_obj_clear_flag(s_wifi_results, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_wifi_toggle, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_wifi_scan, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_wifi_connect, LV_OBJ_FLAG_HIDDEN);
        }

        static void settings_wifi_keyboard_event_cb(lv_event_t *event)
        {
            const lv_event_code_t code = lv_event_get_code(event);
            if (code != LV_EVENT_READY && code != LV_EVENT_CANCEL)
                return;
            settings_wifi_keyboard_hide();
            if (code == LV_EVENT_READY && s_wifi_status != NULL)
                lv_label_set_text(s_wifi_status, "PASSWORD READY - PRESS CONNECT");
        }

        static void settings_panel_style(lv_obj_t *panel)
        {
            stylePanel(panel);
            lv_obj_set_style_bg_opa(panel, LV_OPA_TRANSP, 0);
        }

        static lv_obj_t *settings_button(lv_obj_t *parent, const char *text,
                                         lv_coord_t x, lv_coord_t y, lv_coord_t width,
                                         lv_coord_t height, lv_event_cb_t callback,
                                         void *user_data, uint32_t color)
        {
            lv_obj_t *button = settings_ui_button(parent, NULL, text, width, height,
                                              callback, user_data);
            lv_obj_set_pos(button, x, y);
            stylePanel(button, 18);
            lv_obj_set_style_bg_color(button, lv_color_hex(BG_COLOR_SETTINGS_ACTIVE), LV_STATE_PRESSED);
            lv_obj_t *label = lv_obj_get_child(button, 0);
            lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
            lv_obj_set_width(label, LV_PCT(100));
            lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);

            return button;
        }

        static lv_obj_t *settings_card_label(lv_obj_t *parent, const char *text,
                                              const lv_font_t *font, int x, int y,
                                              int width, lv_opa_t opacity = LV_OPA_COVER)
        {
            auto *label = page_ui_design_label(parent, text, font, x, y, width, opacity);
            lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
            return label;
        }

        // Subtract an offset circle and antialias the crescent at compile time.
        constexpr auto kMoonAlpha = [] {
            std::array<uint8_t, 24 * 24> pixels{};
            for (int i = 0; i < 24 * 24; ++i)
            {
                int coverage = 0;
                for (int sample = 0; sample < 16; ++sample)
                {
                    const int x = (i % 24 - 12) * 8 + (sample % 4) * 2 + 1;
                    const int y = (i / 24 - 12) * 8 + (sample / 4) * 2 + 1;
                    coverage += x * x + y * y <= 92 * 92 &&
                                (x - 40) * (x - 40) + (y + 40) * (y + 40) > 84 * 84;
                }
                pixels[i] = static_cast<uint8_t>(coverage * 255 / 16);
            }
            return pixels;
        }();

        const lv_image_dsc_t kMoonIcon = [] {
            lv_image_dsc_t image{};
            image.header.magic = LV_IMAGE_HEADER_MAGIC;
            image.header.cf = LV_COLOR_FORMAT_A8;
            image.header.w = image.header.h = image.header.stride = 24;
            image.data_size = kMoonAlpha.size();
            image.data = kMoonAlpha.data();
            return image;
        }();

        static void settings_card_emblem(lv_obj_t *parent, const lv_image_dsc_t *icon,
                                          const char *fallback_glyph,
                                          int x, int y, int size = 80)
        {
            auto *disc = page_ui_design_panel(parent, x, y, size, size, LV_RADIUS_CIRCLE, 26);
            if (icon != nullptr)
            {
                lv_obj_remove_flag(disc, LV_OBJ_FLAG_CLICKABLE);
                auto *image = page_ui_design_image(disc, icon, 0, 0);
                lv_obj_remove_flag(image, LV_OBJ_FLAG_CLICKABLE);
                lv_obj_set_style_image_recolor(image, lv_color_white(), 0);
                lv_obj_center(image);
            }
            else
            {
                auto *glyph = page_ui_label(disc, fallback_glyph,
                                            &lv_font_Inter_18pt_Regular_24, BG_COLOR_WHITE);
                lv_obj_center(glyph);
            }
        }

        static void settings_check_rows_hide(void)
        {
            if (!s_check_scroll)
                return;
            lv_obj_add_flag(s_check_scroll, LV_OBJ_FLAG_HIDDEN);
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
                                                lv_color_hex(passed ? TEXT_COLOR_SUCCESS : TEXT_COLOR_ERROR), 0);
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
            if (s_sd_busy || s_ship_running || s_wifi_scan_running.load())
                return;
            if (s_settings_popup != NULL)
                lv_obj_add_flag(s_settings_popup, LV_OBJ_FLAG_HIDDEN);
            s_power_view = PowerView::None;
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
            settings_wifi_keyboard_hide();
        }

        static void settings_monitor_refresh()
        {
            char text[SETTINGS_POWER_TEXT_SIZE]{};
            const char *values[kPowerCount]{};
            if (settings_control_read_power(text, sizeof(text)) == ESP_OK)
            {
                char *save = nullptr;
                for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(nullptr, "\n", &save))
                {
                    char *value = std::strchr(line, '\t');
                    if (!value)
                        continue;
                    *value++ = '\0';
                    for (size_t i = 0; i < kPowerCount; ++i)
                        if (std::strcmp(line, kPowerKeys[i]) == 0)
                            values[i] = value;
                }
            }

            const bool absent = values[7] && std::strcmp(values[7], "NO") == 0;
            if (absent)
            {
                values[0] = "--";
                values[1] = "NO BATTERY";
            }
            for (size_t i = 0; i < kPowerCount; ++i)
            {
                const char *value = values[i] ? values[i] : (i == 1 ? "UNAVAILABLE" : "--");
                auto *label = s_monitor_values[i];
                if (std::strcmp(lv_label_get_text(label), value) == 0)
                    continue;
                lv_label_set_text(label, value);
                const bool warning = (i >= 9 && !std::strcmp(value, "YES")) || !std::strcmp(value, "ACTIVE");
                lv_obj_set_style_text_color(label, lv_color_hex(warning ? 0xffcf80 : BG_COLOR_WHITE), 0);
            }
            char *end = nullptr;
            const long percent = values[0] ? std::strtol(values[0], &end, 10) : 0;
            const bool valid = end && end != values[0] && !std::strcmp(end, "%") &&
                               percent > 0 && percent <= 100;
            lv_obj_set_width(s_power_gauge, valid ? (66 * percent + 99) / 100 : 0);
        }

        static void settings_monitor_timer_cb(lv_timer_t *timer)
        {
            (void)timer;
            if (s_settings_popup == NULL || lv_obj_has_flag(s_settings_popup, LV_OBJ_FLAG_HIDDEN))
                return;
            settings_monitor_refresh();
        }

        static void sdWorker(void *argument)
        {
            const auto request = static_cast<SdRequest>(reinterpret_cast<uintptr_t>(argument));
            SdResult result{};
            if (request != SdRequest::Read)
                result.operation = settings_control_set_sd_msc_enabled(request == SdRequest::Share);
            result.read = settings_control_read_sd_info(&result.info);
            s_sd_result = result;
            s_sd_done.store(true, std::memory_order_release);
            vTaskDelete(nullptr);
        }

        static void updateStorageRow()
        {
            if (s_sd_busy)
                return;
            const bool shared = settings_control_is_sd_msc_enabled();
            lv_obj_set_state(s_set.usb, LV_STATE_CHECKED, shared);
            const char *detail = shared ? "Sharing over USB" :
                settings_control_is_sd_mounted() ? "Local storage" : "SD card not mounted";
            if (std::strcmp(lv_label_get_text(s_set.usb_detail), detail))
                lv_label_set_text(s_set.usb_detail, detail);
        }

        static void formatSpace(char *out, size_t size, uint64_t bytes)
        {
            const bool gb = bytes >= 1000000000ULL;
            const uint64_t unit = gb ? 1000000000ULL : 1000000ULL;
            const auto tenths = (bytes * 10 + unit / 2) / unit;
            std::snprintf(out, size, "%u.%u %s", unsigned(tenths / 10), unsigned(tenths % 10),
                          gb ? "GB" : "MB");
        }

        static void sdFinished(lv_timer_t *timer)
        {
            if (!s_sd_done.load(std::memory_order_acquire))
                return;
            lv_timer_pause(timer);
            s_sd_busy = false;
            updateStorageRow();
            const auto &info = s_sd_result.info;
            const bool shared = settings_control_is_sd_msc_enabled();
            const bool found = s_sd_result.read == ESP_OK;
            const char *mode = shared ? "USB MSC" : info.mounted ? "Local storage" : "Not mounted";
            lv_label_set_text(s_sd_values[0], mode);
            if (found)
            {
                lv_label_set_text_fmt(s_sd_name, "%s  %s", info.type, info.name);
                char capacity[24];
                formatSpace(capacity, sizeof(capacity), info.capacity_bytes);
                lv_label_set_text(s_sd_values[1], capacity);
                lv_label_set_text_fmt(s_sd_values[2], "%u B", unsigned(info.sector_size));
                lv_label_set_text_fmt(s_sd_values[3], "%u-bit / %u MHz", info.bus_width,
                                      unsigned(info.frequency_khz / 1000));
            }
            else
            {
                lv_label_set_text(s_sd_name, "SD card unavailable");
                for (size_t i = 1; i < 4; ++i)
                    lv_label_set_text(s_sd_values[i], "--");
            }
            if (info.space_valid && !shared)
            {
                const auto used = info.total_bytes - info.free_bytes;
                char used_text[24], free_text[24];
                formatSpace(used_text, sizeof(used_text), used);
                formatSpace(free_text, sizeof(free_text), info.free_bytes);
                lv_label_set_text_fmt(s_sd_space, "%s used    %s free", used_text, free_text);
                lv_obj_set_width(s_sd_fill, static_cast<int>(400 * used / info.total_bytes));
            }
            else
            {
                lv_label_set_text(s_sd_space, shared ? "Local access suspended" : "Space unavailable");
                lv_obj_set_width(s_sd_fill, 0);
            }
            const auto err = s_sd_result.operation;
            if (err == ESP_ERR_INVALID_STATE && (music_audio_is_playing() || music_audio_is_paused()))
                lv_label_set_text(s_sd_notice, "Stop music before sharing the card.");
            else if (err != ESP_OK)
                lv_label_set_text_fmt(s_sd_notice, "Storage error: %s", esp_err_to_name(err));
            else
                lv_label_set_text(s_sd_notice, shared ? "Eject the disk on your computer before switching back."
                    : !found ? "Insert a card, then tap Mount SD card."
                    : info.mounted ? "USB MSC gives the computer exclusive access to the card."
                                   : "Mount the card for local access.");
            s_sd_next = !shared && info.mounted ? SdRequest::Share : SdRequest::Mount;
            lv_label_set_text(lv_obj_get_child(s_sd_msc_toggle, 0),
                              shared ? "Disk ejected  /  Use locally" :
                              info.mounted ? "Enable USB MSC" : "Mount SD card");
            lv_obj_remove_state(s_sd_msc_toggle, LV_STATE_DISABLED);
        }

        static void startStorage(SdRequest request)
        {
            if (s_sd_busy)
                return;
            s_sd_next = request;
            if (!s_sd_timer)
                s_sd_timer = lv_timer_create(sdFinished, 50, nullptr);
            if (!s_sd_timer)
            {
                lv_label_set_text(s_sd_notice, "Not enough memory. Try again.");
                return;
            }
            s_sd_busy = true;
            s_sd_done.store(false);
            lv_obj_add_state(s_sd_msc_toggle, LV_STATE_DISABLED);
            const char *status = request == SdRequest::Read ? "Reading card..." :
                                 request == SdRequest::Share ? "Starting USB MSC..." : "Mounting card...";
            lv_label_set_text(lv_obj_get_child(s_sd_msc_toggle, 0), status);
            lv_label_set_text(s_sd_notice, "");
            lv_timer_resume(s_sd_timer);
            if (xTaskCreate(sdWorker, "settings_sd", 6144,
                            reinterpret_cast<void *>(request), 4, nullptr) != pdPASS)
            {
                s_sd_busy = false;
                lv_timer_pause(s_sd_timer);
                lv_obj_remove_state(s_sd_msc_toggle, LV_STATE_DISABLED);
                lv_label_set_text(s_sd_notice, "Unable to start storage task.");
                lv_label_set_text(lv_obj_get_child(s_sd_msc_toggle, 0), "Retry");
            }
        }

        static void settings_sd_msc_toggle_cb(lv_event_t *)
        {
            if (s_sd_busy)
                return;
            startStorage(s_sd_next);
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
                lv_label_set_text(s_wifi_status,
                                  wifi_control_is_enabled() ? "WIFI: ENABLED" : "WIFI: DISABLED");
                lv_label_set_text(lv_obj_get_child(s_wifi_toggle, 0),
                                  wifi_control_is_enabled() ? "Turn Wi-Fi off" : "Turn Wi-Fi on");
                char status_text[96];
                if (wifi_control_get_status(status_text, sizeof(status_text)) == ESP_OK)
                    lv_label_set_text(s_wifi_status, status_text);
            }
            else
                lv_label_set_text_fmt(s_wifi_status, "WIFI TOGGLE FAILED\n%s",
                                      esp_err_to_name(result));
        }

        static void settings_bluetooth_toggle_cb(lv_event_t *event)
        {
            (void)event;
            const esp_err_t result = bluetooth_control_set_enabled(!bluetooth_control_is_enabled());
            if (result == ESP_OK)
            {
                lv_label_set_text(s_bluetooth_status,
                                  bluetooth_control_is_enabled() ? "BLE: ENABLED" : "BLE: DISABLED");
                lv_label_set_text(lv_obj_get_child(s_bluetooth_toggle, 0),
                                  bluetooth_control_is_enabled() ? "Turn Bluetooth off" : "Turn Bluetooth on");
                char status_text[32];
                if (bluetooth_control_get_status(status_text, sizeof(status_text)) == ESP_OK)
                    lv_label_set_text(s_bluetooth_status, status_text);
                settings_bluetooth_info_refresh();
            }
            else
                lv_label_set_text_fmt(s_bluetooth_status, "BLE TOGGLE FAILED\n%s",
                                      esp_err_to_name(result));
        }

        static void settings_bluetooth_info_refresh(void)
        {
            bluetooth_control_info_t info{};
            if (bluetooth_control_get_info(&info) != ESP_OK)
            {
                const char *fallback[] = {"Device unavailable", "--",
                    bluetooth_control_is_enabled() ? "Not connected" : "Bluetooth is off",
                    "No connected host", "--"};
                for (size_t index = 0; index < 5U; ++index)
                    lv_label_set_text(s_bluetooth_info_values[index], fallback[index]);
                for (auto *bar : s_bluetooth_signal)
                    lv_obj_set_style_bg_opa(bar, LV_OPA_20, 0);
                return;
            }

            char rssi_text[24];
            if (info.rssi_valid)
                std::snprintf(rssi_text, sizeof(rssi_text), "%d dBm", info.rssi_dbm);
            else
                std::snprintf(rssi_text, sizeof(rssi_text), "--");

            const char *values[] = {
                info.advertised_name,
                info.local_address,
                info.connected ? "CONNECTED" : "DISCONNECTED",
                info.host_identifier,
                rssi_text,
            };
            for (size_t index = 0; index < 5U; ++index)
                lv_label_set_text(s_bluetooth_info_values[index], values[index]);
            const int bars = !info.enabled || !info.connected || !info.rssi_valid ? 0
                           : info.rssi_dbm >= -55 ? 4 : info.rssi_dbm >= -67 ? 3
                           : info.rssi_dbm >= -80 ? 2 : 1;
            for (int index = 0; index < 4; ++index)
                lv_obj_set_style_bg_opa(s_bluetooth_signal[index],
                                       index < bars ? LV_OPA_COVER : LV_OPA_20, 0);
            lv_obj_set_style_text_opa(s_bluetooth_info_values[2],
                                     info.enabled && info.connected ? LV_OPA_COVER : LV_OPA_60, 0);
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
                              bluetooth_control_is_enabled() ? "Turn Bluetooth off" : "Turn Bluetooth on");
            settings_bluetooth_info_refresh();
        }

        static void settings_wifi_status_refresh(lv_timer_t *timer)
        {
            (void)timer;
            if (s_settings_popup == NULL ||
                lv_obj_has_flag(s_settings_popup, LV_OBJ_FLAG_HIDDEN) ||
                lv_obj_has_flag(s_wifi_status, LV_OBJ_FLAG_HIDDEN))
                return;
            if (s_wifi_scan_running.load())
            {
                lv_label_set_text(s_wifi_status, "SCANNING...");
                return;
            }
            char status_text[96];
            if (wifi_control_get_status(status_text, sizeof(status_text)) == ESP_OK)
                lv_label_set_text(s_wifi_status, status_text);
        }

        static void settings_wifi_result_cb(lv_event_t *event);

        static lv_obj_t *settings_wifi_result_button(const char *ssid, lv_coord_t y)
        {
            lv_obj_t *row = settings_ui_button(s_wifi_results, NULL, ssid, kPopupContentWidth, 30,
                                           settings_wifi_result_cb,
                                           s_wifi_ssids[s_wifi_ssid_count]);
            lv_obj_set_pos(row, 0, y);
            return row;
        }

        static void settings_wifi_scan_cb(lv_event_t *event)
        {
            (void)event;
            if (s_wifi_scan_running.exchange(true))
                return;
            lv_label_set_text(s_wifi_status, "SCANNING WIFI...");
            lv_obj_add_flag(s_wifi_results, LV_OBJ_FLAG_HIDDEN);
            s_wifi_scan_done.store(false);
            s_wifi_scan_result.store(ESP_ERR_NOT_FINISHED);
            if (xTaskCreate(settings_wifi_scan_worker, "wifi_scan", 4096, NULL, 5, NULL) != pdPASS)
            {
                s_wifi_scan_running.store(false);
                lv_label_set_text(s_wifi_status, "WIFI SCAN FAILED\nNO TASK MEMORY");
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
            lv_label_set_text(s_wifi_status, "ENTER PASSWORD TO CONNECT");
        }

        static void settings_wifi_connect_cb(lv_event_t *event)
        {
            (void)event;
            const esp_err_t result = wifi_control_connect(
                lv_textarea_get_text(s_wifi_ssid), lv_textarea_get_text(s_wifi_password));
            if (result == ESP_OK)
                lv_label_set_text(s_wifi_status, "WIFI CONNECTING...");
            else
                lv_label_set_text_fmt(s_wifi_status, "WIFI CONNECT FAILED\n%s",
                                      esp_err_to_name(result));
        }

        static void settings_popup_yes_cb(lv_event_t *event)
        {
            if (s_ship_running || lv_obj_has_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN))
                return;
            if (s_settings_action == SETTINGS_ACTION_NONE)
            {
                settings_popup_close_cb(event);
                return;
            }
            if (!s_ship_refresh_timer)
            {
                lv_label_set_text(s_settings_popup_message, "Unable to start power action");
                return;
            }

            lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_pos(s_settings_popup_alt, 24, kPopupActionY);
            lv_obj_set_size(s_settings_popup_alt, kPopupContentWidth, 48);
            lv_obj_clear_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_height(s_settings_popup_message, 48);
            if (s_settings_action == SETTINGS_ACTION_SHIP)
            {
                lv_label_set_text(s_settings_popup_message, "SHUTDOWN IN PROGRESS");
                settings_ship_start();
            }
            else
            {
                const bool light = s_settings_action == SETTINGS_ACTION_LIGHT_SLEEP;
                lv_label_set_text(s_settings_popup_message, light ? "LIGHT SLEEP IN PROGRESS"
                                                                 : "DEEP SLEEP IN PROGRESS");
                settings_sleep_start(s_settings_action);
            }
        }

        static void settings_popup_create(lv_obj_t *root);
        static void settings_create_wifi();
        static void settings_create_bluetooth();
        static void settings_create_monitor();
        static void settings_create_check();
        static void settings_create_action();

        static void settings_popup_show(const char *title, const char *body,
                                        settings_action_t action, bool confirm)
        {
            if (!s_settings_popup)
                settings_popup_create(s_set.root);
            s_power_view = PowerView::None;
            if (s_monitor_timer != nullptr)
            {
                lv_timer_del(s_monitor_timer);
                s_monitor_timer = nullptr;
            }
            // The header owns both navigation buttons and survives section changes.
            auto *header = lv_obj_get_parent(s_settings_popup_title);
            const auto count = lv_obj_get_child_count(s_settings_popup_body);
            for (uint32_t i = 0; i < count; ++i)
            {
                auto *child = lv_obj_get_child(s_settings_popup_body, i);
                if (child != header)
                    lv_obj_add_flag(child, LV_OBJ_FLAG_HIDDEN);
            }
            s_settings_action = action;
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
            lv_obj_set_style_text_line_space(s_settings_popup_message, 0, 0);
            lv_obj_set_style_text_font(s_settings_popup_message, &lv_font_Inter_18pt_Thin_16, 0);
            lv_obj_set_style_text_color(s_settings_popup_message, lv_color_hex(BG_COLOR_WHITE), 0);
            for (size_t index = 0; s_flow_scroll && index < kFlowUiCapacity; ++index)
            {
                lv_obj_add_flag(s_ship_names[index], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_ship_steps[index], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_ship_lines[index], LV_OBJ_FLAG_HIDDEN);
            }
            lv_obj_t *yes = s_settings_popup_yes;
            lv_obj_t *no = s_settings_popup_no;
            lv_obj_set_pos(yes, confirm ? 252 : 24, kPopupActionY);
            lv_obj_set_pos(no, confirm ? 24 : 252, kPopupActionY);
            lv_label_set_text(lv_obj_get_child(yes, 0), confirm ? "Confirm" : "OK");
            lv_label_set_text(lv_obj_get_child(no, 0), confirm ? "Cancel" : "CLOSE");
            lv_obj_clear_flag(yes, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(no, LV_OBJ_FLAG_HIDDEN);
        }

        static void settings_connection_open(const char *kind)
        {
            if (kind == NULL || kind[0] != 'W')
            {
                settings_popup_show("BLUETOOTH LINK", "BLE READY", SETTINGS_ACTION_NONE, false);
                if (!s_bluetooth_card)
                    settings_create_bluetooth();
                lv_obj_clear_flag(s_bluetooth_status, LV_OBJ_FLAG_HIDDEN);
                lv_label_set_text(s_bluetooth_status, "STATUS UNAVAILABLE");
                char bluetooth_status_text[32];
                if (bluetooth_control_get_status(bluetooth_status_text,
                                                  sizeof(bluetooth_status_text)) == ESP_OK)
                {
                    lv_label_set_text(s_bluetooth_status, bluetooth_status_text);
                    lv_obj_clear_flag(s_bluetooth_status, LV_OBJ_FLAG_HIDDEN);
                }
                settings_bluetooth_info_refresh();
                lv_obj_clear_flag(s_bluetooth_card, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_settings_popup_message, LV_OBJ_FLAG_HIDDEN);
                lv_obj_clear_flag(s_bluetooth_toggle, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
                lv_obj_set_pos(s_bluetooth_toggle, 24, kPopupActionY);
                lv_obj_set_size(s_bluetooth_toggle, kPopupContentWidth, 48);
                lv_label_set_text(lv_obj_get_child(s_bluetooth_toggle, 0),
                                  bluetooth_control_is_enabled() ? "Turn Bluetooth off" : "Turn Bluetooth on");
                if (s_bluetooth_status_timer != NULL)
                    lv_timer_resume(s_bluetooth_status_timer);
                return;
            }
            settings_popup_show("WIFI LINK", "WIFI READY", SETTINGS_ACTION_NONE, false);
            if (!s_wifi_card)
                settings_create_wifi();
            lv_obj_clear_flag(s_wifi_card, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_wifi_status, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(s_wifi_status, "STATUS UNAVAILABLE");
            if (s_wifi_status_timer != NULL)
                lv_timer_resume(s_wifi_status_timer);
            char wifi_status_text[96];
            if (wifi_control_get_status(wifi_status_text, sizeof(wifi_status_text)) == ESP_OK)
            {
                lv_label_set_text(s_wifi_status, wifi_status_text);
                lv_obj_clear_flag(s_wifi_status, LV_OBJ_FLAG_HIDDEN);
                if (s_wifi_status_timer != NULL)
                    lv_timer_resume(s_wifi_status_timer);
            }
            lv_obj_add_flag(s_settings_popup_message, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_wifi_toggle, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_wifi_scan, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_wifi_connect, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_wifi_ssid, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_wifi_password, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_wifi_results, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clean(s_wifi_results);
            settings_card_label(s_wifi_results, "NEARBY NETWORKS", &lv_font_Inter_18pt_Regular_16,
                                12, 4, 408, 180);
            settings_card_label(s_wifi_results, "Scan to find a network", &lv_font_Inter_18pt_Thin_16,
                                12, 32, 408, 204);
            lv_obj_add_flag(s_wifi_close, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_pos(s_wifi_ssid, 24, 168);
            lv_obj_set_pos(s_wifi_password, 24, 222);
            lv_obj_set_pos(s_wifi_results, 24, 278);
            lv_obj_set_size(s_wifi_results, kPopupContentWidth, 72);
            lv_obj_set_pos(s_wifi_scan, 24, 360);
            lv_obj_set_pos(s_wifi_connect, 192, 360);
            lv_obj_set_pos(s_wifi_toggle, 24, kPopupActionY);
            lv_obj_set_size(s_wifi_scan, 156, 48);
            lv_obj_set_size(s_wifi_connect, 264, 48);
            lv_obj_set_size(s_wifi_toggle, kPopupContentWidth, 48);
            lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
            lv_label_set_text(lv_obj_get_child(s_wifi_toggle, 0),
                              wifi_control_is_enabled() ? "Turn Wi-Fi off" : "Turn Wi-Fi on");
        }

        static void settings_monitor_cb(lv_event_t *event)
        {
            (void)event;
            settings_popup_show("Power / AXP517", "", SETTINGS_ACTION_NONE, false);
            if (!s_monitor_panel)
                settings_create_monitor();
            lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup_message, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_monitor_panel, LV_OBJ_FLAG_HIDDEN);
            settings_monitor_refresh();
            s_monitor_timer = lv_timer_create(settings_monitor_timer_cb, 1000, NULL);
        }

        static void settings_system_open(settings_action_t action)
        {
            if (action == SETTINGS_ACTION_CHECK)
            {
                char check_text[768];
                const esp_err_t result = settings_control_run_check(check_text, sizeof(check_text));
                if (result != ESP_OK)
                {
                    std::snprintf(check_text, sizeof(check_text),
                                  "CHECK FAILED\n%s", esp_err_to_name(result));
                }
                settings_popup_show("About", check_text, SETTINGS_ACTION_NONE, false);
                if (result == ESP_OK && !s_check_scroll)
                    settings_create_check();
                if (result == ESP_OK && settings_check_rows_show(check_text))
                {
                    lv_label_set_text(s_settings_popup_message,
                                      "T-PANEL-P4 ROUND  |  HARDWARE CHECK");
                    lv_obj_set_height(s_settings_popup_message, 28);
                    lv_obj_clear_flag(s_check_scroll, LV_OBJ_FLAG_HIDDEN);
                    lv_obj_scroll_to_y(s_check_scroll, 0, LV_ANIM_OFF);
                    lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
                    lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
                    lv_obj_add_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
                }
                else if (result != ESP_OK)
                {
                    lv_obj_set_style_text_color(s_settings_popup_message,
                                                lv_color_hex(TEXT_COLOR_ERROR), 0);
                }
                return;
            }
            const bool ship = action == SETTINGS_ACTION_SHIP;
            const bool light = action == SETTINGS_ACTION_LIGHT_SLEEP;
            if (!ship && !light && action != SETTINGS_ACTION_DEEP_SLEEP)
                return;
            const char *wake = ship ? "To turn it back on, hold the POWER button for 2 seconds."
                               : light ? "Press the IO36 button to wake the device."
                                       : "Restart the device to wake it from deep sleep.";
            settings_popup_show(ship ? "Ship mode" : light ? "Light sleep" : "Deep sleep",
                                wake, action, true);
            if (!s_action_card)
                settings_create_action();
            lv_obj_clear_flag(s_action_card, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_flag(s_action_disc, LV_OBJ_FLAG_HIDDEN, !ship);
            const int inset = ship ? 116 : 24;
            for (auto *label : {s_action_title, s_action_detail})
            {
                lv_obj_set_x(label, inset);
                lv_obj_set_width(label, kPopupContentWidth - inset - 20);
            }
            lv_label_set_text(s_action_title, ship ? "Enter ship mode?" : light ? "Enter light sleep?"
                                                                            : "Enter deep sleep?");
            lv_label_set_text(s_action_detail, ship ? "The device will power off."
                              : light ? "The current session will pause." : "The current session will end.");
            lv_obj_set_pos(s_settings_popup_message, 24, 222);
            lv_obj_set_height(s_settings_popup_message, 156);
            lv_obj_set_style_text_line_space(s_settings_popup_message, 4, 0);
            lv_obj_set_style_text_font(s_settings_popup_message, &lv_font_Inter_18pt_Regular_20, 0);
            lv_label_set_text(lv_obj_get_child(s_settings_popup_yes, 0), ship ? "Enter ship mode" : "Sleep now");
            if (settings_control_is_sd_msc_enabled())
            {
                lv_label_set_text_fmt(s_settings_popup_message, "%s\n\nEject the disk on your computer first.", wake);
            }
        }


        static void settings_system_cb(lv_event_t *event)
        {
            settings_system_open(static_cast<settings_action_t>(
                reinterpret_cast<uintptr_t>(lv_event_get_user_data(event))));
        }

        static void settings_connection_cb(lv_event_t *event)
        {
            settings_connection_open(static_cast<const char *>(lv_event_get_user_data(event)));
        }

        static void settings_sleep_option_cb(lv_event_t *event)
        {
            if (s_ship_running) return;
            settings_system_open(static_cast<settings_action_t>(
                reinterpret_cast<uintptr_t>(lv_event_get_user_data(event))));
            s_power_view = PowerView::SleepAction;
        }

        static void settings_sleep_menu_show()
        {
            settings_popup_show("Sleep", "", SETTINGS_ACTION_NONE, false);
            s_power_view = PowerView::SleepMenu;
            lv_obj_add_flag(s_settings_popup_message, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
            if (s_settings_menu)
            {
                lv_obj_clear_flag(s_settings_menu, LV_OBJ_FLAG_HIDDEN);
                return;
            }
            constexpr int cardHeight = 180;
            constexpr int gap = 16;
            constexpr int inset = 24;
            constexpr int width = kPopupContentWidth - 2 * inset;
            s_settings_menu = page_ui_design_panel(s_settings_popup_body, 24, 80, kPopupContentWidth,
                                                    2 * cardHeight + gap, 0, LV_OPA_TRANSP);
            const auto addMode = [](int y, settings_action_t action, const char *name,
                                    const char *detail, const char *wake)
            {
                auto *row = page_ui_design_panel(s_settings_menu, 0, y, kPopupContentWidth, cardHeight);
                lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
                lv_obj_set_style_bg_opa(row, 51, LV_STATE_PRESSED);
                lv_obj_add_event_cb(row, settings_sleep_option_cb,
                                    LV_EVENT_CLICKED, reinterpret_cast<void *>(action));
                settings_card_label(row, name, &lv_font_Inter_18pt_ExtraBold_24, inset, 22, width);
                settings_card_label(row, detail, &lv_font_Inter_18pt_Regular_20, inset, 64, width, 210);
                auto *line = page_ui_design_panel(row, inset, 108, width, 1, 0, 52);
                lv_obj_remove_flag(line, LV_OBJ_FLAG_CLICKABLE);
                settings_card_label(row, "Wake up", &lv_font_Inter_18pt_Regular_16, inset, 135, 100, 200);
                auto *value = settings_card_label(row, wake, &lv_font_Inter_18pt_Regular_20,
                                                  inset + 100, 132, width - 100);
                lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
                lv_obj_set_style_text_color(value, lv_color_hex(BG_COLOR_MINT), 0);
            };
            addMode(0, SETTINGS_ACTION_LIGHT_SLEEP, "Light sleep",
                    "Your current session is paused.", "Press IO36");
            addMode(cardHeight + gap, SETTINGS_ACTION_DEEP_SLEEP, "Deep sleep",
                    "Your current session ends.", "Restart the device");
        }

        static void settings_popup_back_cb(lv_event_t *)
        {
            if (s_sd_busy || s_ship_running || s_wifi_scan_running.load()) return;
            if (s_wifi_keyboard && !lv_obj_has_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN))
                settings_wifi_keyboard_hide();
            else if (s_power_view == PowerView::SleepAction)
                settings_sleep_menu_show();
            else
                settings_popup_close_cb(nullptr);
        }

        static void settings_popup_create(lv_obj_t *root)
        {
            s_settings_popup = page_ui_card_overlay(root, "", kPopupSize, kPopupSize,
                                                     settings_popup_back_cb, settings_popup_close_cb,
                                                     &s_settings_popup_body, &s_settings_popup_title);
            s_settings_popup_message = page_ui_label(s_settings_popup_body, "", &lv_font_Inter_18pt_Thin_16, BG_COLOR_WHITE);
            lv_obj_set_pos(s_settings_popup_message, 24, 72);
            lv_obj_set_width(s_settings_popup_message, kPopupContentWidth);
            lv_obj_set_height(s_settings_popup_message, 250);
            lv_obj_set_style_text_line_space(s_settings_popup_message, 0, 0);
            lv_label_set_long_mode(s_settings_popup_message, LV_LABEL_LONG_MODE_WRAP);
            s_settings_popup_yes = settings_button(s_settings_popup_body, "YES", 24, 350, 204, 48,
                                                   settings_popup_yes_cb, NULL, TEXT_COLOR_SUCCESS);
            s_settings_popup_no = settings_button(s_settings_popup_body, "NO", 252, 350, 204, 48,
                                                  settings_popup_close_cb, NULL, TEXT_COLOR_ERROR);
            s_settings_popup_alt = settings_button(s_settings_popup_body, "CLOSE", 252, 350, 204, 48,
                                                   settings_popup_close_cb, NULL, TEXT_COLOR_ERROR);
            lv_obj_add_flag(s_settings_popup_alt, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup, LV_OBJ_FLAG_HIDDEN);
        }

        static void settings_create_wifi()
        {
            s_wifi_card = page_ui_design_panel(s_settings_popup_body, 24, 76, kPopupContentWidth, 80);
            settings_card_emblem(s_wifi_card, nullptr, LV_SYMBOL_WIFI, 12, 8, 64);
            settings_card_label(s_wifi_card, "Wireless network", &lv_font_Inter_18pt_ExtraBold_24, 92, 12, 324);
            s_wifi_status = settings_card_label(s_wifi_card, "WIFI OFF",
                                                &lv_font_Inter_18pt_Thin_16, 92, 46, 324, 204);
            lv_obj_set_height(s_wifi_status, 30);
            lv_label_set_long_mode(s_wifi_status, LV_LABEL_LONG_MODE_WRAP);
            lv_obj_add_flag(s_wifi_status, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_wifi_card, LV_OBJ_FLAG_HIDDEN);
            s_wifi_status_timer = lv_timer_create(settings_wifi_status_refresh, 1000, NULL);
            lv_timer_pause(s_wifi_status_timer);
            s_wifi_toggle = settings_button(s_settings_popup_body, "Turn Wi-Fi on", 24, kPopupActionY, kPopupContentWidth, 48,
                                            settings_wifi_toggle_cb, NULL, BG_COLOR_WHITE);
            s_wifi_scan = settings_button(s_settings_popup_body, "SCAN", 24, 306, kPopupContentWidth, 48,
                                          settings_wifi_scan_cb, NULL, BG_COLOR_WHITE);
            s_wifi_connect = settings_button(s_settings_popup_body, "CONNECT", 24, 360, kPopupContentWidth, 48,
                                             settings_wifi_connect_cb, NULL, BG_COLOR_WHITE);
            lv_obj_set_style_bg_opa(s_wifi_connect, LV_OPA_COVER, 0);
            lv_obj_set_style_text_color(lv_obj_get_child(s_wifi_connect, 0), lv_color_hex(UI_COLOR_NAVY), 0);
            lv_obj_set_style_bg_color(s_wifi_connect, lv_color_hex(BG_COLOR_CONNECT_PRESSED), LV_STATE_PRESSED);
            lv_obj_set_style_bg_opa(s_wifi_scan, LV_OPA_10, 0);
            lv_obj_set_style_bg_opa(s_wifi_toggle, LV_OPA_10, 0);
            s_wifi_close = settings_button(s_settings_popup_body, "CLOSE", 288, kPopupActionY, 168, 48,
                                           settings_popup_close_cb, NULL, TEXT_COLOR_ERROR);
            lv_obj_add_flag(s_wifi_close, LV_OBJ_FLAG_HIDDEN);
            s_wifi_ssid = lv_textarea_create(s_settings_popup_body);
            lv_obj_set_size(s_wifi_ssid, kPopupContentWidth, 48);
            lv_obj_set_pos(s_wifi_ssid, 24, 72);
            lv_textarea_set_placeholder_text(s_wifi_ssid, "SSID");
            lv_textarea_set_one_line(s_wifi_ssid, true);
            lv_textarea_set_max_length(s_wifi_ssid, 32);
            lv_obj_set_style_text_font(s_wifi_ssid, &lv_font_Inter_18pt_Regular_16, 0);
            lv_obj_set_style_text_color(s_wifi_ssid, lv_color_hex(BG_COLOR_WHITE), 0);
            lv_obj_set_style_border_width(s_wifi_ssid, 0, 0);
            lv_obj_set_style_shadow_width(s_wifi_ssid, 0, LV_PART_MAIN);
            lv_obj_set_style_bg_color(s_wifi_ssid, lv_color_hex(BG_COLOR_BOTTOM), 0);
            lv_obj_set_style_bg_opa(s_wifi_ssid, LV_OPA_10, 0);
            lv_obj_clear_flag(s_wifi_ssid, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_HIDDEN |
                                                                      LV_OBJ_FLAG_SCROLLABLE));
            lv_obj_add_flag(s_wifi_ssid, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(s_wifi_ssid, settings_wifi_input_cb, LV_EVENT_CLICKED, NULL);
            lv_obj_add_event_cb(s_wifi_ssid, settings_wifi_input_cb, LV_EVENT_PRESSED, NULL);
            lv_obj_add_event_cb(s_wifi_ssid, settings_wifi_input_cb, LV_EVENT_RELEASED, NULL);
            lv_obj_add_event_cb(s_wifi_ssid, settings_wifi_input_cb, LV_EVENT_FOCUSED, NULL);
            s_wifi_password = lv_textarea_create(s_settings_popup_body);
            lv_obj_set_size(s_wifi_password, kPopupContentWidth, 48);
            lv_obj_set_pos(s_wifi_password, 24, 128);
            lv_textarea_set_placeholder_text(s_wifi_password, "PASSWORD");
            lv_textarea_set_one_line(s_wifi_password, true);
            lv_textarea_set_max_length(s_wifi_password, 64);
            lv_textarea_set_password_mode(s_wifi_password, true);
            lv_obj_set_style_text_font(s_wifi_password, &lv_font_Inter_18pt_Regular_16, 0);
            lv_obj_set_style_text_color(s_wifi_password, lv_color_hex(BG_COLOR_WHITE), 0);
            lv_obj_set_style_border_width(s_wifi_password, 0, 0);
            lv_obj_set_style_shadow_width(s_wifi_password, 0, LV_PART_MAIN);
            lv_obj_set_style_bg_color(s_wifi_password, lv_color_hex(BG_COLOR_BOTTOM), 0);
            lv_obj_set_style_bg_opa(s_wifi_password, LV_OPA_10, 0);
            lv_obj_clear_flag(s_wifi_password, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_HIDDEN |
                                                                          LV_OBJ_FLAG_SCROLLABLE));
            lv_obj_add_flag(s_wifi_password, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(s_wifi_password, settings_wifi_input_cb, LV_EVENT_CLICKED, NULL);
            lv_obj_add_event_cb(s_wifi_password, settings_wifi_input_cb, LV_EVENT_PRESSED, NULL);
            lv_obj_add_event_cb(s_wifi_password, settings_wifi_input_cb, LV_EVENT_RELEASED, NULL);
            lv_obj_add_event_cb(s_wifi_password, settings_wifi_input_cb, LV_EVENT_FOCUSED, NULL);
            for (auto *field : {s_wifi_ssid, s_wifi_password})
            {
                lv_obj_set_style_radius(field, 14, 0);
                lv_obj_set_style_text_font(field, &lv_font_Inter_18pt_Regular_16, 0);
                lv_obj_set_style_text_font(field, &lv_font_Inter_18pt_Thin_16, LV_PART_TEXTAREA_PLACEHOLDER);
                lv_obj_set_style_text_color(field, lv_color_hex(BG_COLOR_WHITE), LV_PART_TEXTAREA_PLACEHOLDER);
                lv_obj_set_style_text_opa(field, LV_OPA_80, LV_PART_TEXTAREA_PLACEHOLDER);
            }
            s_wifi_results = lv_obj_create(s_settings_popup_body);
            s_wifi_scan_timer = lv_timer_create(settings_wifi_scan_refresh, 100, NULL);
            lv_timer_pause(s_wifi_scan_timer);
            /* Results scroll between the credentials and fixed connection actions. */
            lv_obj_set_size(s_wifi_results, kPopupContentWidth, 72);
            lv_obj_set_pos(s_wifi_results, 24, 278);
            lv_obj_set_style_bg_color(s_wifi_results, lv_color_hex(BG_COLOR_BOTTOM), 0);
            lv_obj_set_style_bg_opa(s_wifi_results, LV_OPA_TRANSP, 0);
            lv_obj_set_style_border_width(s_wifi_results, 0, 0);
            lv_obj_set_style_shadow_width(s_wifi_results, 0, LV_PART_MAIN);
            lv_obj_set_style_pad_all(s_wifi_results, 0, 0);
            lv_obj_set_style_radius(s_wifi_results, 0, 0);
            lv_obj_add_flag(s_wifi_results, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_scroll_dir(s_wifi_results, LV_DIR_VER);
            lv_obj_set_scrollbar_mode(s_wifi_results, LV_SCROLLBAR_MODE_OFF);
            lv_obj_add_flag(s_wifi_results, LV_OBJ_FLAG_HIDDEN);
            s_wifi_keyboard = lv_keyboard_create(s_settings_popup);
            lv_obj_add_flag(s_wifi_keyboard, LV_OBJ_FLAG_FLOATING);
            lv_obj_remove_flag(s_wifi_keyboard, LV_OBJ_FLAG_SCROLL_CHAIN);
            const lv_style_selector_t keyboard_pressed = static_cast<lv_style_selector_t>(
                static_cast<uint32_t>(LV_PART_ITEMS) |
                static_cast<uint32_t>(LV_STATE_PRESSED));
            lv_obj_set_size(s_wifi_keyboard, 560, 220);
            // Keep every key within the circular display, below the credential fields.
            lv_obj_align(s_wifi_keyboard, LV_ALIGN_CENTER, 0, 90);
            lv_obj_set_style_bg_color(s_wifi_keyboard, lv_color_hex(BG_COLOR_CARD_GRADIENT), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(s_wifi_keyboard, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_bg_color(s_wifi_keyboard, lv_color_hex(BG_COLOR_BOTTOM), LV_PART_ITEMS);
            lv_obj_set_style_bg_opa(s_wifi_keyboard, LV_OPA_40,
                                    keyboard_pressed);
            lv_obj_set_style_text_color(s_wifi_keyboard, lv_color_hex(BG_COLOR_WHITE), LV_PART_ITEMS);
            lv_obj_set_style_text_font(s_wifi_keyboard, &lv_font_Inter_18pt_Regular_16, LV_PART_ITEMS);
            lv_obj_set_style_border_width(s_wifi_keyboard, 0, LV_PART_ITEMS);
            lv_obj_set_style_radius(s_wifi_keyboard, 0, LV_PART_ITEMS);
            lv_obj_add_event_cb(s_wifi_keyboard, settings_wifi_keyboard_event_cb, LV_EVENT_READY, NULL);
            lv_obj_add_event_cb(s_wifi_keyboard, settings_wifi_keyboard_event_cb, LV_EVENT_CANCEL, NULL);
            lv_obj_add_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN);
        }

        static void settings_create_bluetooth()
        {
            s_bluetooth_card = page_ui_design_panel(s_settings_popup_body, 24, 76,
                                                    kPopupContentWidth, 322, 0, LV_OPA_TRANSP);
            auto *device = page_ui_design_panel(s_bluetooth_card, 0, 0, kPopupContentWidth, 148);
            settings_card_emblem(device, nullptr, LV_SYMBOL_BLUETOOTH, 20, 32, 84);
            s_bluetooth_status = settings_card_label(device, "BLE OFF",
                                                     &lv_font_Inter_18pt_Thin_16, 128, 20, 284, 204);
            lv_obj_set_height(s_bluetooth_status, 20);
            lv_obj_add_flag(s_bluetooth_status, LV_OBJ_FLAG_HIDDEN);
            s_bluetooth_info_values[0] = settings_card_label(device, "Unavailable",
                &lv_font_Inter_18pt_ExtraBold_24, 128, 48, 284);
            lv_obj_set_height(s_bluetooth_info_values[0], 56);
            lv_label_set_long_mode(s_bluetooth_info_values[0], LV_LABEL_LONG_MODE_WRAP);
            s_bluetooth_info_values[2] = settings_card_label(device, "DISCONNECTED",
                &lv_font_Inter_18pt_Thin_16, 128, 112, 284, 204);
            auto *address = page_ui_design_panel(s_bluetooth_card, 0, 160, 208, 80);
            settings_card_label(address, "DEVICE ADDRESS", &lv_font_Inter_18pt_Thin_16, 16, 12, 176, 180);
            s_bluetooth_info_values[1] = settings_card_label(address, "--",
                &lv_font_Inter_18pt_Regular_16, 16, 43, 176);
            lv_label_set_long_mode(s_bluetooth_info_values[1], LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
            auto *signal = page_ui_design_panel(s_bluetooth_card, 224, 160, 208, 80);
            settings_card_label(signal, "SIGNAL", &lv_font_Inter_18pt_Thin_16, 16, 12, 110, 180);
            s_bluetooth_info_values[4] = settings_card_label(signal, "--",
                &lv_font_Inter_18pt_Regular_24, 16, 39, 136);
            for (int index = 0; index < 4; ++index)
                s_bluetooth_signal[index] = page_ui_design_panel(signal, 154 + index * 9,
                    62 - (index + 1) * 7, 5, (index + 1) * 7, 2, LV_OPA_20);
            settings_card_label(s_bluetooth_card, "CONNECTED HOST", &lv_font_Inter_18pt_Thin_16,
                                16, 260, 400, 180);
            s_bluetooth_info_values[3] = settings_card_label(s_bluetooth_card, "--",
                &lv_font_Inter_18pt_Regular_16, 16, 286, 400);
            lv_label_set_long_mode(s_bluetooth_info_values[3], LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
            lv_obj_add_flag(s_bluetooth_card, LV_OBJ_FLAG_HIDDEN);
            s_bluetooth_status_timer = lv_timer_create(settings_bluetooth_status_refresh, 1000, NULL);
            lv_timer_pause(s_bluetooth_status_timer);
            s_bluetooth_toggle = settings_button(s_settings_popup_body, "Turn Bluetooth on", 24, kPopupActionY, kPopupContentWidth, 48,
                                                 settings_bluetooth_toggle_cb, NULL, TEXT_COLOR_ERROR);
            lv_obj_add_flag(s_bluetooth_toggle, LV_OBJ_FLAG_HIDDEN);
            lv_obj_set_style_bg_opa(s_bluetooth_toggle, LV_OPA_20, 0);
            lv_obj_set_style_text_color(lv_obj_get_child(s_bluetooth_toggle, 0), lv_color_hex(BG_COLOR_WHITE), 0);
        }

        static void settings_create_monitor()
        {
            auto *panel = page_ui_design_panel(s_settings_popup_body, 24, 72, kPopupContentWidth,
                                               388, 0, LV_OPA_TRANSP);
            s_monitor_panel = panel;
            auto *battery = page_ui_design_panel(panel, 8, 21, 80, 40, 8, 22);
            lv_obj_set_style_border_width(battery, 2, 0);
            lv_obj_set_style_border_color(battery, lv_color_white(), 0);
            page_ui_design_panel(panel, 90, 34, 5, 14, 2, LV_OPA_COVER);
            s_power_gauge = page_ui_design_panel(battery, 5, 5, 0, 26, 3, LV_OPA_COVER);
            lv_obj_set_style_bg_color(s_power_gauge, lv_color_hex(TEXT_COLOR_SUCCESS), 0);
            s_monitor_values[0] = settings_card_label(panel, "--", &lv_font_Inter_18pt_ExtraBold_36,
                                                      114, 17, 138);
            s_monitor_values[1] = settings_card_label(panel, "--", &lv_font_Inter_18pt_Regular_20,
                                                      242, 28, 186);
            lv_obj_set_style_text_align(s_monitor_values[1], LV_TEXT_ALIGN_RIGHT, 0);

            auto *band = page_ui_design_panel(panel, 0, 82, kPopupContentWidth, 78, 16, 28);
            const char *metrics[] = {"Voltage", "Current", "Power", "VBUS"};
            for (int i = 0; i < 4; ++i)
            {
                auto *name = settings_card_label(band, metrics[i], &lv_font_Inter_18pt_Regular_16,
                                                 i * 108, 10, 108, 190);
                auto *value = settings_card_label(band, "--", &lv_font_Inter_18pt_Regular_20,
                                                  i * 108, 38, 108);
                lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, 0);
                lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_CENTER, 0);
                s_monitor_values[i + 2] = value;
            }
            const char *labels[] = {"Charge stage", "Battery present", "VBUS present",
                                    "Thermal limit", "Input limit", "Fault"};
            for (int i = 0; i < 6; ++i)
            {
                const int y = 178 + i * 36;
                settings_card_label(panel, labels[i], &lv_font_Inter_18pt_Regular_16, 6, y, 168, 202);
                auto *value = settings_card_label(panel, "--", &lv_font_Inter_18pt_Regular_16,
                                                  174, y, 252);
                lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
                s_monitor_values[i + 6] = value;
                if (i < 5)
                    page_ui_design_panel(panel, 6, y + 28, 420, 1, 0, 40);
            }
        }

        static void settings_create_check()
        {
            s_check_scroll = lv_obj_create(s_settings_popup_body);
            lv_obj_set_pos(s_check_scroll, 24, 112);
            lv_obj_set_size(s_check_scroll, kPopupContentWidth, 288);
            settings_panel_style(s_check_scroll);
            lv_obj_add_flag(s_check_scroll, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_remove_flag(s_check_scroll, LV_OBJ_FLAG_SCROLL_CHAIN);
            lv_obj_set_scroll_dir(s_check_scroll, LV_DIR_VER);
            lv_obj_set_scrollbar_mode(s_check_scroll, LV_SCROLLBAR_MODE_OFF);
            lv_obj_add_flag(s_check_scroll, LV_OBJ_FLAG_HIDDEN);
            static lv_point_precise_t check_separator_points[] = {{0, 0}, {kPopupContentWidth, 0}};
            for (std::size_t index = 0; index < kCheckUiCount; ++index)
            {
                const lv_coord_t row_y = static_cast<lv_coord_t>(index) * 40;
                s_check_names[index] = lv_label_create(s_check_scroll);
                lv_obj_set_pos(s_check_names[index], 0, row_y);
                lv_obj_set_size(s_check_names[index], 128, 32);
                lv_obj_set_style_text_font(s_check_names[index], &lv_font_Inter_18pt_Regular_16, 0);
                lv_obj_set_style_text_color(s_check_names[index], lv_color_hex(BG_COLOR_WHITE), 0);
                lv_obj_set_style_text_align(s_check_names[index], LV_TEXT_ALIGN_LEFT, 0);
                s_check_values[index] = lv_label_create(s_check_scroll);
                lv_obj_set_pos(s_check_values[index], 144, row_y);
                lv_obj_set_size(s_check_values[index], kPopupContentWidth - 144, 32);
                lv_obj_set_style_text_font(s_check_values[index], &lv_font_Inter_18pt_Regular_16, 0);
                lv_obj_set_style_text_color(s_check_values[index], lv_color_hex(TEXT_COLOR_SUCCESS), 0);
                lv_obj_set_style_text_align(s_check_values[index], LV_TEXT_ALIGN_RIGHT, 0);
                lv_label_set_long_mode(s_check_values[index], LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
                s_check_lines[index] = lv_line_create(s_check_scroll);
                lv_obj_set_pos(s_check_lines[index], 0, row_y + 34);
                lv_obj_set_size(s_check_lines[index], kPopupContentWidth, 1);
                lv_line_set_points(s_check_lines[index], check_separator_points, 2);
                lv_obj_set_style_line_width(s_check_lines[index], 1, 0);
                lv_obj_set_style_line_color(s_check_lines[index], lv_color_hex(BG_COLOR_WHITE), 0);
                lv_obj_set_style_line_opa(s_check_lines[index], LV_OPA_30, 0);
                lv_obj_add_flag(s_check_names[index], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_check_values[index], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_check_lines[index], LV_OBJ_FLAG_HIDDEN);
            }
        }

        static void settings_create_action()
        {
            s_action_card = page_ui_design_panel(s_settings_popup_body, 24, 76,
                                                 kPopupContentWidth, 116);
            s_action_disc = page_ui_design_panel(s_action_card, 16, 18, 80, 80, LV_RADIUS_CIRCLE, 26);
            auto *icon = settings_card_label(s_action_disc, LV_SYMBOL_POWER,
                &lv_font_Inter_18pt_Thin_24, 0, 0, 40);
            lv_obj_center(icon);
            lv_obj_set_style_text_align(icon, LV_TEXT_ALIGN_CENTER, 0);
            s_action_title = settings_card_label(s_action_card, "Shutdown",
                &lv_font_Inter_18pt_ExtraBold_24, 116, 22, 296);
            s_action_detail = settings_card_label(s_action_card, "Power off the device",
                &lv_font_Inter_18pt_Thin_16, 116, 60, 296, 204);
            lv_obj_set_height(s_action_detail, 44);
            lv_label_set_long_mode(s_action_detail, LV_LABEL_LONG_MODE_WRAP);
            lv_obj_add_flag(s_action_card, LV_OBJ_FLAG_HIDDEN);
            s_flow_scroll = lv_obj_create(s_settings_popup_body);
            lv_obj_set_pos(s_flow_scroll, 24, 264);
            lv_obj_set_size(s_flow_scroll, kPopupContentWidth, 136);
            settings_panel_style(s_flow_scroll);
            lv_obj_add_flag(s_flow_scroll, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_remove_flag(s_flow_scroll, LV_OBJ_FLAG_SCROLL_CHAIN);
            lv_obj_set_scroll_dir(s_flow_scroll, LV_DIR_VER);
            lv_obj_set_scrollbar_mode(s_flow_scroll, LV_SCROLLBAR_MODE_OFF);
            lv_obj_add_flag(s_flow_scroll, LV_OBJ_FLAG_HIDDEN);
            static lv_point_precise_t ship_separator_points[] = {{0, 0}, {kPopupContentWidth, 0}};
            for (std::uint8_t index = 0; index < kFlowUiCapacity; ++index)
            {
                const lv_coord_t row_y = (lv_coord_t)index * 36;
                s_ship_names[index] = lv_label_create(s_flow_scroll);
                lv_obj_set_pos(s_ship_names[index], 0, row_y);
                lv_obj_set_size(s_ship_names[index], 200, 30);
                lv_obj_set_style_text_font(s_ship_names[index], &lv_font_Inter_18pt_Regular_16, 0);
                lv_obj_set_style_text_color(s_ship_names[index], lv_color_hex(BG_COLOR_WHITE), 0);
                lv_obj_set_style_text_align(s_ship_names[index], LV_TEXT_ALIGN_LEFT, 0);
                lv_label_set_text(s_ship_names[index], settings_ship_step_name(index));
                s_ship_steps[index] = lv_label_create(s_flow_scroll);
                lv_obj_set_pos(s_ship_steps[index], 216, row_y);
                lv_obj_set_size(s_ship_steps[index], 216, 30);
                lv_obj_set_style_text_font(s_ship_steps[index], &lv_font_Inter_18pt_Thin_16, 0);
                lv_obj_set_style_text_color(s_ship_steps[index], lv_color_hex(BG_COLOR_WHITE), 0);
                lv_obj_set_style_text_align(s_ship_steps[index], LV_TEXT_ALIGN_RIGHT, 0);
                s_ship_lines[index] = lv_line_create(s_flow_scroll);
                lv_obj_set_pos(s_ship_lines[index], 0, row_y + 32);
                lv_obj_set_size(s_ship_lines[index], kPopupContentWidth, 1);
                lv_line_set_points(s_ship_lines[index], ship_separator_points, 2);
                lv_obj_set_style_line_width(s_ship_lines[index], 1, 0);
                lv_obj_set_style_line_color(s_ship_lines[index], lv_color_hex(BG_COLOR_WHITE), 0);
                lv_obj_set_style_line_opa(s_ship_lines[index], LV_OPA_30, 0);
                lv_obj_add_flag(s_ship_names[index], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_ship_steps[index], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_ship_lines[index], LV_OBJ_FLAG_HIDDEN);
            }
            s_ship_refresh_timer = lv_timer_create(settings_ship_ui_refresh, 100, NULL);
            if (s_ship_refresh_timer)
                lv_timer_pause(s_ship_refresh_timer);
        }

        static void settings_create_sd()
        {
            s_sd_panel = page_ui_design_panel(s_settings_popup_body, 24, 72, kPopupContentWidth, 390,
                                               0, LV_OPA_TRANSP);
            auto *summary = page_ui_design_panel(s_sd_panel, 0, 0, kPopupContentWidth, 108);
            s_sd_name = settings_card_label(summary, "", &lv_font_Inter_18pt_ExtraBold_24, 16, 10, 400);
            s_sd_space = settings_card_label(summary, "", &lv_font_Inter_18pt_Regular_16, 16, 48, 400);
            auto *bar = page_ui_design_panel(summary, 16, 82, 400, 8, 4, 52);
            s_sd_fill = page_ui_design_panel(bar, 0, 0, 0, 8, 4, LV_OPA_COVER);
            lv_obj_set_style_bg_color(s_sd_fill, lv_color_hex(TEXT_COLOR_SUCCESS), 0);
            const char *names[] = {"Access", "Capacity", "Sector size", "SD bus"};
            for (int i = 0; i < 4; ++i)
            {
                const int y = 124 + 38 * i;
                settings_card_label(s_sd_panel, names[i], &lv_font_Inter_18pt_Regular_16, 6, y, 170, 205);
                s_sd_values[i] = settings_card_label(s_sd_panel, "--", &lv_font_Inter_18pt_Regular_16,
                                                    180, y, 246);
                lv_obj_set_style_text_align(s_sd_values[i], LV_TEXT_ALIGN_RIGHT, 0);
                if (i < 3)
                    page_ui_design_panel(s_sd_panel, 6, y + 29, 420, 1, 0, 40);
            }
            s_sd_notice = settings_card_label(s_sd_panel, "", &lv_font_Inter_18pt_Regular_16, 6, 279, 420);
            s_sd_msc_toggle = settings_button(s_sd_panel, "", 0, 340, kPopupContentWidth, 48,
                                              settings_sd_msc_toggle_cb, nullptr, BG_COLOR_WHITE);
            lv_obj_set_style_bg_opa(s_sd_msc_toggle, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(s_sd_msc_toggle, lv_color_hex(BG_COLOR_TOP), 0);
        }

        static void openStorage(SdRequest request)
        {
            if (s_sd_busy)
                return;
            settings_popup_show("SD card / USB MSC", "", SETTINGS_ACTION_NONE, false);
            if (!s_sd_panel)
                settings_create_sd();
            lv_obj_add_flag(s_settings_popup_yes, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup_no, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_settings_popup_message, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(s_sd_panel, LV_OBJ_FLAG_HIDDEN);
            startStorage(request);
        }

        static void dashboardStorage(lv_event_t *) { openStorage(SdRequest::Read); }


        void dashboardRefresh(lv_timer_t *)
        {
            if(wifi_control_is_enabled()) lv_obj_add_state(s_set.wifi,LV_STATE_CHECKED);
            else lv_obj_remove_state(s_set.wifi,LV_STATE_CHECKED);
            if(bluetooth_control_is_enabled()) lv_obj_add_state(s_set.bluetooth,LV_STATE_CHECKED);
            else lv_obj_remove_state(s_set.bluetooth,LV_STATE_CHECKED);
            updateStorageRow();
            char wifi[96]{};
            if(wifi_control_get_status(wifi,sizeof(wifi))==ESP_OK) {
                if(char *line=std::strchr(wifi,'\n')) *line='\0';
                lv_label_set_text(s_set.wifi_detail,wifi);
            } else lv_label_set_text(s_set.wifi_detail,"Unavailable");
            lv_label_set_text(s_set.bluetooth_detail,bluetooth_control_is_connected()?"Connected":bluetooth_control_is_enabled()?"Enabled / not connected":"Off");
            /* Sliders update their hardware/audio controls on user input. */
        }
        void dashboardToggle(lv_event_t *event)
        {
            if (lv_event_get_target(event) == s_set.usb)
            {
                if (!s_sd_busy)
                {
                    const bool enable = lv_obj_has_state(s_set.usb, LV_STATE_CHECKED);
                    updateStorageRow();
                    openStorage(enable ? SdRequest::Share : SdRequest::Read);
                }
                return;
            }
            const bool wifi=lv_event_get_target(event)==s_set.wifi;
            const bool enabled=lv_obj_has_state(wifi?s_set.wifi:s_set.bluetooth,LV_STATE_CHECKED);
            const auto result=wifi?wifi_control_set_enabled(enabled):bluetooth_control_set_enabled(enabled);
            if(result!=ESP_OK) settings_popup_show(wifi?"Wi-Fi":"Bluetooth","Unable to change radio state",SETTINGS_ACTION_NONE,false);
            dashboardRefresh(nullptr);
        }
        void dashboardPower(lv_event_t *event)
        {
            settings_monitor_cb(event);
            s_power_view = PowerView::Monitor;
        }
        void dashboardSleep(lv_event_t *) { settings_sleep_menu_show(); }
        void dashboardShutdown(lv_event_t *)
        {
            if (s_ship_running) return;
            settings_system_open(SETTINGS_ACTION_SHIP);
            s_power_view = PowerView::Shutdown;
        }
        lv_obj_t *dashboardSwitch(lv_obj_t *root,int y)
        {
            auto *toggle=lv_switch_create(root); lv_obj_set_pos(toggle,378,y); lv_obj_set_size(toggle,72,36);
            lv_obj_set_style_bg_color(toggle,lv_color_hex(BG_COLOR_WHITE),0); lv_obj_set_style_bg_opa(toggle,64,0);
            constexpr auto checked_indicator=static_cast<lv_style_selector_t>(static_cast<uint32_t>(LV_PART_INDICATOR)|static_cast<uint32_t>(LV_STATE_CHECKED));
            lv_obj_set_style_bg_color(toggle,lv_color_hex(BG_COLOR_TOP),checked_indicator);
            lv_obj_set_style_bg_opa(toggle,255,checked_indicator);
            lv_obj_set_style_bg_color(toggle,lv_color_hex(BG_COLOR_WHITE),LV_PART_KNOB);
            lv_obj_set_style_pad_all(toggle,-5,LV_PART_KNOB);
            lv_obj_add_event_cb(toggle,dashboardToggle,LV_EVENT_VALUE_CHANGED,nullptr);
            return toggle;
        }
        static void cacheOptionsBackground(lv_obj_t *root)
        {
            constexpr auto format = LV_COLOR_FORMAT_RGB888;
            const auto stride = lv_draw_buf_width_to_stride(kPanelWidth, format);
            void *buffer = heap_caps_malloc(stride * kOptionsHeight + LV_DRAW_BUF_ALIGN - 1,
                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!buffer)
                return; // The transparent list still shows the normal page gradient.

            // A fixed opaque sibling lets LVGL start scroll redraws at the canvas.
            auto *canvas = lv_canvas_create(root);
            lv_obj_remove_flag(canvas, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_pos(canvas, kOptionsX, kOptionsY);
            lv_obj_add_event_cb(canvas, [](lv_event_t *event) {
                heap_caps_free(lv_event_get_user_data(event));
            }, LV_EVENT_DELETE, buffer);
            lv_canvas_set_buffer(canvas, lv_draw_buf_align(buffer, format),
                                 kPanelWidth, kOptionsHeight, format);
            // LVGL 9.5 checks the transparent base style before the image.
            // Only this unscaled, fully painted RGB888 canvas is opaque.
            lv_obj_add_event_cb(canvas, [](lv_event_t *event) {
                auto *info = static_cast<lv_cover_check_info_t *>(lv_event_get_param(event));
                auto *obj = static_cast<lv_obj_t *>(lv_event_get_current_target(event));
                lv_area_t bounds;
                lv_obj_get_coords(obj, &bounds);
                if (info->res != LV_COVER_RES_MASKED && lv_area_is_in(info->area, &bounds, 0) &&
                    lv_obj_get_style_image_opa(obj, LV_PART_MAIN) == LV_OPA_COVER)
                    info->res = LV_COVER_RES_COVER;
            }, LV_EVENT_COVER_CHECK, nullptr);
            lv_layer_t layer{};
            lv_canvas_init_layer(canvas, &layer);
            const lv_area_t page_area{-kOptionsX, -kOptionsY, SCREEN_WIDTH - 1 - kOptionsX,
                                      SCREEN_HEIGHT - 1 - kOptionsY};
            page_ui_draw_gradient(&layer, &page_area);
            lv_canvas_finish_layer(canvas, &layer);
        }

        void setPageCreate(Page *page)
        {
            s_set={}; s_set.root=page->root;
            auto *root=page->root;
            page_ui_init_app(page);
            page_ui_level_create(root, s_set.brightness,
                                 settings_control_get_backlight_brightness, true);
            page_ui_level_create(root, s_set.volume, nullptr, false);
            page_ui_design_header(root,"Set","DEVICE SETTINGS",false);
            cacheOptionsBackground(root);
            auto *options = page_ui_design_panel(root, kOptionsX, kOptionsY, kPanelWidth,
                                                 kOptionsHeight, 0, LV_OPA_TRANSP);
            lv_obj_add_flag(options, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_remove_flag(options, LV_OBJ_FLAG_SCROLL_CHAIN);
            lv_obj_set_scroll_dir(options, LV_DIR_VER);
            lv_obj_set_scrollbar_mode(options, LV_SCROLLBAR_MODE_AUTO);
            lv_obj_set_style_width(options, 3, LV_PART_SCROLLBAR);
            lv_obj_set_style_bg_color(options, lv_color_hex(BG_COLOR_WHITE), LV_PART_SCROLLBAR);
            lv_obj_set_style_bg_opa(options, LV_OPA_40, LV_PART_SCROLLBAR);
            struct Option
            {
                const char *name;
                const char *detail;
                const char *icon;
                lv_event_cb_t callback;
                void *data;
                lv_obj_t **toggle;
                lv_obj_t **status;
                const lv_image_dsc_t *image{};
            };
            const Option rows[] = {
                {"Wi-Fi", "", LV_SYMBOL_WIFI, settings_connection_cb,
                 const_cast<char *>("WIFI"), &s_set.wifi, &s_set.wifi_detail},
                {"Bluetooth", "", LV_SYMBOL_BLUETOOTH, settings_connection_cb,
                 const_cast<char *>("BT"), &s_set.bluetooth, &s_set.bluetooth_detail},
                {"USB Storage", "", LV_SYMBOL_SD_CARD, dashboardStorage,
                 nullptr, &s_set.usb, &s_set.usb_detail},
                {"Power", "AXP517 charging chip status", LV_SYMBOL_CHARGE,
                 dashboardPower, nullptr, nullptr, nullptr},
                {"Sleep", "Light sleep or deep sleep", nullptr,
                 dashboardSleep, nullptr, nullptr, nullptr, &kMoonIcon},
                {"Shutdown", "Power off in ship mode", LV_SYMBOL_POWER,
                 dashboardShutdown, nullptr, nullptr, nullptr},
                {"Hardware check", "Device diagnostics", LV_SYMBOL_SETTINGS,
                 settings_system_cb, reinterpret_cast<void *>(SETTINGS_ACTION_CHECK), nullptr, nullptr},
            };
            lv_coord_t y = 0;
            for (const auto &item : rows)
            {
                auto *row = page_ui_design_panel(options, 0, y, kPanelWidth, kCardHeight);
                if (item.callback)
                {
                    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
                    lv_obj_set_style_bg_opa(row, 51, LV_STATE_PRESSED);
                    lv_obj_add_event_cb(row, item.callback, LV_EVENT_CLICKED, item.data);
                }
                settings_card_emblem(row, item.image, item.icon, 16, (kCardHeight - 64) / 2, 64);
                constexpr int textX = 96;
                const int width = (item.toggle ? 362 : kPanelWidth - 24) - textX;
                page_ui_design_label(row, item.name, &lv_font_Inter_18pt_ExtraBold_24, textX, 12, width);
                auto *detail = page_ui_design_label(row, item.detail, &lv_font_Inter_18pt_Thin_16,
                                                    textX, 49, width, 204);
                lv_label_set_long_mode(detail, LV_LABEL_LONG_MODE_DOTS);
                lv_obj_set_height(detail, 26);
                if (item.status)
                    *item.status = detail;
                if (item.toggle)
                    *item.toggle = dashboardSwitch(options, y + (kCardHeight - 36) / 2);
                y += kCardHeight + kRowGap;
            }
            // Mirror the music page's volume markers across the display.
            page_ui_sun_icon(root, 51, 230, 22);
            page_ui_sun_icon(root, 54, 482, 16);
            auto *up = page_ui_design_image(root, &audio_volume_up, 649, 234);
            auto *down = page_ui_design_image(root, &audio_volume_down, 649, 483);
            lv_obj_add_flag(up, LV_OBJ_FLAG_GESTURE_BUBBLE);
            lv_obj_add_flag(down, LV_OBJ_FLAG_GESTURE_BUBBLE);
            s_set.brightness_value = levelPercentage(root, s_set.brightness, 27);
            s_set.volume_value = levelPercentage(root, s_set.volume, 629);

            auto *device_name = page_ui_design_label(root, "T-Display-P4-Round",
                &lv_font_Inter_18pt_ExtraBold_24, 0, 652, 720);
            lv_obj_set_style_text_align(device_name, LV_TEXT_ALIGN_CENTER, 0);
            dashboardRefresh(nullptr); s_set.timer=lv_timer_create(dashboardRefresh,1000,nullptr);
        }

        void setPageDestroy(Page *)
        {
            if(s_set.timer) lv_timer_delete(s_set.timer);
            // LVGL timers are independent of the objects they update.
            lv_timer_t **timers[] = {&s_ship_refresh_timer, &s_monitor_timer,
                                    &s_wifi_status_timer, &s_bluetooth_status_timer,
                                    &s_sd_timer, &s_wifi_scan_timer};
            for (lv_timer_t **timer : timers)
            {
                if (*timer != nullptr)
                    lv_timer_del(*timer);
                *timer = nullptr;
            }
            for (std::size_t i = 0; i < kFlowUiCapacity; ++i)
            {
                s_ship_names[i] = nullptr;
                s_ship_steps[i] = nullptr;
                s_ship_lines[i] = nullptr;
            }
            s_settings_popup = nullptr;
            s_settings_popup_body = nullptr;
            s_settings_popup_title = nullptr;
            s_power_view = PowerView::None;
            s_settings_menu = nullptr;
            s_flow_scroll = nullptr;
            s_check_scroll = nullptr;
            s_wifi_keyboard = nullptr;
            s_wifi_card = nullptr;
            s_wifi_status = nullptr;
            s_bluetooth_card = nullptr;
            s_bluetooth_status = nullptr;
            s_monitor_panel = nullptr;
            s_action_card = nullptr;
            s_action_disc = nullptr;
            s_sd_panel = nullptr;
            s_sd_msc_toggle = nullptr;
            s_set = SetUi{};
        }

        void setPageGesture(Page *page, GestureDirection direction)
        {
            if (s_sd_busy || s_ship_running || s_wifi_scan_running.load())
                return;
            page_ui_back_gesture(page, direction);
        }

        void setPageLeave(Page *)
        {
            (void)ui_page_destroy(PAGE_SET);
        }
    } // namespace

    void registerSettingsPage()
    {
        Page page{};
        page.id = PAGE_SET;
        page.name = "settings";
        page.on_create = setPageCreate;
        page.on_destroy = setPageDestroy;
        page.on_leave = setPageLeave;
        page.on_gesture = setPageGesture;
        (void)ui_page_register(&page);
    }
} // namespace factory::ui

extern "C" void settings_page_register(void)
{
    factory::ui::registerSettingsPage();
}
