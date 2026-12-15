#include "page_common.h"
#include "../assets/image/app_icons.h"
#include "../../services/camera_control.h"

#ifndef FACTORY_UI_PREVIEW
#include "../core/camera_preview_blit.hpp"
#include <esp_heap_caps.h>
#endif
#include <cstring>

namespace factory::ui {
namespace {

lv_obj_t *s_gallery{};
lv_obj_t *s_preview_image{};
lv_timer_t *s_preview_timer{};
lv_obj_t *s_fps{};
uint8_t *s_preview_front{};
lv_image_dsc_t s_preview_dsc{};
bool s_camera_entered{};
bool s_flip{}, s_saving{};
lv_obj_t *s_status{};
uint32_t s_status_tick{};
lv_obj_t *s_heading{}, *s_prev{}, *s_next{};
struct Tile {
    lv_obj_t *image;
    lv_obj_t *icon;
    lv_image_dsc_t descriptor;
};
Tile s_tiles[CAMERA_PAGE_SIZE]{};
size_t s_page{};
int s_displayed{-1};
constexpr int kPhotoWidth = 512, kPhotoHeight = 288;
struct PhotoView {
    lv_obj_t *overlay, *heading, *image, *message, *details, *modified;
    lv_image_dsc_t descriptor;
    bool loading;
};
PhotoView s_photo{};

constexpr uint16_t kPreviewWidth = 720;
constexpr uint16_t kPreviewHeight = 400;
constexpr size_t kPreviewBytes = static_cast<size_t>(kPreviewWidth) *
                                  kPreviewHeight * sizeof(uint16_t);

lv_obj_t *label(lv_obj_t *parent, const char *text, const lv_font_t *font,
                lv_coord_t x, lv_coord_t y, lv_coord_t width = 300,
                lv_opa_t opa = LV_OPA_COVER) {
    lv_obj_t *obj = page_ui_label(parent, text, font, BG_COLOR_WHITE);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_width(obj, width);
    lv_obj_set_style_text_align(obj, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_opa(obj, opa, 0);
    return obj;
}

lv_obj_t *imageCircleButton(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                            lv_coord_t size, const lv_image_dsc_t *source,
                            lv_event_cb_t cb = nullptr) {
    lv_obj_t *button = lv_obj_create(parent);
    lv_obj_remove_style_all(button);
    lv_obj_set_size(button, size, size);
    lv_obj_set_pos(button, x, y);
    lv_obj_set_style_radius(button, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(UI_COLOR_CAMERA_CONTROL), 0);
    lv_obj_set_style_bg_opa(button, static_cast<lv_opa_t>(64), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(BG_COLOR_WHITE), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(button, LV_OPA_50, LV_STATE_PRESSED);
    lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_SCROLLABLE);
    if (cb) lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, nullptr);

    lv_obj_t *icon = lv_image_create(button);
    lv_image_set_src(icon, source);
    lv_image_set_scale(icon, LV_SCALE_NONE);
    lv_obj_center(icon);
    lv_obj_remove_flag(icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(icon, LV_OBJ_FLAG_GESTURE_BUBBLE);
    return button;
}

void showStatus(const char *text) {
    lv_label_set_text(s_status, text);
    s_status_tick = lv_tick_get();
}

void captureClicked(lv_event_t *) {
#ifndef FACTORY_UI_PREVIEW
    if (!s_camera_entered || s_saving) return;
    s_saving = camera_control_capture_photo(nullptr, 0, s_flip);
    showStatus(s_saving ? "Saving..." : "Capture failed");
#endif
}

void flipClicked(lv_event_t *) {
#ifndef FACTORY_UI_PREVIEW
    if (!s_camera_entered) return;
    s_flip = !s_flip;
    camera_control_preview_configure(true, s_flip);
#endif
}

void refreshGallery();

#ifndef FACTORY_UI_PREVIEW
lv_display_t *s_display{};
uint32_t s_fps_tick{}, s_fps_frames{};
bool s_frame_pending{};

void resetFps() {
    s_fps_tick = lv_tick_get();
    s_fps_frames = 0;
    s_frame_pending = false;
    lv_label_set_text(s_fps, "-- FPS");
}

void previewDisplayEvent(lv_event_t *event) {
    if (lv_event_get_code(event) == LV_EVENT_REFR_START) {
        // Take the latest complete frame only when LVGL is about to draw.
        s_frame_pending = false;
        if (!lv_obj_has_flag(s_gallery, LV_OBJ_FLAG_HIDDEN) ||
            !camera_control_preview_take_frame(&s_preview_front)) return;
        s_preview_dsc.data = s_preview_front;
        s_frame_pending = lv_obj_invalidate(s_preview_image) == LV_RESULT_OK;
    } else if (s_frame_pending && lv_display_flush_is_last(s_display)) {
        // Multiple dirty areas can share a single framebuffer submission.
        s_frame_pending = false;
        ++s_fps_frames;
    }
}

void setPhotoImage(lv_obj_t *image, lv_image_dsc_t &dsc, const uint16_t *pixels,
                   uint16_t width, uint16_t height) {
    dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    dsc.header.w = width;
    dsc.header.h = height;
    dsc.header.stride = width * sizeof(uint16_t);
    dsc.data_size = dsc.header.stride * height;
    dsc.data = reinterpret_cast<const uint8_t *>(pixels);
    lv_image_set_src(image, &dsc);
}

void refreshPhoto() {
    camera_photo_t photo{};
    if (!s_photo.loading || !camera_photo_poll(&photo)) return;
    s_photo.loading = false;
    lv_label_set_text(s_photo.heading, photo.name);
    if (!photo.pixels) {
        lv_label_set_text(s_photo.message, "Unable to read photo");
        return;
    }
    lv_obj_add_flag(s_photo.message, LV_OBJ_FLAG_HIDDEN);
    setPhotoImage(s_photo.image, s_photo.descriptor, photo.pixels, photo.width, photo.height);
    lv_obj_align(s_photo.image, LV_ALIGN_CENTER, 0, -6);
    lv_label_set_text_fmt(s_photo.details, "JPEG    %u x %u px    %u KB",
                          unsigned(photo.original_width), unsigned(photo.original_height),
                          unsigned((photo.bytes + 1023ULL) / 1024));
    lv_label_set_text_fmt(s_photo.modified, "Modified   %s",
                          photo.modified[0] ? photo.modified : "Unknown");
}
#endif

void refreshPreview(lv_timer_t *) {
#ifndef FACTORY_UI_PREVIEW
    if (s_saving) {
        const int result = camera_control_capture_status(nullptr, 0);
        if (result) {
            s_saving = false;
            showStatus(result > 0 ? "Photo saved" : "Save failed - check SD card");
        }
    } else if (s_camera_entered && lv_tick_elaps(s_status_tick) > 2200 &&
               lv_label_get_text(s_status)[0]) {
        showStatus("");
    }
    if (!lv_obj_has_flag(s_photo.overlay, LV_OBJ_FLAG_HIDDEN)) {
        refreshPhoto();
        return;
    }
    if (!lv_obj_has_flag(s_gallery, LV_OBJ_FLAG_HIDDEN)) {
        refreshGallery();
        return;
    }
    if (!s_display) return;
    if (camera_control_preview_ready())
        lv_timer_resume(lv_display_get_refr_timer(s_display));
    const uint32_t now = lv_tick_get();
    const uint32_t elapsed = now - s_fps_tick;
    if (elapsed >= 1000) {
        const unsigned tenths = (uint64_t(s_fps_frames) * 10000 + elapsed / 2) / elapsed;
        lv_label_set_text_fmt(s_fps, "%u.%u FPS", tenths / 10, tenths % 10);
        s_fps_tick = now;
        s_fps_frames = 0;
    }
#endif
}

bool startPreview() {
#ifndef FACTORY_UI_PREVIEW
    s_preview_front = camera_alloc_preview(kPreviewBytes);
    if (s_preview_front == nullptr) return false;
    std::memset(s_preview_front, 0, kPreviewBytes);

    s_preview_dsc = {};
    s_preview_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_preview_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_preview_dsc.header.w = kPreviewWidth;
    s_preview_dsc.header.h = kPreviewHeight;
    s_preview_dsc.header.stride = kPreviewWidth * sizeof(uint16_t);
    s_preview_dsc.data_size = kPreviewBytes;
    s_preview_dsc.data = s_preview_front;
    if (!camera_control_preview_start(kPreviewWidth, kPreviewHeight, s_flip,
                                      s_preview_front)) {
        heap_caps_free(s_preview_front);
        s_preview_front = nullptr;
        s_preview_dsc = {};
        return false;
    }
    return true;
#else
    return false;
#endif
}

void clearGallery() {
    for (auto &tile : s_tiles) {
        lv_image_set_src(tile.image, nullptr);
        tile.descriptor = {};
        lv_label_set_text(tile.icon, LV_SYMBOL_IMAGE);
        lv_obj_add_flag(tile.icon, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_add_flag(s_prev, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_next, LV_OBJ_FLAG_HIDDEN);
    s_displayed = -1;
#ifndef FACTORY_UI_PREVIEW
    camera_gallery_close();
#endif
}

void loadPage(size_t page) {
    clearGallery();
    s_page = page;
#ifndef FACTORY_UI_PREVIEW
    lv_label_set_text(s_heading, camera_gallery_open(page) ? "Loading..." : "Gallery unavailable");
#else
    lv_label_set_text(s_heading, "No photos");
#endif
}

#ifndef FACTORY_UI_PREVIEW
void refreshGallery() {
    camera_gallery_t gallery{};
    const int ready = camera_gallery_poll(&gallery);
    if (ready <= s_displayed) return;
    if (s_displayed < 0) {
        if (gallery.unavailable) lv_label_set_text(s_heading, "SD unavailable");
        else if (!gallery.pages) lv_label_set_text(s_heading, "No photos");
        else if (s_page >= gallery.pages) return loadPage(gallery.pages - 1);
        else if (gallery.pages == 1) lv_label_set_text(s_heading, "Photos");
        else lv_label_set_text_fmt(s_heading, "%u / %u", unsigned(s_page + 1), unsigned(gallery.pages));
        if (s_page && gallery.pages) lv_obj_clear_flag(s_prev, LV_OBJ_FLAG_HIDDEN);
        if (s_page + 1 < gallery.pages) lv_obj_clear_flag(s_next, LV_OBJ_FLAG_HIDDEN);
        for (size_t i = 0; i < gallery.count; ++i)
            lv_obj_clear_flag(s_tiles[i].icon, LV_OBJ_FLAG_HIDDEN);
        s_displayed = 0;
    }
    for (; s_displayed < ready; ++s_displayed) {
        auto &tile = s_tiles[s_displayed];
        if (!gallery.pixels[s_displayed]) {
            lv_label_set_text(tile.icon, LV_SYMBOL_WARNING);
            continue;
        }
        lv_obj_add_flag(tile.icon, LV_OBJ_FLAG_HIDDEN);
        setPhotoImage(tile.image, tile.descriptor, gallery.pixels[s_displayed],
                      CAMERA_THUMB_WIDTH, CAMERA_THUMB_HEIGHT);
        lv_obj_center(tile.image);
    }
}
#endif

void closePhoto(lv_event_t *) {
    lv_obj_add_flag(s_photo.overlay, LV_OBJ_FLAG_HIDDEN);
    s_photo.loading = false;
    lv_image_set_src(s_photo.image, nullptr);
    s_photo.descriptor = {};
#ifndef FACTORY_UI_PREVIEW
    camera_photo_close();
#endif
}

void photoClicked(lv_event_t *event) {
#ifndef FACTORY_UI_PREVIEW
    auto *slot = static_cast<Tile *>(lv_event_get_user_data(event));
    if (!slot->descriptor.data) return;
    s_photo.loading = camera_photo_open(slot - s_tiles, kPhotoWidth, kPhotoHeight);
    lv_label_set_text(s_photo.heading, "Photo");
    lv_label_set_text(s_photo.message, s_photo.loading ? "Loading..." : "Photo unavailable");
    lv_obj_clear_flag(s_photo.message, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_photo.details, "");
    lv_label_set_text(s_photo.modified, "");
    lv_obj_clear_flag(s_photo.overlay, LV_OBJ_FLAG_HIDDEN);
#endif
}

void closeGallery(lv_event_t *) {
    closePhoto(nullptr);
    lv_obj_add_flag(s_gallery, LV_OBJ_FLAG_HIDDEN);
    clearGallery();
#ifndef FACTORY_UI_PREVIEW
    if (s_camera_entered) {
        resetFps();
        lv_obj_remove_flag(s_fps, LV_OBJ_FLAG_HIDDEN);
        camera_control_preview_configure(true, s_flip);
    }
#endif
}

void galleryClicked(lv_event_t *) {
    lv_obj_add_flag(s_fps, LV_OBJ_FLAG_HIDDEN);
#ifndef FACTORY_UI_PREVIEW
    if (s_camera_entered) camera_control_preview_configure(false, s_flip);
#endif
    lv_obj_clear_flag(s_gallery, LV_OBJ_FLAG_HIDDEN);
    loadPage(0);
}

void createGallery(lv_obj_t *root) {
    lv_obj_t *card;
    s_gallery = page_ui_card_overlay(root, "Photos", 500, 420,
                                     closeGallery, closeGallery, &card, &s_heading);
    s_prev = page_ui_list_row(card, 52, 48);
    s_next = page_ui_list_row(card, 52, 48);
    lv_obj_set_pos(s_prev, 96, 12);
    lv_obj_set_pos(s_next, 350, 12);
    label(s_prev, LV_SYMBOL_PREV, &lv_font_montserrat_24, 0, 9, 50);
    label(s_next, LV_SYMBOL_NEXT, &lv_font_montserrat_24, 0, 9, 50);
    lv_obj_add_event_cb(s_prev, [](lv_event_t *) {
        if (s_page) loadPage(s_page - 1);
    }, LV_EVENT_CLICKED, nullptr);
    lv_obj_add_event_cb(s_next, [](lv_event_t *) {
        loadPage(s_page + 1);
    }, LV_EVENT_CLICKED, nullptr);
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            lv_obj_t *tile = page_ui_list_row(card, 146, 98);
            lv_obj_set_pos(tile, 20 + col * 156, 80 + row * 110);
            auto &slot = s_tiles[row * 3 + col];
            lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(tile, photoClicked, LV_EVENT_CLICKED, &slot);
            slot.image = lv_image_create(tile);
            lv_obj_remove_flag(slot.image, LV_OBJ_FLAG_CLICKABLE);
            slot.icon = label(tile, LV_SYMBOL_IMAGE, &lv_font_montserrat_24,
                              0, 34, 144, LV_OPA_70);
        }
    }

    lv_obj_t *photoCard;
    s_photo.overlay = page_ui_card_overlay(root, "Photo", 544, 444, closePhoto,
                                          closeGallery, &photoCard, &s_photo.heading);
    s_photo.image = lv_image_create(photoCard);
    s_photo.message = label(photoCard, "", &lv_font_Inter_18pt_Regular_20, 16, 202, kPhotoWidth);
    s_photo.details = label(photoCard, "", &lv_font_Inter_18pt_Regular_20, 16, 370, kPhotoWidth);
    s_photo.modified = label(photoCard, "", &lv_font_Inter_18pt_Regular_16,
                             16, 402, kPhotoWidth, LV_OPA_80);
}

void cameraCreate(Page *page) {
    if (!page || !page->root) return;
    s_gallery = nullptr;
    s_preview_image = nullptr;
    s_preview_timer = nullptr;
    s_preview_front = nullptr;
    s_preview_dsc = {};
    s_camera_entered = false;
    s_flip = s_saving = false;
    lv_obj_t *root = page->root;
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, 720, 720);
    page_ui_init_app(page);
    label(root, "Camera", &lv_font_Inter_18pt_ExtraBold_36, 170, 38, 380);
    s_fps = label(root, "-- FPS", &lv_font_Inter_18pt_Regular_16, 170, 87, 380, LV_OPA_90);

    lv_obj_t *preview = page_ui_panel(root, 0, 116, 720, kPreviewHeight, BG_COLOR_DARK_TEAL);
    lv_obj_set_style_radius(preview, 0, 0);
    lv_obj_set_style_bg_opa(preview, static_cast<lv_opa_t>(89), 0);
    s_preview_image = lv_image_create(root);
    lv_obj_set_size(s_preview_image, kPreviewWidth, kPreviewHeight);
    lv_obj_set_pos(s_preview_image, 0, 116);
    lv_obj_remove_flag(s_preview_image, static_cast<lv_obj_flag_t>(
                                           LV_OBJ_FLAG_CLICKABLE |
                                           LV_OBJ_FLAG_SCROLLABLE));

    s_status = label(root, "", &lv_font_Inter_18pt_Regular_16, 170, 520, 380);
    lv_obj_t *photo = label(root, "PHOTO", &lv_font_Inter_18pt_Regular_16, 300, 540, 120);
    lv_obj_set_style_text_color(photo, lv_color_hex(BG_COLOR_WHITE), 0);
    lv_obj_t *photoUnderline = lv_obj_create(root);
    lv_obj_remove_style_all(photoUnderline);
    lv_obj_set_size(photoUnderline, 88, 2);
    lv_obj_set_pos(photoUnderline, 316, 570);
    lv_obj_set_style_radius(photoUnderline, 1, 0);
    lv_obj_set_style_bg_color(photoUnderline, lv_color_hex(BG_COLOR_WHITE), 0);
    lv_obj_set_style_bg_opa(photoUnderline, LV_OPA_COVER, 0);
    lv_obj_remove_flag(photoUnderline, static_cast<lv_obj_flag_t>(
                                          LV_OBJ_FLAG_CLICKABLE |
                                          LV_OBJ_FLAG_SCROLLABLE));

    imageCircleButton(root, 190, 607, 58, &picture, galleryClicked);
    lv_obj_t *shutterRing = lv_obj_create(root);
    lv_obj_remove_style_all(shutterRing);
    lv_obj_set_size(shutterRing, 102, 102);
    lv_obj_set_pos(shutterRing, 309, 585);
    lv_obj_set_style_radius(shutterRing, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(shutterRing, 4, 0);
    lv_obj_set_style_border_color(shutterRing, lv_color_hex(BG_COLOR_WHITE), 0);
    lv_obj_set_style_bg_opa(shutterRing, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(shutterRing, static_cast<lv_obj_flag_t>(
                                            LV_OBJ_FLAG_CLICKABLE |
                                            LV_OBJ_FLAG_SCROLLABLE));
    lv_obj_t *shutter = lv_obj_create(root);
    lv_obj_remove_style_all(shutter);
    lv_obj_set_size(shutter, 86, 86);
    lv_obj_set_pos(shutter, 317, 593);
    lv_obj_set_style_radius(shutter, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(shutter, 4, 0);
    lv_obj_set_style_border_color(shutter, lv_color_hex(BG_COLOR_WHITE), 0);
    lv_obj_set_style_bg_color(shutter, lv_color_hex(BG_COLOR_WHITE), 0);
    lv_obj_set_style_bg_opa(shutter, LV_OPA_COVER, 0);
    lv_obj_add_flag(shutter, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(shutter, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_opa(shutter, LV_OPA_50, LV_STATE_PRESSED);
    lv_obj_add_event_cb(shutter, captureClicked, LV_EVENT_CLICKED, nullptr);
    imageCircleButton(root, 472, 607, 58, &filp, flipClicked);
    createGallery(root);

#ifndef FACTORY_UI_PREVIEW
    s_camera_entered = camera_control_enter();
    if (s_camera_entered && startPreview()) {
        lv_image_set_src(s_preview_image, &s_preview_dsc);
        camera_blit::enable(&s_preview_dsc);
        lv_obj_add_event_cb(s_preview_image, camera_blit::opaque_cover_check,
                            LV_EVENT_COVER_CHECK, nullptr);
        resetFps();
        s_display = lv_obj_get_display(s_preview_image);
        lv_display_add_event_cb(s_display, previewDisplayEvent, LV_EVENT_REFR_START, nullptr);
        lv_display_add_event_cb(s_display, previewDisplayEvent, LV_EVENT_FLUSH_FINISH, nullptr);
    } else if (s_camera_entered) {
        (void)camera_control_leave();
        s_camera_entered = false;
    }
    if (!s_camera_entered) showStatus("Camera unavailable");
    s_preview_timer = lv_timer_create(refreshPreview, 16, nullptr);
#endif
}

void cameraDestroy(Page *) {
    if (s_preview_timer != nullptr) {
        lv_timer_del(s_preview_timer);
        s_preview_timer = nullptr;
    }
#ifndef FACTORY_UI_PREVIEW
    if (s_display) {
        lv_display_remove_event_cb_with_user_data(s_display, previewDisplayEvent, nullptr);
        s_display = nullptr;
        camera_blit::disable();
    }
    camera_gallery_close();
    if (s_camera_entered) {
        (void)camera_control_leave();
        s_camera_entered = false;
    }
    heap_caps_free(s_preview_front);
#endif
    s_preview_front = nullptr;
    s_preview_dsc = {};
    s_preview_image = nullptr;
    s_fps = nullptr;
    s_gallery = nullptr;
    s_status = s_heading = s_prev = s_next = nullptr;
    s_photo = {};
    for (auto &tile : s_tiles) tile = {};
}
void cameraLeave(Page *) { (void)ui_page_destroy(PAGE_CAMERA); }

} // namespace
} // namespace factory::ui

extern "C" void camera_page_register(void) {
    Page page{};
    page.id = PAGE_CAMERA;
    page.name = "camera";
    page.on_create = factory::ui::cameraCreate;
    page.on_destroy = factory::ui::cameraDestroy;
    page.on_leave = factory::ui::cameraLeave;
    page.on_gesture = page_ui_back_gesture;
    (void)ui_page_register(&page);
}
