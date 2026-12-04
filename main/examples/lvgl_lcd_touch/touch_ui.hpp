#pragma once
#include <lvgl.h>
// Shared by the firmware display port and the desktop simulator.
namespace lvgl_touch {
inline lv_obj_t *create_ui() {
  auto *screen = lv_screen_active();
  lv_obj_set_style_bg_color(screen, lv_color_hex(0xF1F3F5), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
  auto *label = lv_label_create(screen);
  if (!label)
    return nullptr;
  lv_label_set_text(label, "X: ---  Y: ---");
  lv_obj_set_style_text_color(label, lv_color_hex(0x111827), LV_PART_MAIN);
  lv_obj_set_style_text_font(label, &lv_font_montserrat_24, LV_PART_MAIN);
  lv_obj_align(label, LV_ALIGN_TOP_LEFT, 16, 16);
  return label;
}
inline void update_coordinate(lv_obj_t *label, unsigned x, unsigned y) {
  if (label)
    lv_label_set_text_fmt(label, "X: %u  Y: %u", x, y);
}
} // namespace lvgl_touch
