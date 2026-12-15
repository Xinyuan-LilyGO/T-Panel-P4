#include "page_common.h"

#include "../../services/music_audio.h"
#include "../../services/record_audio.h"

#include "../assets/image/app_icons.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <memory>
#include <new>
#include <strings.h>
#include <sys/stat.h>

#ifndef FACTORY_UI_PREVIEW
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

/* The round recorder keeps all audio work in the services.  This page only
 * drives the service state and consumes a latest-state snapshot from LVGL. */
namespace factory::ui {
namespace {
constexpr std::size_t kWaveBars = 45;
constexpr std::size_t kRecordRows = 8; // Visible rows plus overscan.
constexpr lv_coord_t kRowPitch = 60;
constexpr uint32_t kScrollSettleMs = 120;
constexpr lv_coord_t kWaveLeft = 126;
constexpr lv_coord_t kWaveTop = 280;
constexpr lv_coord_t kWaveWidth = 468;
constexpr lv_coord_t kWaveHeight = 92;
constexpr lv_coord_t kPageCenter = SCREEN_WIDTH / 2;
constexpr lv_coord_t kTitleTop = 42;
constexpr lv_coord_t kElapsedTop = 132;
constexpr lv_coord_t kStatusTop = 232;
constexpr lv_coord_t kFileNameTop = 404;
constexpr lv_coord_t kControlCenterY = 550;
constexpr lv_coord_t kFormatTop = 626;
constexpr lv_coord_t kSideButtonSize = 68;
constexpr lv_coord_t kPrimaryButtonSize = 96;
constexpr lv_coord_t kSideButtonOffset = 114;
constexpr lv_coord_t kRecordMarkSize = 36;
constexpr lv_coord_t kRowHeight = 48;
constexpr char kRecordDirectory[] = FACTORY_UI_STORAGE_ROOT "/record";
constexpr char kCachedName[] = "RECENT (PSRAM)";

struct RecordItem {
  char path[192]{};
  time_t modified{};
  uint32_t duration_ms{};
  bool duration_known{};
  bool cached{};

  const char *name() const {
    return cached ? kCachedName : path + sizeof(kRecordDirectory);
  }
};

struct RecordIndex {
  std::unique_ptr<RecordItem[]> items;
  std::size_t count{};
  std::size_t capacity{};
  bool failed{};

  bool append(const RecordItem &item) {
    if (count == capacity) {
      const std::size_t next = capacity ? capacity * 2 : 32;
      std::unique_ptr<RecordItem[]> larger(new (std::nothrow) RecordItem[next]);
      if (!larger)
        return false;
      if (count)
        std::copy_n(items.get(), count, larger.get());
      items = std::move(larger);
      capacity = next;
    }
    items[count++] = item;
    return true;
  }
};

enum class PendingAction { none, play, remove };
enum class ListState { hidden, requested, loading, ready, deleting };

lv_obj_t *s_elapsed_label{};
lv_obj_t *s_filename_label{};
char s_record_path[sizeof(RecordItem::path)]{};
bool s_was_recording{};
bool s_deleting_current{};
lv_obj_t *s_record_status{};
lv_obj_t *s_record_status_dot{};
lv_obj_t *s_pause_icon{};
lv_obj_t *s_record_icon{};
lv_obj_t *s_volume_arc{};
lv_obj_t *s_volume_label{};
lv_obj_t *s_recordings_overlay{};
lv_obj_t *s_recordings_list{};
lv_obj_t *s_recording_rows[kRecordRows]{};
lv_obj_t *s_recording_names[kRecordRows]{};
lv_obj_t *s_recording_durations[kRecordRows]{};
std::size_t s_row_index[kRecordRows]{};
std::size_t s_first_row{SIZE_MAX};
lv_coord_t s_list_height{};
uint32_t s_last_scroll_ms{};
lv_timer_t *s_timer{};
lv_obj_t *s_waveform{};
uint8_t s_wave_levels[kWaveBars]{};
uint32_t s_elapsed_cs{};
ListState s_list_state{ListState::hidden};
lv_obj_t *s_list_message{};
lv_obj_t *s_delete_error{};
// Scans, duration probes and deletes are serialized. Workers never touch LVGL.
std::atomic<bool> s_list_busy{false};
bool s_delete_ok{};
RecordIndex s_index;
std::atomic<bool> s_cancel_scan{false};
RecordItem s_delete_item{};
struct DurationBatch {
  RecordItem items[kRecordRows]{};
  std::size_t indices[kRecordRows]{};
  std::size_t count{};
};
DurationBatch s_probes{};
bool s_probing{};
PendingAction s_pending_action{PendingAction::none};
std::size_t s_pending_slot{};
bool s_page_active{};

void recordClicked(lv_event_t *event);
void pauseClicked(lv_event_t *event);
void recordingsClicked(lv_event_t *event);
void closeRecordingsClicked(lv_event_t *event);
void listPlayClicked(lv_event_t *event);
void listDeleteClicked(lv_event_t *event);
void recordTimer(lv_timer_t *timer);
void createRecordingsCard(lv_obj_t *parent);
lv_obj_t *recordLabel(lv_obj_t *parent, const char *text, const lv_font_t *font,
                      lv_coord_t x, lv_coord_t y, lv_coord_t width,
                      lv_opa_t opacity);

void volumeChanged(lv_event_t *event) {
  if (event == nullptr || s_volume_arc == nullptr)
    return;
  const lv_event_code_t code = lv_event_get_code(event);
  if (code != LV_EVENT_VALUE_CHANGED && code != LV_EVENT_RELEASED &&
      code != LV_EVENT_PRESS_LOST && code != LV_EVENT_CLICKED)
    return;
  const int value = static_cast<int>(lv_arc_get_value(s_volume_arc));
  music_audio_set_volume_percent(value);
  if (s_volume_label != nullptr)
    lv_label_set_text_fmt(s_volume_label, "%d%%", value);
}

void createVolume(lv_obj_t *parent) {
  lv_obj_t *volume = lv_arc_create(parent);
  lv_obj_remove_style_all(volume);
  lv_obj_set_size(volume, 680, 680);
  lv_obj_center(volume);
  lv_arc_set_bg_angles(volume, 70, 110);
  lv_arc_set_rotation(volume, 270);
  lv_arc_set_mode(volume, LV_ARC_MODE_REVERSE);
  lv_arc_set_range(volume, 0, 100);
  const uint8_t volume_percent = music_audio_get_volume_percent();
  lv_arc_set_value(volume, volume_percent > 0U ? volume_percent : 65U);
  lv_obj_set_style_arc_color(volume, lv_color_hex(BG_COLOR_WHITE), LV_PART_MAIN);
  lv_obj_set_style_arc_opa(volume, LV_OPA_50, LV_PART_MAIN);
  lv_obj_set_style_arc_width(volume, 10, LV_PART_MAIN);
  lv_obj_set_style_arc_rounded(volume, true, LV_PART_MAIN);
  lv_obj_set_style_arc_color(volume, lv_color_hex(BG_COLOR_WHITE), LV_PART_INDICATOR);
  lv_obj_set_style_arc_opa(volume, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_arc_width(volume, 10, LV_PART_INDICATOR);
  lv_obj_set_style_arc_rounded(volume, true, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(volume, lv_color_hex(BG_COLOR_WHITE), LV_PART_KNOB);
  lv_obj_set_style_bg_opa(volume, LV_OPA_COVER, LV_PART_KNOB);
  lv_obj_set_style_radius(volume, LV_RADIUS_CIRCLE, LV_PART_KNOB);
  lv_obj_set_style_pad_all(volume, 3, LV_PART_KNOB);
  lv_obj_add_flag(volume, static_cast<lv_obj_flag_t>(
                              LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_ADV_HITTEST));
  lv_obj_add_flag(volume, LV_OBJ_FLAG_GESTURE_BUBBLE);
  lv_obj_add_event_cb(volume, volumeChanged, LV_EVENT_ALL, nullptr);
  s_volume_arc = volume;

  constexpr double kPi = 3.14159265358979323846;
  constexpr double kRadius = 340.0;
  constexpr double kIconInset = 22.0;
  constexpr double kEndpointAngle = 20.0 * kPi / 180.0;
  const double icon_radius = kRadius - kIconInset;
  const lv_coord_t icon_center_x = 360 + static_cast<lv_coord_t>(
      std::lround(icon_radius * std::cos(kEndpointAngle)));
  const lv_coord_t upper_center_y = 360 - static_cast<lv_coord_t>(
      std::lround(icon_radius * std::sin(kEndpointAngle)));
  const lv_coord_t lower_center_y = 360 + static_cast<lv_coord_t>(
      std::lround(icon_radius * std::sin(kEndpointAngle)));

  lv_obj_t *up = lv_image_create(parent);
  lv_image_set_src(up, &audio_volume_up);
  lv_image_set_scale(up, LV_SCALE_NONE);
  lv_obj_set_pos(up, icon_center_x - 10, upper_center_y - 17);
  lv_obj_add_flag(up, LV_OBJ_FLAG_GESTURE_BUBBLE);

  lv_obj_t *down = lv_image_create(parent);
  lv_image_set_src(down, &audio_volume_down);
  lv_image_set_scale(down, LV_SCALE_NONE);
  lv_obj_set_pos(down, icon_center_x - 10, lower_center_y + 14);
  lv_obj_add_flag(down, LV_OBJ_FLAG_GESTURE_BUBBLE);

  s_volume_label = recordLabel(parent, "65%", &lv_font_Inter_18pt_Regular_16,
                               629, 349, 64, LV_OPA_COVER);
  lv_label_set_text_fmt(s_volume_label, "%u%%",
                        static_cast<unsigned>(lv_arc_get_value(volume)));
}

lv_obj_t *recordLabel(lv_obj_t *parent, const char *text, const lv_font_t *font,
                      lv_coord_t x, lv_coord_t y, lv_coord_t width,
                      lv_opa_t opacity = LV_OPA_COVER) {
  lv_obj_t *label = page_ui_label(parent, text, font, BG_COLOR_WHITE);
  lv_obj_set_pos(label, x, y);
  lv_obj_set_width(label, width);
  lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_CLIP);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_opa(label, opacity, 0);
  lv_obj_remove_flag(label, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(label, LV_OBJ_FLAG_GESTURE_BUBBLE);
  return label;
}

lv_obj_t *recordCircle(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                       lv_coord_t size, lv_color_t color, lv_opa_t opacity) {
  lv_obj_t *circle = lv_obj_create(parent);
  lv_obj_remove_style_all(circle);
  lv_obj_set_pos(circle, x, y);
  lv_obj_set_size(circle, size, size);
  lv_obj_set_style_radius(circle, LV_RADIUS_CIRCLE, 0);
  lv_obj_set_style_bg_color(circle, color, 0);
  lv_obj_set_style_bg_opa(circle, opacity, 0);
  lv_obj_remove_flag(circle, LV_OBJ_FLAG_SCROLLABLE);
  return circle;
}

lv_obj_t *recordInfoRow(lv_obj_t *parent, lv_coord_t top) {
  lv_obj_t *row = lv_obj_create(parent);
  lv_obj_remove_style_all(row);
  lv_obj_set_size(row, 320, LV_SIZE_CONTENT);
  lv_obj_align(row, LV_ALIGN_TOP_MID, 0, top);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(row, 8, 0);
  lv_obj_remove_flag(row, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_CLICKABLE |
                                                    LV_OBJ_FLAG_SCROLLABLE));
  return row;
}

lv_obj_t *recordInfoDot(lv_obj_t *row, lv_coord_t size, lv_color_t color,
                        lv_opa_t opacity) {
  lv_obj_t *dot = recordCircle(row, 0, 0, size, color, opacity);
  lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
  return dot;
}

lv_obj_t *recordButton(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                       lv_coord_t size, lv_opa_t opacity, lv_event_cb_t callback) {
  lv_obj_t *button = recordCircle(parent, x, y, size, lv_color_hex(BG_COLOR_WHITE), opacity);
  lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_opa(button, LV_OPA_70, LV_STATE_PRESSED);
  if (callback != nullptr)
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);
  return button;
}

lv_obj_t *recordImageButton(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                            lv_coord_t size, const lv_image_dsc_t *source,
                            lv_event_cb_t callback, lv_obj_t **icon_out = nullptr) {
  lv_obj_t *button = recordButton(parent, x, y, size, LV_OPA_20, callback);
  lv_obj_t *image = lv_image_create(button);
  lv_image_set_src(image, source);
  // Music uses dark glyphs on white. These buttons sit on a dark background.
  lv_obj_set_style_image_recolor(image, lv_color_hex(BG_COLOR_WHITE), 0);
  lv_obj_set_style_image_recolor_opa(image, LV_OPA_COVER, 0);
  lv_image_set_scale(image, LV_SCALE_NONE);
  lv_obj_center(image);
  lv_obj_remove_flag(image, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_flag(image, LV_OBJ_FLAG_GESTURE_BUBBLE);
  if (icon_out != nullptr)
    *icon_out = image;
  return button;
}

lv_obj_t *recordMark(lv_obj_t *parent) {
  lv_obj_t *mark = recordCircle(parent, 0, 0, kRecordMarkSize,
                                lv_color_hex(BG_COLOR_RED), LV_OPA_COVER);
  lv_obj_center(mark);
  lv_obj_remove_flag(mark, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_radius(mark, 5, LV_STATE_CHECKED);
  return mark;
}

void updateRecordMark(bool recording) {
  if (lv_obj_has_state(s_record_icon, LV_STATE_CHECKED) == recording)
    return;
  lv_obj_set_state(s_record_icon, LV_STATE_CHECKED, recording);
}

void updatePauseIcon(bool paused) {
  const auto *source = paused ? &audio_play : &audio_suspend;
  if (lv_image_get_src(s_pause_icon) != source)
    lv_image_set_src(s_pause_icon, source);
}

bool recordFileSupported(const char *name) {
  if (name == nullptr || name[0] == '.')
    return false;
  const char *extension = std::strrchr(name, '.');
  if (extension == nullptr)
    return false;
  return strcasecmp(extension, ".wav") == 0 ||
         strcasecmp(extension, ".mp3") == 0 ||
         strcasecmp(extension, ".aac") == 0 ||
         strcasecmp(extension, ".flac") == 0 ||
         strcasecmp(extension, ".m4a") == 0 ||
         strcasecmp(extension, ".ogg") == 0;
}


bool composeRecordPath(char *destination, std::size_t destination_size,
                       const char *directory, const char *name) {
  if (destination == nullptr || destination_size == 0 || directory == nullptr ||
      name == nullptr)
    return false;
  const std::size_t directory_length = std::strlen(directory);
  const std::size_t name_length = std::strlen(name);
  if (directory_length + 1 + name_length >= destination_size)
    return false;
  std::memcpy(destination, directory, directory_length);
  destination[directory_length] = '/';
  std::memcpy(destination + directory_length + 1, name, name_length);
  destination[directory_length + 1 + name_length] = '\0';
  return true;
}

void scanRecordDirectory(RecordIndex &index) {
  DIR *directory = opendir(kRecordDirectory);
  if (directory == nullptr)
    return;
  dirent *entry = nullptr;
  while (!s_cancel_scan.load() && (entry = readdir(directory)) != nullptr) {
    if (!recordFileSupported(entry->d_name))
      continue;
    RecordItem item{};
    if (!composeRecordPath(item.path, sizeof(item.path), kRecordDirectory,
                           entry->d_name))
      continue;
    struct stat info{};
    if (stat(item.path, &info) == 0) {
      if (!S_ISREG(info.st_mode))
        continue;
      item.modified = info.st_mtime;
    }
    if (!index.append(item)) {
      index.failed = true;
      break;
    }
  }
  closedir(directory);
  if (index.count > 1 && !s_cancel_scan.load() && !index.failed) {
    std::sort(index.items.get(), index.items.get() + index.count,
              [](const RecordItem &a, const RecordItem &b) {
                if (a.cached != b.cached)
                  return a.cached;
                if (a.modified != b.modified)
                  return a.modified > b.modified;
                // FAT timestamps can tie. Recorder filenames use zero-padded numbers.
                return strcasecmp(a.path, b.path) > 0;
              });
  }
}

// Keep unpublished data separate while the list can be dismissed or reopened.
RecordIndex s_scanning;

void scanRecordings(void *) {
  scanRecordDirectory(s_scanning);
  if (s_cancel_scan.load())
    s_scanning = {};
  s_list_busy.store(false);
#ifndef FACTORY_UI_PREVIEW
  vTaskDelete(nullptr);
#endif
}

void probeDurations(void *) {
  for (std::size_t i = 0; i < s_probes.count; ++i) {
    RecordItem &item = s_probes.items[i];
    if (!record_audio_wav_duration(item.path, &item.duration_ms))
      (void)music_audio_probe_duration(item.path, &item.duration_ms);
  }
  s_list_busy.store(false);
#ifndef FACTORY_UI_PREVIEW
  vTaskDelete(nullptr);
#endif
}

void formatDuration(uint32_t duration_ms, char *text, std::size_t size) {
  if (duration_ms == 0U) {
    std::snprintf(text, size, "--:--");
    return;
  }
  std::snprintf(text, size, "%02lu:%02lu",
                static_cast<unsigned long>(duration_ms / 60000U),
                static_cast<unsigned long>((duration_ms / 1000U) % 60U));
}

void setLabelIfChanged(lv_obj_t *label, const char *text) {
  if (std::strcmp(lv_label_get_text(label), text) != 0)
    lv_label_set_text(label, text);
}

void showRowDuration(std::size_t row, uint32_t ms) {
  if (ms == 0) {
    lv_label_set_text_static(s_recording_durations[row], "--:--");
    return;
  }
  static char text[kRecordRows][16]{};
  formatDuration(ms, text[row], sizeof(text[row]));
  lv_label_set_text_static(s_recording_durations[row], text[row]);
}

void bindRecordRows() {
  const lv_coord_t y = lv_obj_get_scroll_y(s_recordings_list);
  const std::size_t top = y > 0 ? y / kRowPitch : 0;
  const std::size_t last = s_index.count > kRecordRows ? s_index.count - kRecordRows : 0;
  const std::size_t first = std::min(top ? top - 1 : 0, last);
  if (first == s_first_row)
    return;
  s_first_row = first;

  // Advancing one row recycles just the widget that left the viewport.
  static char names[kRecordRows][sizeof(RecordItem::path)]{};
  for (std::size_t i = first; i < first + kRecordRows; ++i) {
    const std::size_t row = i % kRecordRows;
    if (s_row_index[row] == i)
      continue;
    lv_obj_t *obj = s_recording_rows[row];
    if (i >= s_index.count) {
      s_row_index[row] = SIZE_MAX;
      lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
      continue;
    }
    s_row_index[row] = i;
    const RecordItem &item = s_index.items[i];
    std::strcpy(names[row], item.name());
    lv_label_set_text_static(s_recording_names[row], names[row]);
    showRowDuration(row, item.duration_ms);
    lv_obj_set_y(obj, static_cast<lv_coord_t>(i) * kRowPitch);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
  }
}

void recordListScroll(lv_event_t *event) {
  if (lv_event_get_code(event) == LV_EVENT_GET_SELF_SIZE) {
    auto *size = static_cast<lv_point_t *>(lv_event_get_param(event));
    size->y = s_list_height;
  } else if (s_list_state == ListState::ready || s_list_state == ListState::deleting) {
    s_last_scroll_ms = lv_tick_get();
    bindRecordRows();
  }
}

void recordListUpdate(std::size_t changed = 0) {
  s_list_height = s_index.count ? static_cast<lv_coord_t>(s_index.count - 1) *
                                     kRowPitch + kRowHeight : 0;
  for (auto &index : s_row_index)
    if (index >= changed)
      index = SIZE_MAX;
  s_first_row = SIZE_MAX;
  bindRecordRows();
  if (s_index.count == 0) {
    lv_label_set_text(s_list_message, "No recordings");
    lv_obj_clear_flag(s_list_message, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(s_list_message, LV_OBJ_FLAG_HIDDEN);
  }
  lv_obj_invalidate(s_recordings_list);
}

void releaseRecordList() {
  s_list_state = ListState::hidden;
  s_pending_action = PendingAction::none;
  s_cancel_scan.store(true);
  if (!s_list_busy.load())
    s_scanning = {};
  s_probing = false;
  s_index = {};
  s_list_height = 0;
}

void requestRecordList() {
  s_list_state = ListState::requested;
  lv_obj_add_flag(s_delete_error, LV_OBJ_FLAG_HIDDEN);
  for (auto *row : s_recording_rows)
    lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
  lv_label_set_text(s_list_message, "Loading...");
  lv_obj_clear_flag(s_list_message, LV_OBJ_FLAG_HIDDEN);
  lv_obj_scroll_to_y(s_recordings_list, 0, LV_ANIM_OFF);
}

void pollRecordList() {
  if (s_list_state != ListState::requested && s_list_state != ListState::loading)
    return;
  if (s_list_busy.load())
    return;
  if (s_list_state == ListState::requested) {
    s_scanning = {};
    s_cancel_scan.store(false);
    if (record_audio_has_cached_recording()) {
      RecordItem item{};
      item.duration_ms = record_audio_cached_duration_ms();
      item.duration_known = true;
      item.cached = true;
      s_scanning.failed = !s_scanning.append(item);
    }
    s_list_state = ListState::loading;
    s_list_busy.store(true);
#ifdef FACTORY_UI_PREVIEW
    scanRecordings(nullptr);
#else
    if (xTaskCreate(scanRecordings, "record_list", 8192, nullptr, 4, nullptr) == pdPASS)
      return;
    s_list_busy.store(false);
    s_scanning.failed = true;
#endif
  }
  s_list_state = ListState::ready;
  if (s_scanning.failed) {
    s_scanning = {};
    lv_label_set_text(s_list_message, "Unable to load recordings");
    return;
  }
  s_index = std::move(s_scanning);
  s_last_scroll_ms = lv_tick_get() - kScrollSettleMs;
  recordListUpdate();
}

void pollDurations() {
  if (s_list_state != ListState::ready || s_list_busy.load() ||
      lv_tick_elaps(s_last_scroll_ms) < kScrollSettleMs ||
      lv_obj_is_scrolling(s_recordings_list))
    return;
  if (s_probing) {
    for (std::size_t i = 0; i < s_probes.count; ++i) {
      const auto index = s_probes.indices[i];
      auto &item = s_index.items[index];
      item.duration_ms = s_probes.items[i].duration_ms;
      item.duration_known = true;
      if (s_row_index[index % kRecordRows] == index)
        showRowDuration(index % kRecordRows, item.duration_ms);
    }
    s_probing = false;
  }
  if (s_pending_action != PendingAction::none)
    return;
  s_probes.count = 0;
  for (auto index : s_row_index) {
    if (index >= s_index.count || s_index.items[index].duration_known)
      continue;
    const auto i = s_probes.count++;
    s_probes.indices[i] = index;
    s_probes.items[i] = s_index.items[index];
  }
  if (s_probes.count == 0)
    return;
  s_probing = true;
  s_list_busy.store(true);
#ifdef FACTORY_UI_PREVIEW
  probeDurations(nullptr);
#else
  if (xTaskCreate(probeDurations, "record_duration", 8192, nullptr, 4, nullptr) != pdPASS) {
    s_list_busy.store(false);
    s_probing = false;
  }
#endif
}

void updateWaveform(bool capture, bool music) {
  uint8_t levels[kWaveBars]{};
  if (capture) {
    record_audio_get_waveform(levels, kWaveBars);
  } else if (music) {
    int16_t samples[kWaveBars]{};
    music_audio_get_waveform(samples, kWaveBars);
    for (std::size_t index = 0; index < kWaveBars; ++index) {
      const int32_t value = std::abs(static_cast<int32_t>(samples[index]));
      levels[index] = static_cast<uint8_t>(value * 100 / 32768);
    }
  }
  if (std::memcmp(levels, s_wave_levels, sizeof(levels)) == 0)
    return;
  std::memcpy(s_wave_levels, levels, sizeof(levels));
  lv_obj_invalidate(s_waveform);
}

void updateRecordFilename(bool recording, bool cached_playing, bool music_playing) {
  // Recheck on stop as a failed WAV finalization can discard the file.
  if (recording != s_was_recording) {
    s_was_recording = recording;
    if (!record_audio_latest_path(s_record_path, sizeof(s_record_path)))
      s_record_path[0] = '\0';
    if (recording)
      s_deleting_current = false;
  }

  const char *name = "--";
  char playback[sizeof(s_record_path)];
  if (!recording && music_playing) {
    if (music_audio_current_path(playback, sizeof(playback)))
      name = playback;
  } else if (s_record_path[0] != '\0') {
    name = s_record_path;
  } else if (recording || cached_playing || record_audio_has_cached_recording()) {
    name = kCachedName;
  }
  const char *slash = std::strrchr(name, '/');
  setLabelIfChanged(s_filename_label, slash ? slash + 1 : name);
}

void updateRecordState() {
  if (s_record_status == nullptr || s_elapsed_label == nullptr)
    return;
  const bool recording = record_audio_is_recording();
  const bool paused = recording && record_audio_is_paused();
  const bool cached_playing = record_audio_is_playing();
  const bool music_paused = music_audio_is_paused();
  const bool music_playing = music_paused || music_audio_is_playing();
  const bool playing = cached_playing || music_playing;
  updateRecordFilename(recording, cached_playing, music_playing);
  const uint32_t duration = recording
                                ? record_audio_duration_ms()
                                : music_playing ? music_audio_position_ms()
                                                : record_audio_cached_duration_ms();
  if (s_elapsed_cs != duration / 10U) {
    s_elapsed_cs = duration / 10U;
    char elapsed[16]{};
    std::snprintf(elapsed, sizeof(elapsed), "%02lu:%02lu.%02lu",
                  static_cast<unsigned long>(duration / 60000U),
                  static_cast<unsigned long>((duration / 1000U) % 60U),
                  static_cast<unsigned long>(s_elapsed_cs % 100U));
    lv_label_set_text(s_elapsed_label, elapsed);
  }
  setLabelIfChanged(s_record_status, recording ? (paused ? "PAUSED" : "RECORDING")
                                               : playing ? "PLAYING" : "READY");
  const lv_opa_t opacity = recording && !paused ? LV_OPA_COVER : LV_OPA_30;
  if (lv_obj_get_style_bg_opa(s_record_status_dot, LV_PART_MAIN) != opacity)
    lv_obj_set_style_bg_opa(s_record_status_dot, opacity, 0);
  updateRecordMark(recording);
  updatePauseIcon(paused);
  if (!paused && !music_paused)
    updateWaveform(recording || cached_playing, music_playing);
}

void recordListPlay(std::size_t slot) {
  if (slot >= s_index.count || record_audio_is_recording())
    return;
  const RecordItem &item = s_index.items[slot];
  if (item.cached) {
    if (record_audio_is_playing())
      (void)record_audio_stop_cached_playback();
    else
      (void)record_audio_play_cached();
    return;
  }
  char current[192]{};
  if (music_audio_current_path(current, sizeof(current)) &&
      std::strcmp(current, item.path) == 0 &&
      (music_audio_is_playing() || music_audio_is_paused())) {
    music_audio_stop();
    return;
  }
  music_audio_stop();
  (void)music_audio_enter();
  (void)music_audio_play(item.path);
}

void removeRecordingFile(void *arg) {
  const auto *item = static_cast<const RecordItem *>(arg);
  s_delete_ok = std::remove(item->path) == 0;
  s_list_busy.store(false);
#ifndef FACTORY_UI_PREVIEW
  vTaskDelete(nullptr);
#endif
}

void finishRecordDelete() {
  s_list_state = ListState::ready;
  if (!s_delete_ok) {
    lv_obj_clear_flag(s_delete_error, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  auto *items = s_index.items.get();
  std::move(items + s_pending_slot + 1, items + s_index.count, items + s_pending_slot);
  --s_index.count;
  recordListUpdate(s_pending_slot);
  lv_obj_update_layout(s_recordings_list);
  lv_obj_readjust_scroll(s_recordings_list, LV_ANIM_OFF);
}

void recordListDelete(std::size_t slot) {
  if (slot >= s_index.count || record_audio_is_recording())
    return;
  lv_obj_add_flag(s_delete_error, LV_OBJ_FLAG_HIDDEN);
  const RecordItem &item = s_index.items[slot];
  if (item.cached) {
    s_delete_ok = record_audio_has_cached_recording() && record_audio_delete_cached();
    finishRecordDelete();
    return;
  }
  char current[192]{};
  if (music_audio_current_path(current, sizeof(current)) &&
      std::strcmp(current, item.path) == 0)
    music_audio_stop();
  s_list_state = ListState::deleting;
  s_deleting_current = std::strcmp(item.path, s_record_path) == 0;
  s_delete_item = item;
  s_list_busy.store(true);
#ifdef FACTORY_UI_PREVIEW
  removeRecordingFile(&s_delete_item);
#else
  if (xTaskCreate(removeRecordingFile, "record_delete", 4096, &s_delete_item, 4, nullptr) != pdPASS) {
    s_delete_ok = false;
    s_list_busy.store(false);
  }
#endif
}

void recordTimer(lv_timer_t *) {
  if (!s_page_active)
    return;
  // The delete may finish after the list was dismissed or reopened.
  if (s_deleting_current && !s_list_busy.load()) {
    if (s_delete_ok)
      s_record_path[0] = '\0';
    s_deleting_current = false;
  }
  pollRecordList();
  pollDurations();
  if (s_pending_action == PendingAction::play) {
    recordListPlay(s_pending_slot);
    s_pending_action = PendingAction::none;
  } else if (s_pending_action == PendingAction::remove && !s_probing) {
    recordListDelete(s_pending_slot);
    s_pending_action = PendingAction::none;
  }
  if (s_list_state == ListState::deleting && !s_list_busy.load())
    finishRecordDelete();
  if (s_list_state == ListState::hidden)
    updateRecordState();
}

void recordClicked(lv_event_t *event) {
  if (event == nullptr || lv_event_get_code(event) != LV_EVENT_CLICKED)
    return;
  if (record_audio_is_recording()) {
    (void)record_audio_stop();
  } else {
    if (music_audio_is_playing() || music_audio_is_paused())
      music_audio_stop();
    (void)record_audio_start();
  }
  updateRecordState();
}

void pauseClicked(lv_event_t *event) {
  if (event == nullptr || lv_event_get_code(event) != LV_EVENT_CLICKED ||
      !record_audio_is_recording())
    return;
  (void)record_audio_pause(!record_audio_is_paused());
  updateRecordState();
}

void closeRecordingsClicked(lv_event_t *event) {
  if (event == nullptr || lv_event_get_code(event) != LV_EVENT_CLICKED ||
      s_recordings_overlay == nullptr)
    return;
  lv_obj_add_flag(s_recordings_overlay, LV_OBJ_FLAG_HIDDEN);
  releaseRecordList();
  updateRecordState();
}

void recordingsClicked(lv_event_t *event) {
  if (event == nullptr || lv_event_get_code(event) != LV_EVENT_CLICKED)
    return;
  if (s_recordings_overlay == nullptr)
    createRecordingsCard(lv_obj_get_parent(lv_event_get_current_target_obj(event)));
  if (s_list_message == nullptr)
    return;
  requestRecordList();
  lv_obj_clear_flag(s_recordings_overlay, LV_OBJ_FLAG_HIDDEN);
}

void queueListAction(lv_event_t *event, PendingAction action) {
  if (s_list_state != ListState::ready || s_pending_action != PendingAction::none ||
      lv_event_get_code(event) != LV_EVENT_CLICKED)
    return;
  const auto row = reinterpret_cast<uintptr_t>(lv_event_get_user_data(event));
  s_pending_slot = s_row_index[row];
  s_pending_action = action;
}

void listPlayClicked(lv_event_t *event) {
  queueListAction(event, PendingAction::play);
}

void listDeleteClicked(lv_event_t *event) {
  queueListAction(event, PendingAction::remove);
}

void drawWaveform(lv_event_t *event) {
  lv_layer_t *layer = lv_event_get_layer(event);
  lv_area_t bounds;
  lv_obj_get_coords(lv_event_get_target_obj(event), &bounds);
  lv_draw_rect_dsc_t bar;
  lv_draw_rect_dsc_init(&bar);
  bar.radius = 2;
  bar.bg_color = lv_color_hex(BG_COLOR_WHITE);
  constexpr lv_coord_t gap = kWaveWidth / static_cast<lv_coord_t>(kWaveBars);
  for (std::size_t index = 0; index < kWaveBars; ++index) {
    const lv_coord_t height = 8 + s_wave_levels[index] * 76 / 100;
    const lv_coord_t x = bounds.x1 + static_cast<lv_coord_t>(index) * gap;
    const lv_coord_t y = bounds.y1 + (kWaveHeight - height) / 2;
    const lv_area_t area{x, y, x + 3, y + height - 1};
    bar.bg_opa = s_wave_levels[index] > 4 ? LV_OPA_COVER : LV_OPA_30;
    lv_draw_rect(layer, &bar, &area);
  }
}

void createWaveform(lv_obj_t *parent) {
  // One invalid area for all 45 bars, below LVGL's invalid area limit.
  std::memset(s_wave_levels, 0, sizeof(s_wave_levels));
  s_waveform = lv_obj_create(parent);
  lv_obj_remove_style_all(s_waveform);
  lv_obj_set_size(s_waveform, kWaveWidth, kWaveHeight);
  lv_obj_set_pos(s_waveform, kWaveLeft, kWaveTop);
  lv_obj_remove_flag(s_waveform, static_cast<lv_obj_flag_t>(
                                     LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
  lv_obj_add_event_cb(s_waveform, drawWaveform, LV_EVENT_DRAW_MAIN, nullptr);
}

void createRecordingsCard(lv_obj_t *parent) {
  s_recordings_overlay = page_ui_list_overlay(parent, "Recordings",
                                               closeRecordingsClicked,
                                               &s_recordings_list);
  if (s_recordings_overlay == nullptr || s_recordings_list == nullptr)
    return;

  lv_obj_t *card = lv_obj_get_parent(s_recordings_list);
  lv_obj_add_event_cb(s_recordings_list, recordListScroll, LV_EVENT_GET_SELF_SIZE, nullptr);
  lv_obj_add_event_cb(s_recordings_list, recordListScroll, LV_EVENT_SCROLL, nullptr);
  s_delete_error = recordLabel(card, "Unable to delete recording",
                               &lv_font_Inter_18pt_Regular_16, 20, 0, 460);
  lv_obj_align(s_delete_error, LV_ALIGN_BOTTOM_MID, 0, -20);
  lv_obj_add_flag(s_delete_error, LV_OBJ_FLAG_HIDDEN);
  s_list_message = recordLabel(s_recordings_list, "", &lv_font_Inter_18pt_Regular_16,
                               0, 12, 454, LV_OPA_70);
  for (std::size_t index = 0; index < kRecordRows; ++index) {
    lv_obj_t *row = page_ui_list_row(s_recordings_list, 454, kRowHeight);
    s_recording_rows[index] = row;
    s_recording_names[index] = recordLabel(row, "",
                                           &lv_font_Inter_18pt_Regular_16,
                                           14, 12, 230);
    lv_obj_set_style_text_align(s_recording_names[index], LV_TEXT_ALIGN_LEFT, 0);
    s_recording_durations[index] = recordLabel(
        row, "--:--", &lv_font_Inter_18pt_Regular_16, 250, 12, 64, LV_OPA_70);
    lv_obj_set_style_text_align(s_recording_durations[index], LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_t *play = recordImageButton(row, 354, 5, 42, &audio_play, nullptr);
    lv_obj_add_event_cb(play, listPlayClicked, LV_EVENT_CLICKED,
                        reinterpret_cast<void *>(static_cast<uintptr_t>(index)));
    lv_obj_t *remove = recordButton(row, 404, 5, 42, LV_OPA_20, nullptr);
    lv_obj_add_event_cb(remove, listDeleteClicked, LV_EVENT_CLICKED,
                        reinterpret_cast<void *>(static_cast<uintptr_t>(index)));
    lv_obj_t *trash = page_ui_label(remove, LV_SYMBOL_TRASH,
                                    &lv_font_Inter_18pt_Regular_24, BG_COLOR_WHITE);
    lv_obj_center(trash);
  }
}

void recordPageCreate(Page *page) {
  if (page == nullptr || page->root == nullptr)
    return;
  s_page_active = true;
  s_pending_action = PendingAction::none;
  s_elapsed_label = nullptr;
  s_record_status = nullptr;
  s_record_status_dot = nullptr;
  s_pause_icon = nullptr;
  s_record_icon = nullptr;
  s_volume_arc = nullptr;
  s_volume_label = nullptr;
  s_recordings_overlay = nullptr;
  s_recordings_list = nullptr;
  s_timer = nullptr;
  for (auto &row : s_recording_rows)
    row = nullptr;
  s_elapsed_cs = 0;

  lv_obj_t *root = page->root;
  lv_obj_remove_style_all(root);
  lv_obj_set_size(root, SCREEN_WIDTH, SCREEN_HEIGHT);
  lv_obj_set_style_pad_all(root, 0, 0);
  lv_obj_set_style_text_font(root, &lv_font_Inter_18pt_Regular_16, 0);
  lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_scrollbar_mode(root, LV_SCROLLBAR_MODE_OFF);
  page_ui_init_app(page);

  createVolume(root);

  recordLabel(root, "Record", &lv_font_Inter_18pt_ExtraBold_36,
              kPageCenter - 200, kTitleTop, 400);
  s_elapsed_label = recordLabel(root, "00:00.00", &lv_font_Inter_18pt_ExtraBold_72,
                                kPageCenter - 261, kElapsedTop, 552);
  lv_obj_t *status = recordInfoRow(root, kStatusTop);
  s_record_status_dot = recordInfoDot(status, 8, lv_color_hex(BG_COLOR_RED), LV_OPA_30);
  s_record_status = recordLabel(status, "READY", &lv_font_Inter_18pt_Regular_16,
                                0, 0, LV_SIZE_CONTENT);

  createWaveform(root);
  s_filename_label = recordLabel(root, "--", &lv_font_Inter_18pt_Regular_20,
                                 kPageCenter - 210, kFileNameTop, 420);
  lv_obj_t *list = recordImageButton(root, 0, 0, kSideButtonSize,
                                     &audio_queue_icon, recordingsClicked);
  lv_obj_align(list, LV_ALIGN_TOP_MID, -kSideButtonOffset,
               kControlCenterY - kSideButtonSize / 2);
  lv_obj_t *record = recordButton(root, 0, 0, kPrimaryButtonSize,
                                  LV_OPA_COVER, recordClicked);
  s_record_icon = recordMark(record);
  lv_obj_align(record, LV_ALIGN_TOP_MID, 0,
               kControlCenterY - kPrimaryButtonSize / 2);
  lv_obj_t *pause = recordImageButton(root, 0, 0, kSideButtonSize,
                                      &audio_suspend, pauseClicked,
                                      &s_pause_icon);
  lv_obj_align(pause, LV_ALIGN_TOP_MID, kSideButtonOffset,
               kControlCenterY - kSideButtonSize / 2);
  lv_obj_t *format = recordInfoRow(root, kFormatTop);
  // The bundled Inter subset does not include U+00B7.
  const char *fields[] = {"WAV", "48 kHz", "16 bit"};
  for (const char *field : fields) {
    if (lv_obj_get_child_count(format) != 0)
      recordInfoDot(format, 3, lv_color_hex(BG_COLOR_WHITE), LV_OPA_70);
    recordLabel(format, field, &lv_font_Inter_18pt_Regular_16,
                0, 0, LV_SIZE_CONTENT, LV_OPA_70);
  }
  (void)record_audio_enable_capture();
  s_timer = lv_timer_create(recordTimer, 100, nullptr);
  updateRecordState();
}

void recordPageDestroy(Page *) {
  s_page_active = false;
  releaseRecordList();
  s_list_message = nullptr;
  s_delete_error = nullptr;
  s_recordings_list = nullptr;
  s_waveform = nullptr;
  if (s_timer != nullptr)
    lv_timer_del(s_timer);
  s_timer = nullptr;
  (void)record_audio_stop_cached_playback();
  music_audio_stop();
  record_audio_clear_cache();
  (void)record_audio_disable_capture();
  (void)music_audio_leave();
  s_elapsed_label = nullptr;
  s_filename_label = nullptr;
  s_record_path[0] = '\0';
  s_was_recording = false;
  s_deleting_current = false;
  s_record_status = nullptr;
  s_record_status_dot = nullptr;
  s_pause_icon = nullptr;
  s_record_icon = nullptr;
  s_volume_arc = nullptr;
  s_volume_label = nullptr;
  s_recordings_overlay = nullptr;
  for (auto &row : s_recording_rows)
    row = nullptr;
}

void recordPageLeave(Page *) { (void)ui_page_destroy(PAGE_RECORD); }

void registerRecordPage() {
  Page page{};
  page.id = PAGE_RECORD;
  page.name = "record";
  page.on_create = recordPageCreate;
  page.on_destroy = recordPageDestroy;
  page.on_leave = recordPageLeave;
  page.on_gesture = page_ui_back_gesture;
  (void)ui_page_register(&page);
}
} // namespace
} // namespace factory::ui

extern "C" void record_page_register(void) {
  factory::ui::registerRecordPage();
}
