#include "libs/tjpgd/tjpgd.h"
#include "page_common.h"
#include <ui/core/camera_preview_blit.hpp>
#include <app/services/camera_control.h>
#include <dirent.h>
#include <errno.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <vector>

#define CAMERA_GALLERY_SLOTS 9
#define CAMERA_GALLERY_THUMB_WIDTH 196
#define CAMERA_GALLERY_THUMB_HEIGHT 110

#define CAMERA_WIDTH 720
#define CAMERA_HEIGHT 720
#define CAMERA_MARGIN 40
#define CAMERA_BOTTOM_MARGIN PAGE_UI_BOTTOM_MARGIN
#define CAMERA_CYBER_BG CYBER_BG
#define CAMERA_CYBER_PANEL CYBER_PANEL
#define CAMERA_CYBER_GREEN CYBER_GREEN
#define CAMERA_CYBER_CYAN CYBER_CYAN
#define CAMERA_CYBER_YELLOW CYBER_YELLOW
#define CAMERA_CYBER_MAGENTA CYBER_MAGENTA
#define CAMERA_CYBER_TEXT CYBER_TEXT
#define CAMERA_CYBER_MUTED CYBER_MUTED
#define CAMERA_CYBER_GRID CYBER_GRID

static lv_obj_t *s_camera_live;
static lv_obj_t *s_camera_status;
static lv_obj_t *s_camera_capture;
static lv_obj_t *s_camera_resolution;
static lv_obj_t *s_camera_fps;
static lv_obj_t *s_camera_image;
static lv_obj_t *s_camera_preview_container;
static lv_obj_t *s_camera_thumbnail;
static lv_obj_t *s_camera_photo_preview;
static lv_obj_t *s_camera_flip_button;
static page_ui_header_t s_camera_header;
enum class CameraView { Live, Gallery, Photo, DeleteConfirm };
static CameraView s_camera_view = CameraView::Live;
static lv_obj_t *s_camera_gallery;
static lv_obj_t *s_camera_gallery_tiles[CAMERA_GALLERY_SLOTS];
static lv_obj_t *s_camera_gallery_images[CAMERA_GALLERY_SLOTS];
static lv_obj_t *s_camera_gallery_labels[CAMERA_GALLERY_SLOTS];
static lv_obj_t *s_camera_gallery_placeholders[CAMERA_GALLERY_SLOTS];
static lv_obj_t *s_camera_gallery_count;
static lv_obj_t *s_camera_gallery_empty;
static lv_obj_t *s_camera_gallery_previous;
static lv_obj_t *s_camera_gallery_next;
static lv_obj_t *s_camera_photo_name;
static lv_obj_t *s_camera_photo_status;
static lv_obj_t *s_camera_delete_button;
static lv_obj_t *s_camera_delete_confirm;
static lv_obj_t *s_camera_delete_name;
static lv_obj_t *s_camera_delete_status;
static size_t s_camera_gallery_page;
static size_t s_camera_gallery_next_slot;
static unsigned s_camera_gallery_generation;
static uint16_t *s_camera_gallery_pixels[CAMERA_GALLERY_SLOTS];
static lv_image_dsc_t s_camera_gallery_dsc[CAMERA_GALLERY_SLOTS];
static lv_timer_t *s_camera_frame_timer;
static uint32_t s_camera_fps_tick;
static uint32_t s_camera_fps_frames;
static bool s_camera_capture_pending;
static bool s_camera_flip_180 = true;
static uint8_t *s_camera_pixels;
static struct {
    int64_t start_us, total_us, max_us;
    int64_t render_start, submit_start, wait_start;
    int64_t render_us, submit_us, wait_us;
    int64_t render_nested_us;
    int64_t total_render_us, total_submit_us, total_wait_us;
    unsigned samples;
} s_camera_refresh_timing;
static uint16_t *s_camera_thumb_pixels;
static uint16_t *s_camera_preview_pixels;
static lv_image_dsc_t s_camera_frame_dsc;
static lv_image_dsc_t s_camera_thumb_dsc;
static lv_image_dsc_t s_camera_preview_dsc;
static std::vector<std::string> s_camera_photo_paths;
static size_t s_camera_photo_count;
static std::string s_camera_selected_path;
static std::string s_camera_recent_path;
static bool s_camera_photo_pending;
static bool s_camera_recent_pending;
static bool s_camera_delete_pending;
static bool s_camera_active;
static lv_obj_t *s_camera_preview_image;

#define CAMERA_PREVIEW_WIDTH (CAMERA_WIDTH - CAMERA_MARGIN * 2)
#define CAMERA_PREVIEW_HEIGHT 360

static const char *TAG = "factory_camera_ui";

static bool camera_scan_photos(void)
{
    s_camera_photo_paths.clear();
    s_camera_photo_count = 0U;
    DIR *directory = opendir(FACTORY_UI_STORAGE_ROOT "/camera");
    if (directory == NULL)
        return false;
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL)
    {
        const char *name = entry->d_name;
        const char *extension = strrchr(name, '.');
        if (extension == NULL ||
            (strcasecmp(extension, ".JPG") != 0 && strcasecmp(extension, ".JPEG") != 0) ||
            page_ui_entry_is_directory(FACTORY_UI_STORAGE_ROOT "/camera", name))
            continue;
        s_camera_photo_paths.emplace_back(std::string(FACTORY_UI_STORAGE_ROOT "/camera/") + name);
    }
    closedir(directory);
    std::sort(s_camera_photo_paths.begin(), s_camera_photo_paths.end(), std::greater<std::string>());
    s_camera_photo_count = s_camera_photo_paths.size();
    return true;
}

enum class CameraDecodeKind { Recent, Gallery, Photo };
struct CameraDecodeJob
{
    std::string path;
    CameraDecodeKind kind;
    size_t slot = 0U;
    unsigned generation = 0U;
    uint16_t width;
    uint16_t height;
    uint16_t *pixels = nullptr;
    bool ok = false;
    std::atomic<bool> cancelled{false};
    std::atomic<bool> done{false};
    ~CameraDecodeJob() { heap_caps_free(pixels); }
};
// Each worker owns its path and buffer. Leaving/reopening the page can safely
// discard a job without freeing memory still used by the decoder.
static std::shared_ptr<CameraDecodeJob> s_camera_job;

typedef struct {
    FILE *file;
    uint32_t source_width;
    uint32_t source_height;
    uint16_t *destination;
    uint32_t destination_width;
    uint32_t destination_height;
    const std::atomic<bool> *cancelled;
} camera_jpeg_context_t;

static size_t camera_jpeg_input(JDEC *decoder, uint8_t *buffer, size_t size)
{
    camera_jpeg_context_t *context = static_cast<camera_jpeg_context_t *>(decoder->device);
    if (buffer == NULL)
        return fseek(context->file, (long)size, SEEK_CUR) == 0U ? size : 0U;
    return fread(buffer, 1, size, context->file);
}

static int camera_jpeg_output(JDEC *decoder, void *bitmap, JRECT *rect)
{
    camera_jpeg_context_t *context = static_cast<camera_jpeg_context_t *>(decoder->device);
    if (context->cancelled->load())
        return 0;
    const uint8_t *source = static_cast<const uint8_t *>(bitmap);
    const uint32_t block_width = (uint32_t)rect->right - rect->left + 1U;
    const uint32_t destination_left = ((uint32_t)rect->left * context->destination_width +
                                       context->source_width - 1U) /
                                      context->source_width;
    const uint32_t destination_right = (((uint32_t)rect->right + 1U) *
                                         context->destination_width + context->source_width - 1U) /
                                        context->source_width;
    const uint32_t destination_top = ((uint32_t)rect->top * context->destination_height +
                                      context->source_height - 1U) /
                                     context->source_height;
    const uint32_t destination_bottom = (((uint32_t)rect->bottom + 1U) *
                                         context->destination_height + context->source_height - 1U) /
                                        context->source_height;
    for (uint32_t y = destination_top; y < destination_bottom &&
                                       y < context->destination_height; ++y)
    {
        const uint32_t source_y = y * context->source_height / context->destination_height;
        for (uint32_t x = destination_left; x < destination_right &&
                                           x < context->destination_width; ++x)
        {
            const uint32_t source_x = x * context->source_width / context->destination_width;
            const uint8_t *pixel = source + (((source_y - rect->top) * block_width +
                                             source_x - rect->left) * 3U);
            /* TJpgDec emits pixels as BGR888 (see JD_FORMAT conversion). */
            context->destination[y * context->destination_width + x] =
                (uint16_t)(((pixel[2] >> 3U) << 11U) |
                           ((pixel[1] >> 2U) << 5U) |
                           (pixel[0] >> 3U));
        }
    }
    return 1;
}

static bool camera_load_jpeg(CameraDecodeJob &job)
{
    const char *path = job.path.c_str();
    uint16_t *destination = job.pixels;
    if (destination == NULL)
        return false;
    FILE *file = fopen(path, "rb");
    if (file == NULL)
    {
        ESP_LOGW(TAG, "open jpeg failed path=%s errno=%d", path, errno);
        return false;
    }
    uint8_t *work = static_cast<uint8_t *>(malloc(4096U));
    if (work == NULL)
    {
        fclose(file);
        return false;
    }
    memset(destination, 0, (size_t)job.width * job.height *
                           sizeof(uint16_t));
    camera_jpeg_context_t context{};
    context.file = file;
    context.destination = destination;
    context.destination_width = job.width;
    context.destination_height = job.height;
    context.cancelled = &job.cancelled;
    JDEC decoder;
    JRESULT prepared = jd_prepare(&decoder, camera_jpeg_input, work, 4096U, &context);
    if (prepared != JDR_OK)
    {
        ESP_LOGW(TAG, "jpeg prepare failed path=%s result=%d", path, prepared);
        free(work);
        fclose(file);
        return false;
    }
    context.source_width = decoder.width;
    context.source_height = decoder.height;
    JRESULT decoded = jd_decomp(&decoder, camera_jpeg_output, 0U);
    if (decoded != JDR_OK && decoded != JDR_INTR)
    {
        const long failure_offset = ftell(file);
        const int io_error = ferror(file);
        unsigned end_marker = 0U;
        long file_size = -1;
        if (fseek(file, 0, SEEK_END) == 0)
        {
            file_size = ftell(file);
            if (file_size >= 2 && fseek(file, -2, SEEK_END) == 0)
            {
                unsigned char tail[2]{};
                if (fread(tail, 1, 2, file) == 2) end_marker = (unsigned(tail[0]) << 8U) | tail[1];
            }
        }
        ESP_LOGW(TAG, "jpeg diagnostic offset=%ld bytes=%ld io_error=%d tail=%04x (EOI=ffd9)",
                 failure_offset, file_size, io_error, end_marker);
    }
    free(work);
    fclose(file);
    if (decoded != JDR_OK)
        ESP_LOGW(TAG, "jpeg decode failed path=%s result=%d size=%ux%u",
                 path, decoded, decoder.width, decoder.height);
    return decoded == JDR_OK;
}

static const char *camera_filename(const std::string &path)
{
    const char *name = strrchr(path.c_str(), '/');
    return name == NULL ? path.c_str() : name + 1;
}

static void camera_image_descriptor(lv_image_dsc_t &descriptor, uint16_t *pixels,
                                    uint16_t width, uint16_t height)
{
    descriptor = {};
    descriptor.header.magic = LV_IMAGE_HEADER_MAGIC;
    descriptor.header.cf = LV_COLOR_FORMAT_RGB565;
    descriptor.header.w = width;
    descriptor.header.h = height;
    descriptor.header.stride = width * sizeof(uint16_t);
    descriptor.data_size = (size_t)width * height * sizeof(uint16_t);
    descriptor.data = reinterpret_cast<const uint8_t *>(pixels);
}

static void camera_decode_task(void *argument)
{
    auto *owner = static_cast<std::shared_ptr<CameraDecodeJob> *>(argument);
    std::shared_ptr<CameraDecodeJob> job = *owner;
    delete owner;
    if (!job->cancelled.load())
        job->ok = camera_load_jpeg(*job);
    job->done.store(true);
    // Destroy the shared owner before FreeRTOS deletes the task stack.
    job.reset();
    vTaskDelete(NULL);
}

static bool camera_start_decode(CameraDecodeKind kind, const std::string &path,
                                size_t slot = 0U)
{
    auto job = std::make_shared<CameraDecodeJob>();
    job->kind = kind;
    job->path = path;
    job->slot = slot;
    job->generation = s_camera_gallery_generation;
    job->width = kind == CameraDecodeKind::Gallery ? CAMERA_GALLERY_THUMB_WIDTH : CAMERA_PREVIEW_WIDTH;
    job->height = kind == CameraDecodeKind::Gallery ? CAMERA_GALLERY_THUMB_HEIGHT : CAMERA_PREVIEW_HEIGHT;
    job->pixels = static_cast<uint16_t *>(heap_caps_calloc(
        (size_t)job->width * job->height, sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (job->pixels == NULL)
        return false;
    auto *owner = new (std::nothrow) std::shared_ptr<CameraDecodeJob>(job);
    if (owner == NULL)
        return false;
    if (xTaskCreate(camera_decode_task, "camera_jpeg", 8192, owner, 5, NULL) != pdPASS)
    {
        delete owner;
        return false;
    }
    s_camera_job = job;
    return true;
}

static void camera_update_recent_thumbnail(const uint16_t *pixels)
{
    if (pixels == NULL || s_camera_thumb_pixels == NULL)
        return;
    for (uint32_t y = 0U; y < 90U; ++y)
        for (uint32_t x = 0U; x < 160U; ++x)
            s_camera_thumb_pixels[y * 160U + x] =
                pixels[(y * CAMERA_PREVIEW_HEIGHT / 90U) * CAMERA_PREVIEW_WIDTH +
                       (x * CAMERA_PREVIEW_WIDTH / 160U)];
    lv_image_set_src(s_camera_thumbnail, &s_camera_thumb_dsc);
    lv_obj_invalidate(s_camera_thumbnail);
}

static void camera_gesture_passthrough(lv_obj_t *object)
{
    lv_obj_remove_flag(object, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(object, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(object, LV_OBJ_FLAG_GESTURE_BUBBLE);
}

static void camera_capture_cb(lv_event_t *event)
{
    lv_obj_t *status = static_cast<lv_obj_t *>(lv_event_get_user_data(event));
    char path[192];
    if (camera_control_capture_photo(path, sizeof(path), s_camera_flip_180))
    {
        s_camera_capture_pending = true;
        if (status != NULL)
            lv_label_set_text(status, "CAPTURE // SAVING");
        if (s_camera_capture != NULL)
            lv_obj_add_state(s_camera_capture, LV_STATE_DISABLED);
    }
    else if (status != NULL)
        lv_label_set_text(status, "CAPTURE // BUSY");
}

static void camera_set_view(CameraView view)
{
    if (view != CameraView::DeleteConfirm)
        s_camera_delete_pending = false;
    s_camera_view = view;
    s_camera_refresh_timing = {};
    camera_control_preview_configure(view == CameraView::Live, s_camera_flip_180);
    if (view == CameraView::Live)
    {
        s_camera_fps_tick = lv_tick_get();
        s_camera_fps_frames = 0U;
        lv_label_set_text(s_camera_fps, "-- FPS");
        lv_obj_remove_flag(s_camera_live, LV_OBJ_FLAG_HIDDEN);
    }
    else
        lv_obj_add_flag(s_camera_live, LV_OBJ_FLAG_HIDDEN);
    if (view == CameraView::Gallery)
        lv_obj_remove_flag(s_camera_gallery, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(s_camera_gallery, LV_OBJ_FLAG_HIDDEN);
    if (view == CameraView::Photo)
        lv_obj_remove_flag(s_camera_photo_preview, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(s_camera_photo_preview, LV_OBJ_FLAG_HIDDEN);
    if (view == CameraView::DeleteConfirm)
        lv_obj_remove_flag(s_camera_delete_confirm, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_add_flag(s_camera_delete_confirm, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_camera_header.title,
                      view == CameraView::Live ? "CAMERA" :
                      view == CameraView::Gallery ? "GALLERY" : "PHOTO");
}

static void camera_refresh_gallery(bool rescan)
{
    bool directory_ok = true;
    if (rescan)
        directory_ok = camera_scan_photos();
    const size_t pages = std::max((size_t)1U, (s_camera_photo_count + 8U) / 9U);
    s_camera_gallery_page = std::min(s_camera_gallery_page, pages - 1U);
    ++s_camera_gallery_generation;
    s_camera_gallery_next_slot = 0U;
    lv_label_set_text_fmt(s_camera_gallery_count, "%u PHOTOS  /  %u : %u",
                          (unsigned)s_camera_photo_count,
                          (unsigned)s_camera_gallery_page + 1U, (unsigned)pages);
    if (s_camera_gallery_page == 0U)
        lv_obj_add_state(s_camera_gallery_previous, LV_STATE_DISABLED);
    else
        lv_obj_remove_state(s_camera_gallery_previous, LV_STATE_DISABLED);
    if (s_camera_gallery_page + 1U >= pages)
        lv_obj_add_state(s_camera_gallery_next, LV_STATE_DISABLED);
    else
        lv_obj_remove_state(s_camera_gallery_next, LV_STATE_DISABLED);
    for (size_t slot = 0U; slot < CAMERA_GALLERY_SLOTS; ++slot)
    {
        const size_t index = s_camera_gallery_page * CAMERA_GALLERY_SLOTS + slot;
        lv_image_set_src(s_camera_gallery_images[slot], NULL);
        lv_obj_add_flag(s_camera_gallery_images[slot], LV_OBJ_FLAG_HIDDEN);
        heap_caps_free(s_camera_gallery_pixels[slot]);
        s_camera_gallery_pixels[slot] = NULL;
        if (index >= s_camera_photo_count)
        {
            lv_obj_add_flag(s_camera_gallery_tiles[slot], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_remove_flag(s_camera_gallery_tiles[slot], LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(s_camera_gallery_placeholders[slot], LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(s_camera_gallery_placeholders[slot], "LOADING...");
        lv_label_set_text(s_camera_gallery_labels[slot],
                          camera_filename(s_camera_photo_paths[index]));
    }
    if (s_camera_photo_count == 0U)
    {
        lv_label_set_text(s_camera_gallery_empty,
                          directory_ok ? "NO PHOTOS YET\nTake a photo to get started." :
                                         "CAMERA FOLDER UNAVAILABLE\nCheck the SD card and try again.");
        lv_obj_remove_flag(s_camera_gallery_empty, LV_OBJ_FLAG_HIDDEN);
    }
    else
        lv_obj_add_flag(s_camera_gallery_empty, LV_OBJ_FLAG_HIDDEN);
}

static void camera_back(void)
{
    switch (s_camera_view)
    {
    case CameraView::DeleteConfirm:
        camera_set_view(CameraView::Photo);
        break;
    case CameraView::Photo:
        s_camera_photo_pending = false;
        camera_set_view(CameraView::Gallery);
        break;
    case CameraView::Gallery:
        camera_set_view(CameraView::Live);
        break;
    case CameraView::Live:
        ui_page_switch_async(PAGE_HOME);
        break;
    }
}

static void camera_back_cb(lv_event_t *) { camera_back(); }

static void camera_back_gesture(Page *, GestureDirection direction)
{
    if (direction == GESTURE_RIGHT)
    {
        lv_indev_t *input = lv_indev_active();
        if (input != NULL)
            lv_indev_wait_release(input);
        camera_back();
    }
}

static void camera_gallery_page_cb(lv_event_t *event)
{
    const bool next = lv_event_get_user_data(event) != NULL;
    if (next && (s_camera_gallery_page + 1U) * CAMERA_GALLERY_SLOTS < s_camera_photo_count)
        ++s_camera_gallery_page;
    else if (!next && s_camera_gallery_page > 0U)
        --s_camera_gallery_page;
    else
        return;
    camera_refresh_gallery(false);
}

static void camera_gallery_photo_cb(lv_event_t *event)
{
    const size_t slot = (size_t)(uintptr_t)lv_event_get_user_data(event);
    const size_t index = s_camera_gallery_page * CAMERA_GALLERY_SLOTS + slot;
    if (index >= s_camera_photo_count)
        return;
    s_camera_selected_path = s_camera_photo_paths[index];
    s_camera_photo_pending = true;
    // Hide the previous image until this exact file has decoded.
    lv_obj_add_flag(s_camera_preview_image, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_camera_photo_name, camera_filename(s_camera_selected_path));
    lv_label_set_text(s_camera_photo_status, "LOADING PHOTO...");
    camera_set_view(CameraView::Photo);
}

static void camera_photo_preview_cb(lv_event_t *)
{
    if (s_camera_capture_pending)
    {
        lv_label_set_text(s_camera_status, "CAPTURE // SAVING");
        return;
    }
    s_camera_gallery_page = 0U;
    camera_refresh_gallery(true);
    camera_set_view(CameraView::Gallery);
}

static void camera_delete_prompt_cb(lv_event_t *)
{
    if (s_camera_selected_path.empty())
        return;
    lv_label_set_text(s_camera_delete_name, camera_filename(s_camera_selected_path));
    lv_label_set_text(s_camera_delete_status, "This photo will be removed from the SD card.");
    camera_set_view(CameraView::DeleteConfirm);
}

static void camera_delete_cancel_cb(lv_event_t *) { camera_back(); }

static void camera_delete_confirm_cb(lv_event_t *)
{
    if (s_camera_view != CameraView::DeleteConfirm || s_camera_selected_path.empty())
        return;
    // Cancel the reader first; its private buffer stays alive until it exits.
    // Wait for the reader on this path before removing the file (FATFS may
    // reject unlink on an open file). The UI timer retries once it has exited.
    if (s_camera_job && s_camera_job->path == s_camera_selected_path &&
        !s_camera_job->done.load())
    {
        s_camera_job->cancelled.store(true);
        s_camera_delete_pending = true;
        lv_label_set_text(s_camera_delete_status, "DELETING...");
        return;
    }
    s_camera_delete_pending = false;
    if (!camera_control_delete_photo(s_camera_selected_path.c_str()))
    {
        lv_label_set_text(s_camera_delete_status, "DELETE FAILED. Check the SD card and retry.");
        return;
    }
    s_camera_selected_path.clear();
    s_camera_photo_pending = false;
    camera_refresh_gallery(true);
    s_camera_recent_path = s_camera_photo_count == 0U ? "" : s_camera_photo_paths.front();
    s_camera_recent_pending = !s_camera_recent_path.empty();
    lv_image_set_src(s_camera_thumbnail, NULL);
    camera_set_view(CameraView::Gallery);
}

static void camera_flip_cb(lv_event_t *event)
{
    lv_obj_t *button = static_cast<lv_obj_t *>(lv_event_get_target(event));
    const bool flip_180 = button != NULL && lv_obj_has_state(button, LV_STATE_CHECKED);
    s_camera_flip_180 = flip_180;
    camera_control_preview_configure(s_camera_view == CameraView::Live, flip_180);
    lv_label_set_text(s_camera_status,
                      s_camera_flip_180 ? "ORIENTATION // FLIP 180" : "ORIENTATION // NORMAL");
}

static void camera_process_decode(void)
{
    if (s_camera_job && s_camera_job->done.load())
    {
        auto job = s_camera_job;
        s_camera_job.reset();
        if (job->ok && !job->cancelled.load())
        {
            // Saved JPEGs already contain their capture orientation. Display
            // them as stored, independently of the current live-camera setting.
            if (job->kind == CameraDecodeKind::Gallery &&
                job->generation == s_camera_gallery_generation)
            {
                const size_t slot = job->slot;
                s_camera_gallery_pixels[slot] = job->pixels;
                job->pixels = NULL;
                camera_image_descriptor(s_camera_gallery_dsc[slot], s_camera_gallery_pixels[slot],
                                        CAMERA_GALLERY_THUMB_WIDTH, CAMERA_GALLERY_THUMB_HEIGHT);
                lv_image_set_src(s_camera_gallery_images[slot], &s_camera_gallery_dsc[slot]);
                lv_obj_remove_flag(s_camera_gallery_images[slot], LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_camera_gallery_placeholders[slot], LV_OBJ_FLAG_HIDDEN);
            }
            else if (job->kind == CameraDecodeKind::Recent && job->path == s_camera_recent_path)
                camera_update_recent_thumbnail(job->pixels);
            else if (job->kind == CameraDecodeKind::Photo && job->path == s_camera_selected_path)
            {
                // The image descriptor remains stable while its buffer changes.
                std::swap(s_camera_preview_pixels, job->pixels);
                s_camera_preview_dsc.data = reinterpret_cast<const uint8_t *>(s_camera_preview_pixels);
                lv_image_set_src(s_camera_preview_image, &s_camera_preview_dsc);
                lv_obj_remove_flag(s_camera_preview_image, LV_OBJ_FLAG_HIDDEN);
                lv_label_set_text(s_camera_photo_status, "PHOTO READY");
            }
        }
        else if (job->kind == CameraDecodeKind::Gallery && job->generation == s_camera_gallery_generation)
            lv_label_set_text(s_camera_gallery_placeholders[job->slot], "UNREADABLE");
        else if (job->kind == CameraDecodeKind::Photo && job->path == s_camera_selected_path)
            lv_label_set_text(s_camera_photo_status, "CANNOT READ PHOTO. You can delete it or go back.");
    }
    if (s_camera_job)
        return;
    if (s_camera_photo_pending && (s_camera_view == CameraView::Photo || s_camera_view == CameraView::DeleteConfirm))
    {
        s_camera_photo_pending = false;
        if (!camera_start_decode(CameraDecodeKind::Photo, s_camera_selected_path))
            lv_label_set_text(s_camera_photo_status, "PHOTO LOAD FAILED. Go back and try again.");
    }
    else if (s_camera_view == CameraView::Gallery && s_camera_gallery_next_slot < CAMERA_GALLERY_SLOTS)
    {
        const size_t slot = s_camera_gallery_next_slot++;
        const size_t index = s_camera_gallery_page * CAMERA_GALLERY_SLOTS + slot;
        if (index < s_camera_photo_count && !camera_start_decode(CameraDecodeKind::Gallery, s_camera_photo_paths[index], slot))
            lv_label_set_text(s_camera_gallery_placeholders[slot], "LOAD FAILED");
    }
    else if (s_camera_recent_pending)
    {
        s_camera_recent_pending = false;
        camera_start_decode(CameraDecodeKind::Recent, s_camera_recent_path);
    }
}

static void camera_display_timing_cb(lv_event_t *event)
{
    if (!s_camera_active || s_camera_view != CameraView::Live)
        return;
    auto &timing = s_camera_refresh_timing;
    const auto code = lv_event_get_code(event);
    const int64_t now = esp_timer_get_time();
    if (code == LV_EVENT_REFR_START) {
        timing.start_us = now;
        timing.render_us = timing.submit_us = timing.wait_us = timing.render_nested_us = 0;
        timing.render_start = timing.submit_start = timing.wait_start = 0;
        // Take once, immediately before this refresh builds its draw tasks.
        // This also picks up a newer frame produced after the 16 ms UI poll.
        if (s_camera_image && s_camera_pixels && camera_control_preview_take_frame(&s_camera_pixels)) {
            s_camera_frame_dsc.data = reinterpret_cast<const uint8_t *>(s_camera_pixels);
            lv_obj_invalidate(s_camera_image);
            ++s_camera_fps_frames;
        }
    }
    else if (code == LV_EVENT_RENDER_START) {
        timing.render_start = now;
        timing.render_nested_us = 0;
    }
    else if (code == LV_EVENT_RENDER_READY && timing.render_start) {
        timing.render_us += now - timing.render_start - timing.render_nested_us;
        timing.render_start = 0;
    }
    else if (code == LV_EVENT_FLUSH_START) timing.submit_start = now;
    else if (code == LV_EVENT_FLUSH_FINISH && timing.submit_start) {
        const int64_t elapsed = now - timing.submit_start;
        timing.submit_us += elapsed;
        if (timing.render_start) timing.render_nested_us += elapsed;
        timing.submit_start = 0;
    }
    else if (code == LV_EVENT_FLUSH_WAIT_START) timing.wait_start = now;
    else if (code == LV_EVENT_FLUSH_WAIT_FINISH && timing.wait_start) {
        const int64_t elapsed = now - timing.wait_start;
        timing.wait_us += elapsed;
        if (timing.render_start) timing.render_nested_us += elapsed;
        timing.wait_start = 0;
    }
    else if (code == LV_EVENT_REFR_READY && timing.start_us != 0)
    {
        const int64_t elapsed = esp_timer_get_time() - s_camera_refresh_timing.start_us;
        s_camera_refresh_timing.start_us = 0;
        s_camera_refresh_timing.total_us += elapsed;
        s_camera_refresh_timing.max_us = std::max(s_camera_refresh_timing.max_us, elapsed);
        timing.total_render_us += timing.render_us;
        timing.total_submit_us += timing.submit_us;
        timing.total_wait_us += timing.wait_us;
        if (++s_camera_refresh_timing.samples == 32U)
        {
            ESP_LOGI(TAG, "preview display refresh avg/max=%u/%u us; avg draw/submit/wait/other=%u/%u/%u/%u us (32 samples)",
                (unsigned)(s_camera_refresh_timing.total_us / 32U),
                (unsigned)s_camera_refresh_timing.max_us,
                unsigned(timing.total_render_us / 32U), unsigned(timing.total_submit_us / 32U),
                unsigned(timing.total_wait_us / 32U),
                unsigned((timing.total_us - timing.total_render_us - timing.total_submit_us - timing.total_wait_us) / 32U));
            s_camera_refresh_timing = {};
        }
        // A frame completed during drawing can request the following refresh
        // without waiting for the housekeeping timer to run again.
        if (s_camera_image && camera_control_preview_ready()) lv_obj_invalidate(s_camera_image);
    }
}

static void camera_frame_update_timer(lv_timer_t *timer)
{
    (void)timer;
    camera_process_decode();
    if (s_camera_delete_pending)
        camera_delete_confirm_cb(NULL);
    if (s_camera_capture_pending)
    {
        char path[192];
        const int capture_status = camera_control_capture_status(path, sizeof(path));
        if (capture_status != 0)
        {
            s_camera_capture_pending = false;
            if (s_camera_status != NULL)
                lv_label_set_text_fmt(s_camera_status,
                                      capture_status > 0 ? "CAPTURED // %s" : "CAPTURE // FAILED",
                                      capture_status > 0 ? path : "");
            if (capture_status > 0)
            {
                camera_scan_photos();
                s_camera_recent_path = path;
                s_camera_recent_pending = true;
            }
            if (s_camera_capture != NULL && s_camera_active)
                lv_obj_clear_state(s_camera_capture, LV_STATE_DISABLED);
        }
    }
    if (s_camera_view != CameraView::Live || s_camera_image == NULL || s_camera_pixels == NULL)
        return;
    if (camera_control_preview_ready())
        lv_obj_invalidate(s_camera_image);
    // Count frames taken at refresh start, not the sensor's configured rate.
    // Updating telemetry once per second also avoids label work on every poll.
    const uint32_t elapsed = lv_tick_elaps(s_camera_fps_tick);
    if (elapsed >= 1000U)
    {
        const uint32_t fps_tenths = static_cast<uint32_t>(
            static_cast<uint64_t>(s_camera_fps_frames) * 10000U / elapsed);
        if (s_camera_fps != NULL)
            lv_label_set_text_fmt(s_camera_fps, "%u.%u FPS", (unsigned)(fps_tenths / 10U),
                                  (unsigned)(fps_tenths % 10U));
        s_camera_fps_tick = lv_tick_get();
        s_camera_fps_frames = 0U;
    }
}

static void camera_page_create(Page *page)
{
    s_camera_view = CameraView::Live;
    s_camera_capture_pending = false;
    s_camera_photo_pending = false;
    s_camera_recent_pending = false;
    s_camera_delete_pending = false;
    s_camera_flip_180 = true;
    s_camera_header = page_ui_setup(page, "CAMERA", NULL, camera_back_cb);
    lv_obj_set_scrollbar_mode(page->root, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(page->root, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(page->root, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
    lv_obj_clear_flag(page->root, LV_OBJ_FLAG_SCROLL_CHAIN_VER);

    s_camera_live = page_ui_panel(page->root, 0, 0, CAMERA_WIDTH, CAMERA_HEIGHT, CAMERA_CYBER_BG);
    page_ui_apply_panel_style(s_camera_live, CAMERA_CYBER_BG);
    lv_obj_set_style_bg_opa(s_camera_live, LV_OPA_TRANSP, 0);
    camera_gesture_passthrough(s_camera_live);

    const lv_coord_t preview_x = CAMERA_MARGIN;
    const lv_coord_t preview_y = PAGE_UI_CONTENT_Y;
    const lv_coord_t preview_w = CAMERA_WIDTH - CAMERA_MARGIN * 2;
    const lv_coord_t preview_h = CAMERA_PREVIEW_HEIGHT;
    lv_obj_t *preview = lv_obj_create(s_camera_live);
    lv_obj_set_size(preview, preview_w, preview_h);
    lv_obj_set_pos(preview, preview_x, preview_y);
    lv_obj_set_style_bg_color(preview, lv_color_hex(CAMERA_CYBER_PANEL), 0);
    lv_obj_set_style_bg_opa(preview, LV_OPA_80, 0);
    lv_obj_set_style_border_color(preview, lv_color_hex(CAMERA_CYBER_CYAN), 0);
    lv_obj_set_style_border_width(preview, 0, 0);
    lv_obj_set_style_radius(preview, 0, 0);
    lv_obj_set_style_pad_all(preview, 0, 0);
    lv_obj_set_scrollbar_mode(preview, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(preview, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(preview, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
    lv_obj_clear_flag(preview, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
    s_camera_preview_container = preview;
    lv_obj_set_style_shadow_color(preview, lv_color_hex(CAMERA_CYBER_CYAN), 0);
    lv_obj_set_style_shadow_width(preview, 14, 0);
    lv_obj_set_style_shadow_opa(preview, LV_OPA_20, 0);
    camera_gesture_passthrough(preview);
    page_ui_add_top_left_bottom_right_brackets(preview, preview_w, preview_h,
                                               CAMERA_CYBER_YELLOW, 6);

#ifdef ESP_PLATFORM
    s_camera_pixels = static_cast<uint8_t *>(heap_caps_aligned_alloc(64U,
        ((size_t)CAMERA_PREVIEW_WIDTH * CAMERA_PREVIEW_HEIGHT * sizeof(uint16_t) + 63U) & ~size_t(63U),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#else
    s_camera_pixels = static_cast<uint8_t *>(heap_caps_malloc(
        (size_t)CAMERA_PREVIEW_WIDTH * CAMERA_PREVIEW_HEIGHT * sizeof(uint16_t),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#endif
    s_camera_image = lv_image_create(preview);
    lv_obj_add_event_cb(s_camera_image, factory::ui::camera_blit::opaque_cover_check,
                        LV_EVENT_COVER_CHECK, NULL);
    lv_obj_set_size(s_camera_image, CAMERA_PREVIEW_WIDTH, CAMERA_PREVIEW_HEIGHT);
    lv_obj_set_pos(s_camera_image, 0, 0);
    lv_obj_set_style_opa(s_camera_image, LV_OPA_COVER, 0);
    if (s_camera_pixels != NULL)
    {
        memset(s_camera_pixels, 0, (size_t)CAMERA_PREVIEW_WIDTH * CAMERA_PREVIEW_HEIGHT * sizeof(uint16_t));
        memset(&s_camera_frame_dsc, 0, sizeof(s_camera_frame_dsc));
        s_camera_frame_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s_camera_frame_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s_camera_frame_dsc.header.w = CAMERA_PREVIEW_WIDTH;
        s_camera_frame_dsc.header.h = CAMERA_PREVIEW_HEIGHT;
        s_camera_frame_dsc.header.stride = CAMERA_PREVIEW_WIDTH * sizeof(uint16_t);
        s_camera_frame_dsc.data_size = CAMERA_PREVIEW_WIDTH * CAMERA_PREVIEW_HEIGHT * sizeof(uint16_t);
        s_camera_frame_dsc.data = (const uint8_t *)s_camera_pixels;
        lv_image_set_src(s_camera_image, &s_camera_frame_dsc);
        factory::ui::camera_blit::enable(&s_camera_frame_dsc);
    }
    camera_gesture_passthrough(s_camera_image);

    s_camera_thumb_pixels = static_cast<uint16_t *>(heap_caps_calloc(
        (size_t)160U * 90U, sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    s_camera_preview_pixels = static_cast<uint16_t *>(heap_caps_malloc(
        (size_t)CAMERA_PREVIEW_WIDTH * CAMERA_PREVIEW_HEIGHT * sizeof(uint16_t),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    memset(&s_camera_thumb_dsc, 0, sizeof(s_camera_thumb_dsc));
    s_camera_thumb_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_camera_thumb_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_camera_thumb_dsc.header.w = 160;
    s_camera_thumb_dsc.header.h = 90;
    s_camera_thumb_dsc.header.stride = 160U * sizeof(uint16_t);
    s_camera_thumb_dsc.data_size = 160U * 90U * sizeof(uint16_t);
    s_camera_thumb_dsc.data = (const uint8_t *)s_camera_thumb_pixels;
    memset(&s_camera_preview_dsc, 0, sizeof(s_camera_preview_dsc));
    s_camera_preview_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_camera_preview_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_camera_preview_dsc.header.w = CAMERA_PREVIEW_WIDTH;
    s_camera_preview_dsc.header.h = CAMERA_PREVIEW_HEIGHT;
    s_camera_preview_dsc.header.stride = CAMERA_PREVIEW_WIDTH * sizeof(uint16_t);
    s_camera_preview_dsc.data_size = CAMERA_PREVIEW_WIDTH * CAMERA_PREVIEW_HEIGHT *
                                     sizeof(uint16_t);
    s_camera_preview_dsc.data = (const uint8_t *)s_camera_preview_pixels;

    // A compact telemetry rail keeps camera state together and leaves the
    // lower area for the one primary action and the latest photo.
    const lv_coord_t telemetry_y = preview_y + preview_h + 16;
    lv_obj_t *telemetry = lv_obj_create(s_camera_live);
    lv_obj_set_size(telemetry, preview_w, 52);
    lv_obj_set_pos(telemetry, CAMERA_MARGIN, telemetry_y);
    lv_obj_set_style_pad_all(telemetry, 0, 0);
    lv_obj_set_scrollbar_mode(telemetry, LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(telemetry, LV_OBJ_FLAG_SCROLLABLE);
    page_ui_apply_card_style(telemetry);

    s_camera_status = page_ui_label(telemetry, "CAMERA // NOT ACTIVE",
                                    &lv_font_ShareTechMono1_16, CAMERA_CYBER_MUTED);
    lv_obj_set_width(s_camera_status, 380);
    lv_label_set_long_mode(s_camera_status, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(s_camera_status, 16, 7);

    s_camera_resolution = page_ui_label(telemetry, "FRAME // -- x --",
                                        &lv_font_ShareTechMono1_16,
                                        CAMERA_CYBER_MUTED);
    lv_obj_set_pos(s_camera_resolution, 16, 30);
    s_camera_fps = page_ui_label(telemetry, "-- FPS",
                                 &lv_font_ShareTechMono1_16, CAMERA_CYBER_GREEN);
    lv_obj_set_width(s_camera_fps, 130);
    lv_obj_set_style_text_align(s_camera_fps, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_pos(s_camera_fps, preview_w - 146, 17);

    s_camera_capture = page_ui_button(s_camera_live, LV_SYMBOL_IMAGE, "CAPTURE",
                                      240, 64, camera_capture_cb, s_camera_status);
    lv_obj_set_pos(s_camera_capture, 240, 586);
    page_ui_apply_card_style(s_camera_capture, CAMERA_CYBER_YELLOW);
    lv_obj_set_style_text_font(lv_obj_get_child(s_camera_capture, 0),
                               &lv_font_ShareTechMono1_24, 0);
    lv_obj_set_style_text_color(lv_obj_get_child(s_camera_capture, 0),
                                lv_color_hex(CAMERA_CYBER_YELLOW), 0);
    lv_obj_add_state(s_camera_capture, LV_STATE_DISABLED);
    // Request refreshes at 16 ms; ownership exchanges happen at refresh start.
    s_camera_frame_timer = lv_timer_create(camera_frame_update_timer, 16, NULL);
    lv_display_add_event_cb(lv_display_get_default(), camera_display_timing_cb, LV_EVENT_ALL, NULL);

    lv_obj_t *thumbnail_caption = page_ui_label(s_camera_live, "PHOTO PREVIEW",
                                              &lv_font_ShareTechMono1_16,
                                              CAMERA_CYBER_YELLOW);
    lv_obj_set_pos(thumbnail_caption, CAMERA_MARGIN, 570);
    s_camera_thumbnail = lv_image_create(s_camera_live);
    lv_obj_set_size(s_camera_thumbnail, 160, 90);
    lv_obj_set_pos(s_camera_thumbnail, CAMERA_MARGIN, 586);
    lv_obj_add_flag(s_camera_thumbnail, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_camera_thumbnail, camera_photo_preview_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_bg_color(s_camera_thumbnail, lv_color_hex(CAMERA_CYBER_CYAN),
                              LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(s_camera_thumbnail, LV_OPA_40, LV_STATE_PRESSED);
    lv_obj_set_style_border_color(s_camera_thumbnail, lv_color_hex(CYBER_PURPEL), 0);
    lv_obj_set_style_border_width(s_camera_thumbnail, 2, 0);
    lv_obj_set_style_radius(s_camera_thumbnail, 0, 0);
    lv_obj_set_style_bg_color(s_camera_thumbnail, lv_color_hex(CAMERA_CYBER_PANEL), 0);
    lv_obj_set_style_bg_opa(s_camera_thumbnail, LV_OPA_COVER, 0);

    lv_obj_t *capture_caption = page_ui_label(s_camera_live, "TAKE A PHOTO",
                                              &lv_font_ShareTechMono1_16,
                                              CAMERA_CYBER_YELLOW);
    lv_obj_set_pos(capture_caption, 240, 570);

    s_camera_flip_button = page_ui_button(s_camera_live, LV_SYMBOL_REFRESH, "FLIP 180",
                                          166, 106, camera_flip_cb, NULL);
    lv_obj_set_pos(s_camera_flip_button, 514, 570);
    lv_obj_add_flag(s_camera_flip_button, LV_OBJ_FLAG_CHECKABLE);
    lv_obj_add_state(s_camera_flip_button, LV_STATE_CHECKED);
    page_ui_apply_card_style(s_camera_flip_button);
    lv_obj_t *flip_label = lv_obj_get_child(s_camera_flip_button, 0);
    lv_obj_set_style_text_font(flip_label, &lv_font_ShareTechMono1_20, 0);
    lv_obj_set_style_text_color(flip_label, lv_color_hex(CAMERA_CYBER_CYAN), 0);

    // Overlays cover only the content area, keeping the same layered back
    // button visible in the header. Noninteractive surfaces bubble gestures.
    s_camera_gallery = page_ui_panel(page->root, 28, PAGE_UI_CONTENT_Y, 664, 576, CAMERA_CYBER_BG);
    page_ui_apply_panel_style(s_camera_gallery, CAMERA_CYBER_BG);
    camera_gesture_passthrough(s_camera_gallery);
    s_camera_gallery_count = page_ui_label(s_camera_gallery, "", &lv_font_ShareTechMono1_20, CAMERA_CYBER_GREEN);
    lv_obj_set_pos(s_camera_gallery_count, 12, 12);
    for (size_t slot = 0U; slot < CAMERA_GALLERY_SLOTS; ++slot)
    {
        lv_obj_t *tile = page_ui_panel(s_camera_gallery, 12 + (slot % 3U) * 216,
                                       52 + (slot / 3U) * 152, 204, 140, CAMERA_CYBER_PANEL);
        page_ui_apply_card_style(tile);
        lv_obj_remove_flag(tile, LV_OBJ_FLAG_GESTURE_BUBBLE);
        // Tiles handle swipes themselves because the shared page manager
        // intentionally ignores gestures starting on a clickable control.
        lv_obj_add_event_cb(tile, camera_gallery_photo_cb, LV_EVENT_CLICKED,
                            reinterpret_cast<void *>(slot));
        lv_obj_add_event_cb(tile, [](lv_event_t *event) {
            lv_indev_t *input = lv_event_get_indev(event);
            if (input != NULL && lv_indev_get_gesture_dir(input) == LV_DIR_RIGHT)
            {
                lv_indev_wait_release(input);
                lv_event_stop_bubbling(event);
                camera_back();
            }
        }, LV_EVENT_GESTURE, NULL);
        s_camera_gallery_tiles[slot] = tile;
        lv_obj_t *image = lv_image_create(tile);
        lv_obj_set_pos(image, 4, 4);
        camera_gesture_passthrough(image);
        s_camera_gallery_images[slot] = image;
        lv_obj_t *placeholder = page_ui_label(tile, "LOADING...", &lv_font_ShareTechMono1_16, CAMERA_CYBER_MUTED);
        lv_obj_set_width(placeholder, 196);
        lv_obj_set_style_text_align(placeholder, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(placeholder, 4, 48);
        camera_gesture_passthrough(placeholder);
        s_camera_gallery_placeholders[slot] = placeholder;
        lv_obj_t *name = page_ui_label(tile, "", &lv_font_ShareTechMono1_16, CAMERA_CYBER_TEXT);
        lv_obj_set_pos(name, 8, 119);
        lv_obj_set_width(name, 188);
        lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
        camera_gesture_passthrough(name);
        s_camera_gallery_labels[slot] = name;
    }
    s_camera_gallery_empty = page_ui_label(s_camera_gallery, "", &lv_font_ShareTechMono1_20, CAMERA_CYBER_MUTED);
    lv_obj_set_width(s_camera_gallery_empty, 640);
    lv_obj_set_style_text_align(s_camera_gallery_empty, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_camera_gallery_empty, 12, 228);
    s_camera_gallery_previous = page_ui_button(s_camera_gallery, LV_SYMBOL_LEFT, "NEWER", 156, 48, camera_gallery_page_cb, NULL);
    lv_obj_set_pos(s_camera_gallery_previous, 12, 516);
    page_ui_apply_card_style(s_camera_gallery_previous);
    s_camera_gallery_next = page_ui_button(s_camera_gallery, LV_SYMBOL_RIGHT, "OLDER", 156, 48, camera_gallery_page_cb,
                                          reinterpret_cast<void *>(1U));
    lv_obj_set_pos(s_camera_gallery_next, 496, 516);
    page_ui_apply_card_style(s_camera_gallery_next);

    s_camera_photo_preview = page_ui_panel(page->root, 28, PAGE_UI_CONTENT_Y, 664, 576, CAMERA_CYBER_BG);
    page_ui_apply_panel_style(s_camera_photo_preview, CAMERA_CYBER_BG);
    camera_gesture_passthrough(s_camera_photo_preview);
    s_camera_photo_name = page_ui_label(s_camera_photo_preview, "", &lv_font_ShareTechMono1_20, CAMERA_CYBER_TEXT);
    lv_obj_set_pos(s_camera_photo_name, 12, 16);
    lv_obj_set_width(s_camera_photo_name, 640);
    lv_label_set_long_mode(s_camera_photo_name, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    s_camera_preview_image = lv_image_create(s_camera_photo_preview);
    lv_obj_set_pos(s_camera_preview_image, 12, 64);
    camera_gesture_passthrough(s_camera_preview_image);
    s_camera_photo_status = page_ui_label(s_camera_photo_preview, "", &lv_font_ShareTechMono1_16, CAMERA_CYBER_MUTED);
    lv_obj_set_pos(s_camera_photo_status, 12, 444);
    lv_obj_set_width(s_camera_photo_status, 640);
    s_camera_delete_button = page_ui_button(s_camera_photo_preview, LV_SYMBOL_TRASH, "DELETE PHOTO", 224, 56,
                                           camera_delete_prompt_cb, NULL);
    page_ui_apply_card_style(s_camera_delete_button, CAMERA_CYBER_MAGENTA);
    lv_obj_set_pos(s_camera_delete_button, 428, 508);
    lv_obj_set_style_text_color(lv_obj_get_child(s_camera_delete_button, 0), lv_color_hex(CAMERA_CYBER_MAGENTA), 0);

    s_camera_delete_confirm = page_ui_panel(page->root, 28, PAGE_UI_CONTENT_Y, 664, 576, CAMERA_CYBER_BG);
    page_ui_apply_panel_style(s_camera_delete_confirm, CAMERA_CYBER_BG);
    camera_gesture_passthrough(s_camera_delete_confirm);
    lv_obj_t *dialog = page_ui_panel(s_camera_delete_confirm, 24, 144, 616, 264, CAMERA_CYBER_PANEL);
    page_ui_apply_card_style(dialog, CAMERA_CYBER_MAGENTA);
    camera_gesture_passthrough(dialog);
    lv_obj_t *title = page_ui_label(dialog, "DELETE THIS PHOTO?", &lv_font_ShareTechMono1_28, CAMERA_CYBER_MAGENTA);
    lv_obj_set_pos(title, 20, 20);
    s_camera_delete_name = page_ui_label(dialog, "", &lv_font_ShareTechMono1_20, CAMERA_CYBER_TEXT);
    lv_obj_set_pos(s_camera_delete_name, 20, 66);
    lv_obj_set_width(s_camera_delete_name, 576);
    lv_label_set_long_mode(s_camera_delete_name, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    s_camera_delete_status = page_ui_label(dialog, "", &lv_font_ShareTechMono1_16, CAMERA_CYBER_MUTED);
    lv_obj_set_pos(s_camera_delete_status, 20, 108);
    lv_obj_set_width(s_camera_delete_status, 576);
    lv_obj_t *cancel = page_ui_button(dialog, NULL, "CANCEL", 264, 56, camera_delete_cancel_cb, NULL);
    lv_obj_set_pos(cancel, 20, 188);
    page_ui_apply_card_style(cancel);
    lv_obj_t *confirm = page_ui_button(dialog, NULL, "DELETE", 264, 56, camera_delete_confirm_cb, NULL);
    lv_obj_set_pos(confirm, 332, 188);
    page_ui_apply_card_style(confirm, CAMERA_CYBER_MAGENTA);
    lv_obj_set_style_text_color(lv_obj_get_child(confirm, 0), lv_color_hex(CAMERA_CYBER_MAGENTA), 0);

    s_camera_gallery_page = 0U;
    camera_refresh_gallery(true);
    camera_set_view(CameraView::Live);
    s_camera_recent_path = s_camera_photo_count == 0U ? "" : s_camera_photo_paths.front();
    s_camera_recent_pending = !s_camera_recent_path.empty();
}

static void camera_page_enter(Page *page)
{
    (void)page;
    if (s_camera_frame_timer != NULL)
        lv_timer_resume(s_camera_frame_timer);
    if (s_camera_status != NULL)
        lv_label_set_text(s_camera_status, "CAMERA // INITIALIZING OV2710...");
    if (s_camera_capture != NULL)
        lv_obj_add_state(s_camera_capture, LV_STATE_DISABLED);

    s_camera_active = camera_control_enter();
    s_camera_fps_tick = lv_tick_get();
    s_camera_fps_frames = 0U;
    if (s_camera_active)
    {
        uint16_t width = 0U, height = 0U;
        uint8_t sensor_fps = 0U;
        if (s_camera_resolution != NULL && camera_control_get_mode(&width, &height, &sensor_fps))
            lv_label_set_text_fmt(s_camera_resolution, "FRAME // %u x %u", width, height);
        const bool preview_ok = s_camera_pixels != NULL && camera_control_preview_start(
            CAMERA_PREVIEW_WIDTH, CAMERA_PREVIEW_HEIGHT, s_camera_flip_180, s_camera_pixels);
        if (s_camera_status != NULL)
            lv_label_set_text(s_camera_status, preview_ok ? "CAMERA // ACTIVE  /  SENSOR LINKED" :
                                                         "CAMERA // PREVIEW START FAILED");
        if (s_camera_capture != NULL)
            lv_obj_remove_state(s_camera_capture, LV_STATE_DISABLED);
    }
    else if (s_camera_status != NULL)
    {
        lv_label_set_text_fmt(s_camera_status, "CAMERA // ERROR: %s",
                              camera_control_last_error_name());
    }
}

static void camera_page_leave(Page *page)
{
    (void)page;
    if (s_camera_frame_timer != NULL)
        lv_timer_pause(s_camera_frame_timer);
    if (s_camera_capture != NULL)
        lv_obj_add_state(s_camera_capture, LV_STATE_DISABLED);
    if (camera_control_leave())
    {
        if (s_camera_status != NULL)
            lv_label_set_text(s_camera_status, "CAMERA // RELEASED");
    }
    else if (s_camera_status != NULL)
    {
        lv_label_set_text_fmt(s_camera_status, "CAMERA // RELEASE ERROR: %s",
                              camera_control_last_error_name());
    }
    (void)ui_page_destroy(PAGE_CAMERA);
}

static void camera_page_destroy(Page *page)
{
    (void)page;
    (void)camera_control_leave();
    factory::ui::camera_blit::disable();
    lv_display_remove_event_cb_with_user_data(lv_display_get_default(), camera_display_timing_cb, NULL);
    if (s_camera_frame_timer != NULL)
    {
        lv_timer_del(s_camera_frame_timer);
        s_camera_frame_timer = NULL;
    }
    if (s_camera_pixels != NULL)
    {
        heap_caps_free(s_camera_pixels);
        s_camera_pixels = NULL;
    }
    if (s_camera_thumb_pixels != NULL)
    {
        heap_caps_free(s_camera_thumb_pixels);
        s_camera_thumb_pixels = NULL;
    }
    if (s_camera_preview_pixels != NULL)
    {
        heap_caps_free(s_camera_preview_pixels);
        s_camera_preview_pixels = NULL;
    }
    if (s_camera_job)
        s_camera_job->cancelled.store(true);
    s_camera_job.reset();
    for (size_t slot = 0U; slot < CAMERA_GALLERY_SLOTS; ++slot)
    {
        heap_caps_free(s_camera_gallery_pixels[slot]);
        s_camera_gallery_pixels[slot] = NULL;
        s_camera_gallery_tiles[slot] = NULL;
        s_camera_gallery_images[slot] = NULL;
        s_camera_gallery_labels[slot] = NULL;
        s_camera_gallery_placeholders[slot] = NULL;
    }
    s_camera_photo_paths.clear();
    s_camera_photo_count = 0U;
    s_camera_selected_path.clear();
    s_camera_recent_path.clear();
    s_camera_photo_pending = false;
    s_camera_recent_pending = false;
    s_camera_capture_pending = false;
    s_camera_delete_pending = false;
    s_camera_active = false;
    s_camera_gallery = NULL;
    s_camera_gallery_count = NULL;
    s_camera_gallery_empty = NULL;
    s_camera_gallery_previous = NULL;
    s_camera_gallery_next = NULL;
    s_camera_photo_name = NULL;
    s_camera_photo_status = NULL;
    s_camera_delete_button = NULL;
    s_camera_delete_confirm = NULL;
    s_camera_delete_name = NULL;
    s_camera_delete_status = NULL;
    s_camera_header = {};
    s_camera_live = NULL;
    s_camera_image = NULL;
    s_camera_status = NULL;
    s_camera_capture = NULL;
    s_camera_resolution = NULL;
    s_camera_fps = NULL;
    s_camera_thumbnail = NULL;
    s_camera_photo_preview = NULL;
    s_camera_flip_button = NULL;
    s_camera_preview_container = NULL;
    s_camera_preview_image = NULL;
    s_camera_flip_180 = true;
}

extern "C" void camera_page_register(void)
{
    Page page{};

    page.id = PAGE_CAMERA;

    page.name = "camera";

    page.on_create = camera_page_create;

    page.on_destroy = camera_page_destroy;

    page.on_enter = camera_page_enter;

    page.on_leave = camera_page_leave;

    page.on_gesture = camera_back_gesture;
    ui_page_register(&page);
}
