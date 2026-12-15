#include "page_common.h"
#include "../assets/image/app_icons.h"
#include "../../services/service_context.hpp"
#include "../../services/lora_control.h"
#include <bsp/api/board.hpp>
#include <esp_timer.h>
#include <cstdio>
#include <ctime>

extern "C" {
LV_IMAGE_DECLARE(send);
LV_IMAGE_DECLARE(set);
}

namespace factory::ui {
namespace {
lv_obj_t *s_config{};
lv_obj_t *s_frequency{};
lv_obj_t *s_summary{};
lv_obj_t *s_status{};
lv_obj_t *s_log_empty{};
lv_obj_t *s_log_view{};
lv_obj_t *s_send_image{};
lv_obj_t *s_transmit_icon{};
lv_obj_t *s_dropdowns[5]{};
lv_timer_t *s_event_timer{};
bool s_timed_mode{};
constexpr size_t kLogCapacity = 8;
constexpr lv_coord_t kLogWidth = 552;
struct LogRow {
  lv_obj_t *row;
  lv_obj_t *payload;
  lv_obj_t *details;
};
LogRow s_log_rows[kLogCapacity]{};
size_t s_log_next{};

constexpr float kFrequencies[] = {433.0F, 868.0F, 915.0F, 2400.0F, 2450.0F};
constexpr float kBandwidths[] = {125.0F, 250.0F, 500.0F};
constexpr uint8_t kSpreadingFactors[] = {7, 8, 9, 10, 11, 12};
constexpr uint8_t kCodingRates[] = {5, 6, 7, 8};
constexpr int8_t kLowBandPowers[] = {-9, -6, -3, 0, 3, 5, 10, 14, 17, 20, 22};
constexpr int8_t kHighBandPowers[] = {-9, -6, -3, 0, 3, 5};
constexpr const char *kFrequencyOptions = "433 MHz\n868 MHz\n915 MHz\n2400 MHz\n2450 MHz";
constexpr const char *kBandwidthOptions = "125 kHz\n250 kHz\n500 kHz";
constexpr const char *kSpreadingOptions = "SF7\nSF8\nSF9\nSF10\nSF11\nSF12";
constexpr const char *kCodingOptions = "4/5\n4/6\n4/7\n4/8";
constexpr const char *kLowPowerOptions = "-9 dBm\n-6 dBm\n-3 dBm\n0 dBm\n3 dBm\n5 dBm\n10 dBm\n14 dBm\n17 dBm\n20 dBm\n22 dBm";
constexpr const char *kHighPowerOptions = "-9 dBm\n-6 dBm\n-3 dBm\n0 dBm\n3 dBm\n5 dBm";

void formatTimestamp(char *buffer, size_t size) {
  const time_t now = time(nullptr);
  if (now > 1700000000) {
    struct tm local{};
    if (localtime_r(&now, &local) != nullptr &&
        std::strftime(buffer, size, "%H:%M:%S", &local) > 0) return;
  }
  const uint64_t elapsed = static_cast<uint64_t>(esp_timer_get_time() / 1000000LL);
  std::snprintf(buffer, size, "%02llu:%02llu:%02llu",
      static_cast<unsigned long long>((elapsed / 3600U) % 100U),
      static_cast<unsigned long long>((elapsed / 60U) % 60U),
      static_cast<unsigned long long>(elapsed % 60U));
}

lv_obj_t *loraText(lv_obj_t *p, const char *t, const lv_font_t *f, lv_coord_t x,
                   lv_coord_t y, lv_coord_t w = 400,
                   lv_opa_t o = LV_OPA_COVER) {
  lv_obj_t *l = page_ui_label(p, t, f, BG_COLOR_WHITE);
  lv_obj_set_pos(l, x, y);
  lv_obj_set_width(l, w);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_opa(l, o, 0);
  return l;
}

void createLog(lv_obj_t *root) {
  s_status = loraText(root, "Starting receiver...", &lv_font_Inter_18pt_Regular_20,
                      84, 170, kLogWidth);
  lv_label_set_long_mode(s_status, LV_LABEL_LONG_DOT);

  s_log_empty = lv_obj_create(root);
  lv_obj_remove_style_all(s_log_empty);
  lv_obj_set_size(s_log_empty, kLogWidth, 140);
  lv_obj_align(s_log_empty, LV_ALIGN_CENTER, 0, 10);
  lv_obj_remove_flag(s_log_empty, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *icon = lv_image_create(s_log_empty);
  lv_image_set_src(icon, &dotted_lora_100);
  lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, 0);
  lv_obj_set_style_image_recolor(icon, lv_color_hex(BG_COLOR_WHITE), 0);
  lv_obj_set_style_image_recolor_opa(icon, LV_OPA_COVER, 0);
  lv_obj_set_style_image_opa(icon, LV_OPA_60, 0);
  lv_obj_t *hint = page_ui_label(s_log_empty, "No packets yet",
                                 &lv_font_Inter_18pt_Regular_20, BG_COLOR_WHITE);
  lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_set_style_text_opa(hint, LV_OPA_80, 0);

  s_log_view = lv_obj_create(root);
  lv_obj_remove_style_all(s_log_view);
  lv_obj_set_pos(s_log_view, 84, 214);
  lv_obj_set_size(s_log_view, kLogWidth + 8, 312);
  lv_obj_set_flex_flow(s_log_view, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(s_log_view, 16, 0);
  lv_obj_set_scroll_dir(s_log_view, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(s_log_view, LV_SCROLLBAR_MODE_AUTO);
  lv_obj_set_style_bg_color(s_log_view, lv_color_hex(BG_COLOR_WHITE), LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(s_log_view, LV_OPA_50, LV_PART_SCROLLBAR);
  lv_obj_set_style_width(s_log_view, 3, LV_PART_SCROLLBAR);
  lv_obj_set_style_radius(s_log_view, LV_RADIUS_CIRCLE, LV_PART_SCROLLBAR);
}

void createLogRow(LogRow &entry) {
  entry.row = lv_obj_create(s_log_view);
  lv_obj_remove_style_all(entry.row);
  lv_obj_set_size(entry.row, kLogWidth, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(entry.row, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(entry.row, 6, 0);
  lv_obj_remove_flag(entry.row, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_remove_flag(entry.row, LV_OBJ_FLAG_SCROLLABLE);

  entry.payload = page_ui_label(entry.row, "", &lv_font_Inter_18pt_Regular_20, BG_COLOR_WHITE);
  lv_obj_set_style_max_width(entry.payload, kLogWidth * 4 / 5, 0);
  lv_obj_set_style_pad_hor(entry.payload, 18, 0);
  lv_obj_set_style_pad_ver(entry.payload, 12, 0);
  lv_obj_set_style_radius(entry.payload, 20, 0);
  lv_obj_set_style_bg_opa(entry.payload, LV_OPA_COVER, 0);
  lv_obj_set_style_text_line_space(entry.payload, 4, 0);
  lv_label_set_long_mode(entry.payload, LV_LABEL_LONG_MODE_WRAP);

  entry.details = page_ui_label(entry.row, "", &lv_font_Inter_18pt_Regular_16, BG_COLOR_WHITE);
  lv_obj_set_style_pad_hor(entry.details, 8, 0);
  lv_obj_set_style_text_opa(entry.details, LV_OPA_80, 0);
}

void appendLog(const lora_control_event_t &event) {
  LogRow &entry = s_log_rows[s_log_next];
  s_log_next = (s_log_next + 1) % kLogCapacity;
  if (!entry.row) createLogRow(entry);
  else lv_obj_move_to_index(entry.row, -1);

  char timestamp[16]{};
  formatTimestamp(timestamp, sizeof(timestamp));
  const bool rx = event.type == LORA_CONTROL_EVENT_RX_PACKET;
  const auto side = rx ? LV_FLEX_ALIGN_START : LV_FLEX_ALIGN_END;
  lv_obj_set_flex_align(entry.row, LV_FLEX_ALIGN_START, side, side);
  lv_obj_set_style_bg_color(entry.payload, lv_color_hex(rx ? BG_COLOR_DARK_TEAL : BG_COLOR_MINT), 0);
  lv_obj_set_style_text_color(entry.payload, lv_color_hex(rx ? BG_COLOR_WHITE : TEXT_COLOR_LORA), 0);
  char details[64]{};
  if (rx)
    std::snprintf(details, sizeof(details), "RX   %s   RSSI %.1f dBm", timestamp, event.rssi_dbm);
  else
    std::snprintf(details, sizeof(details), "%s   TX", timestamp);
  lv_label_set_text(entry.details, details);
  lv_label_set_text(entry.payload, event.payload);
  lv_obj_add_flag(s_log_empty, LV_OBJ_FLAG_HIDDEN);
}

void updateSendButton() {
  lv_obj_set_flag(s_send_image, LV_OBJ_FLAG_HIDDEN, s_timed_mode);
  lv_obj_set_flag(s_transmit_icon, LV_OBJ_FLAG_HIDDEN, !s_timed_mode);
}

void closeConfig(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED || !s_config) return;
  for (auto *dropdown : s_dropdowns)
    if (dropdown && lv_dropdown_is_open(dropdown)) lv_dropdown_close(dropdown);
  lv_obj_add_flag(s_config, LV_OBJ_FLAG_HIDDEN);
}
size_t nearestFrequency(float value) {
  size_t best = 0;
  float distance = value > kFrequencies[0] ? value - kFrequencies[0]
                                           : kFrequencies[0] - value;
  for (size_t i = 1; i < 5; ++i) {
    const float candidate = value > kFrequencies[i] ? value - kFrequencies[i]
                                                     : kFrequencies[i] - value;
    if (candidate < distance) { best = i; distance = candidate; }
  }
  return best;
}
void updatePowerOptions(uint16_t selected = 0) {
  if (!s_dropdowns[0] || !s_dropdowns[4]) return;
  const bool high_band = lv_dropdown_get_selected(s_dropdowns[0]) >= 3;
  lv_dropdown_set_options_static(s_dropdowns[4], high_band ? kHighPowerOptions
                                                           : kLowPowerOptions);
  const uint16_t count = high_band ? 6 : 11;
  lv_dropdown_set_selected(s_dropdowns[4], selected < count ? selected : count - 1);
}
void frequencyChanged(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) updatePowerOptions();
}
void populateDropdowns(const lora_control_config_t &config) {
  if (!s_dropdowns[0]) return;
  lv_dropdown_set_selected(s_dropdowns[0], static_cast<uint16_t>(nearestFrequency(config.frequency_mhz)));
  size_t bandwidth = 0, spreading = 0, coding = 0;
  for (size_t i = 0; i < 3; ++i) if (kBandwidths[i] == config.bandwidth_khz) bandwidth = i;
  for (size_t i = 0; i < 6; ++i) if (kSpreadingFactors[i] == config.spreading_factor) spreading = i;
  for (size_t i = 0; i < 4; ++i) if (kCodingRates[i] == config.coding_rate) coding = i;
  lv_dropdown_set_selected(s_dropdowns[1], static_cast<uint16_t>(bandwidth));
  lv_dropdown_set_selected(s_dropdowns[2], static_cast<uint16_t>(spreading));
  lv_dropdown_set_selected(s_dropdowns[3], static_cast<uint16_t>(coding));
  const bool high_band = nearestFrequency(config.frequency_mhz) >= 3;
  const int8_t *powers = high_band ? kHighBandPowers : kLowBandPowers;
  const size_t count = high_band ? 6 : 11;
  size_t power = count - 1;
  for (size_t i = 0; i < count; ++i) if (powers[i] == config.output_power_dbm) power = i;
  updatePowerOptions(static_cast<uint16_t>(power));
}
void showConfig(const lora_control_config_t &config) {
  char frequency[32], bandwidth[32], spreading[16], coding[16], power[24];
  std::snprintf(frequency, sizeof(frequency), "%.1f MHz", config.frequency_mhz);
  std::snprintf(bandwidth, sizeof(bandwidth), "%.0f kHz", config.bandwidth_khz);
  std::snprintf(spreading, sizeof(spreading), "SF%u", static_cast<unsigned>(config.spreading_factor));
  std::snprintf(coding, sizeof(coding), "4/%u", static_cast<unsigned>(config.coding_rate));
  std::snprintf(power, sizeof(power), "%+d dBm", config.output_power_dbm);
  if (s_frequency) lv_label_set_text(s_frequency, frequency);
  if (s_summary) lv_label_set_text_fmt(s_summary, "%s  |  %s  |  %s  |  %s", bandwidth, spreading, coding, power);
}
void applyConfig(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED || !s_dropdowns[0]) return;
  const auto *board = factory::services::board();
  const auto *current = board ? board->loraConfig() : nullptr;
  if (!current) {
    if (s_status) lv_label_set_text(s_status, "LoRa unavailable");
    return;
  }
  const bool high_band = lv_dropdown_get_selected(s_dropdowns[0]) >= 3;
  const int8_t *powers = high_band ? kHighBandPowers : kLowBandPowers;
  lora_control_config_t config{
      .frequency_mhz = kFrequencies[lv_dropdown_get_selected(s_dropdowns[0])],
      .bandwidth_khz = kBandwidths[lv_dropdown_get_selected(s_dropdowns[1])],
      .spreading_factor = kSpreadingFactors[lv_dropdown_get_selected(s_dropdowns[2])],
      .coding_rate = kCodingRates[lv_dropdown_get_selected(s_dropdowns[3])],
      .output_power_dbm = powers[lv_dropdown_get_selected(s_dropdowns[4])],
      .preamble_length = current->preamble_length,
      .crc_enabled = current->crc_enabled,
  };
  if (lora_control_apply_config(&config)) {
    if (s_status) lv_label_set_text(s_status, "Applying configuration...");
  } else if (s_status) {
    lv_label_set_text(s_status, "Configuration request failed");
  }
}
void createDropdown(lv_obj_t *row, size_t index, const char *options) {
  static const char *labels[] = {"Frequency", "Bandwidth", "Spreading factor", "Coding rate", "Transmit power"};
  lv_obj_t *name = page_ui_label(row, labels[index], &lv_font_Inter_18pt_Regular_16, BG_COLOR_WHITE);
  lv_obj_set_pos(name, 12, 16);
  lv_obj_set_width(name, 190);
  lv_obj_t *dropdown = lv_dropdown_create(row);
  s_dropdowns[index] = dropdown;
  lv_dropdown_set_options_static(dropdown, options);
  lv_obj_set_size(dropdown, 220, 44);
  lv_obj_set_pos(dropdown, 210, 6);
  lv_obj_set_style_bg_color(dropdown, lv_color_hex(BG_COLOR_CARD_GRADIENT), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(dropdown, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_text_color(dropdown, lv_color_hex(BG_COLOR_WHITE), LV_PART_MAIN);
  lv_obj_set_style_border_color(dropdown, lv_color_hex(BG_COLOR_WHITE), LV_PART_MAIN);
  lv_obj_set_style_border_opa(dropdown, LV_OPA_30, LV_PART_MAIN);
  lv_obj_set_style_border_width(dropdown, 1, LV_PART_MAIN);
  lv_obj_set_style_radius(dropdown, 10, LV_PART_MAIN);
  lv_obj_set_style_text_font(dropdown, &lv_font_Inter_18pt_Regular_16, LV_PART_MAIN);
  lv_obj_t *options_list = lv_dropdown_get_list(dropdown);
  lv_obj_set_style_bg_color(options_list, lv_color_hex(BG_COLOR_CARD_GRADIENT), 0);
  lv_obj_set_style_text_color(options_list, lv_color_hex(BG_COLOR_WHITE), 0);
  lv_obj_set_style_text_font(options_list, &lv_font_Inter_18pt_Regular_16, 0);
  lv_obj_set_style_max_height(options_list, 176, 0);
  lv_obj_set_style_radius(options_list, 14, 0);
  if (index == 0) lv_obj_add_event_cb(dropdown, frequencyChanged, LV_EVENT_VALUE_CHANGED, nullptr);
}
void createConfig(lv_obj_t *root) {
  lv_obj_t *list = nullptr;
  s_config = page_ui_list_overlay(root, "LoRa settings", closeConfig, &list);
  if (!s_config || !list) return;
  const char *options[] = {kFrequencyOptions, kBandwidthOptions, kSpreadingOptions, kCodingOptions, kLowPowerOptions};
  for (size_t i = 0; i < 5; ++i) {
    lv_obj_t *row = page_ui_list_row(list, 454, 52);
    lv_obj_set_pos(row, 0, static_cast<lv_coord_t>(i * 54));
    createDropdown(row, i, options[i]);
  }
  lv_obj_t *apply = page_ui_list_row(lv_obj_get_parent(list), 454, 48);
  lv_obj_set_pos(apply, 20, 356);
  lv_obj_add_event_cb(apply, applyConfig, LV_EVENT_CLICKED, nullptr);
  lv_obj_center(page_ui_label(apply, "Apply", &lv_font_Inter_18pt_Regular_20, BG_COLOR_WHITE));
}
void openConfig(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED || !s_config) return;
  const auto *board = factory::services::board();
  const auto *config = board ? board->loraConfig() : nullptr;
  if (config) {
    lora_control_config_t current{config->frequency_mhz, config->bandwidth_khz,
        config->spreading_factor, config->coding_rate, config->output_power_dbm,
        config->preamble_length, config->crc_enabled};
    populateDropdowns(current);
  }
  lv_obj_clear_flag(s_config, LV_OBJ_FLAG_HIDDEN);
}
void refreshConfig() {
  const auto *board = factory::services::board();
  const auto *config = board != nullptr ? board->loraConfig() : nullptr;
  if (config == nullptr) {
    if (s_frequency) lv_label_set_text(s_frequency, "LoRa unavailable");
    if (s_summary) lv_label_set_text(s_summary, "Current configuration unavailable");
    return;
  }
  lora_control_config_t current{config->frequency_mhz, config->bandwidth_khz,
      config->spreading_factor, config->coding_rate, config->output_power_dbm,
      config->preamble_length, config->crc_enabled};
  showConfig(current);
  populateDropdowns(current);
}
void eventTimer(lv_timer_t *) {
  lora_control_event_t event{};
  bool log_changed = false;
  while (lora_control_poll_event(&event)) {
    switch (event.type) {
    case LORA_CONTROL_EVENT_TX_DONE:
      if (s_status) lv_label_set_text(s_status, s_timed_mode ? "Transmitted | receiving" : "Transmitted");
      appendLog(event);
      log_changed = true;
      break;
    case LORA_CONTROL_EVENT_RX_PACKET:
      if (s_status) lv_label_set_text(s_status, s_timed_mode ? "Timed transmit | receiving" : "Receiving");
      appendLog(event);
      log_changed = true;
      break;
    case LORA_CONTROL_EVENT_CONFIG_APPLIED:
      showConfig(event.config);
      populateDropdowns(event.config);
      if (s_config) lv_obj_add_flag(s_config, LV_OBJ_FLAG_HIDDEN);
      if (s_status) lv_label_set_text(s_status, s_timed_mode ? "Timed transmit | receiving" : "Receiving");
      break;
    case LORA_CONTROL_EVENT_ERROR:
      if (s_status) lv_label_set_text_fmt(s_status, "LoRa error: %s", event.payload);
      break;
    }
  }
  if (log_changed) {
    lv_obj_update_layout(s_log_view);
    lv_obj_scroll_to_y(s_log_view, LV_COORD_MAX, LV_ANIM_OFF);
  }
}
void sendClicked(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  if (s_timed_mode) {
    const bool stopped = lora_control_set_idle();
    const bool receiving = lora_control_start_receive();
    if (!stopped || !receiving) {
      if (s_status) lv_label_set_text(s_status, "Unable to stop transmit");
      return;
    }
    s_timed_mode = false;
    updateSendButton();
    if (s_status) lv_label_set_text(s_status, "Receiving");
    return;
  }
  if (!lora_control_start_timed(1000)) {
    if (s_status) lv_label_set_text(s_status, "Unable to start timed transmit");
    return;
  }
  s_timed_mode = true;
  updateSendButton();
  if (s_status) lv_label_set_text(s_status, "Timed transmit | receiving");
}
void loraCreate(Page *page) {
  if (!page || !page->root)
    return;
  s_config = nullptr;
  s_frequency = nullptr;
  s_summary = nullptr;
  s_status = nullptr;
  s_log_empty = nullptr;
  s_log_view = nullptr;
  s_send_image = nullptr;
  s_transmit_icon = nullptr;
  s_timed_mode = false;
  s_event_timer = nullptr;
  s_log_next = 0;
  for (auto &entry : s_log_rows) entry = {};
  for (auto &dropdown : s_dropdowns) dropdown = nullptr;
  lv_obj_t *r = page->root;
  lv_obj_remove_style_all(r);
  lv_obj_set_size(r, 720, 720);
  page_ui_init_app(page);
  loraText(r, "LoRa", &lv_font_Inter_18pt_ExtraBold_36, 170, 38, 380);
  s_frequency = loraText(r, "--", &lv_font_Inter_18pt_ExtraBold_24, 180, 92, 360);
  s_summary = loraText(r, "--", &lv_font_Inter_18pt_Regular_16, 125, 130,
                       470, LV_OPA_80);
  createLog(r);

  lv_obj_t *settings =
      page_ui_icon_button(r, "", 96, 96, openConfig, nullptr);
  lv_obj_set_pos(settings, 246, 558);
  lv_obj_set_style_radius(settings, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(settings, lv_color_hex(BG_COLOR_WHITE), 0);
  lv_obj_set_style_text_color(settings, lv_color_hex(TEXT_COLOR_LORA), 0);
  lv_obj_t *settings_icon = lv_image_create(settings);
  lv_image_set_src(settings_icon, &set);
  lv_obj_center(settings_icon);
  lv_obj_t *send_button =
      page_ui_icon_button(r, "", 96, 96, sendClicked, nullptr);
  lv_obj_set_pos(send_button, 378, 558);
  lv_obj_set_style_radius(send_button, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(send_button, lv_color_hex(BG_COLOR_WHITE), 0);
  s_send_image = lv_image_create(send_button);
  lv_image_set_src(s_send_image, &send);
  lv_obj_center(s_send_image);
  s_transmit_icon = page_ui_panel(send_button, 0, 0, 36, 36, BG_COLOR_RED);
  lv_obj_set_style_radius(s_transmit_icon, LV_RADIUS_CIRCLE, 0);
  lv_obj_remove_flag(s_transmit_icon, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_center(s_transmit_icon);
  updateSendButton();
  createConfig(r);
  refreshConfig();
  s_event_timer = lv_timer_create(eventTimer, 100, nullptr);
  if (lora_control_start_receive()) {
    lv_label_set_text(s_status, "Receiving");
  } else {
    lv_label_set_text(s_status, "Receiver unavailable");
  }
}
void loraDestroy(Page *) {
  if (s_event_timer) lv_timer_delete(s_event_timer);
  s_event_timer = nullptr;
  s_config = nullptr;
  s_status = nullptr;
  s_log_empty = nullptr;
  for (auto &entry : s_log_rows) entry = {};
  s_log_view = nullptr;
  s_send_image = nullptr;
  s_transmit_icon = nullptr;
  for (auto &dropdown : s_dropdowns) dropdown = nullptr;
}
void loraLeave(Page *) {
  (void)lora_control_sleep();
  (void)ui_page_destroy(PAGE_LORA);
}
} // namespace
} // namespace factory::ui
extern "C" void lora_page_register(void) {
  Page p{};
  p.id = PAGE_LORA;
  p.name = "lora";
  p.on_create = factory::ui::loraCreate;
  p.on_destroy = factory::ui::loraDestroy;
  p.on_leave = factory::ui::loraLeave;
  p.on_gesture = page_ui_back_gesture;
  (void)ui_page_register(&p);
}
