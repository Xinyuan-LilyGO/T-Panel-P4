#pragma once

#include <lvgl.h>
#include <draw/lv_draw_private.h>
#include <core/lv_obj_draw_private.h>
#include <core/lv_obj_event_private.h>
#include <misc/lv_area_private.h>
#include <cstring>
#include <esp_log.h>
#include <esp_timer.h>
#include <services/camera_control.h>
#ifdef ESP_PLATFORM
#include <driver/ppa.h>
#include <esp_cache.h>
#endif

// Only the opaque live-camera descriptor uses this draw unit. Drain other
// writers to its layer before a blocking DMA transaction: cache invalidation
// must never race the software glyph renderer, even on a neighboring cache line.
namespace factory::ui::camera_blit {
inline constexpr uint8_t kUnitId = 90;
struct Unit {
    lv_draw_unit_t base;
    const lv_image_dsc_t *source;
    unsigned hardware, software;
    int64_t total_us;
#ifdef ESP_PLATFORM
    ppa_client_handle_t client;
#endif
};
inline Unit *unit;

// LVGL 9.5's image cover check retains NOT_COVER from the transparent object
// background, even for an opaque RGB image. Without this camera-only correction,
// every image invalidation redraws the screen and translucent preview panel
// beneath it before PPA overwrites the same pixels.
inline void opaque_cover_check(lv_event_t *event)
{
    auto *info = static_cast<lv_cover_check_info_t *>(lv_event_get_param(event));
    auto *object = lv_event_get_current_target_obj(event);
    if (!info || info->res == LV_COVER_RES_MASKED || !unit || !unit->source ||
        lv_image_get_src(object) != unit->source) return;
    const auto *source = unit->source;
    if ((source->header.cf != LV_COLOR_FORMAT_RGB565 && source->header.cf != LV_COLOR_FORMAT_RGB888) ||
        !source->data || lv_obj_get_width(object) != source->header.w ||
        lv_obj_get_height(object) != source->header.h ||
        lv_image_get_rotation(object) || lv_image_get_scale_x(object) != LV_SCALE_NONE ||
        lv_image_get_scale_y(object) != LV_SCALE_NONE || lv_image_get_offset_x(object) ||
        lv_image_get_offset_y(object) || lv_image_get_bitmap_map_src(object) ||
        lv_image_get_blend_mode(object) != LV_BLEND_MODE_NORMAL ||
        lv_obj_get_layer_type(object) != LV_LAYER_TYPE_NONE ||
        lv_obj_get_style_opa(object, LV_PART_MAIN) != LV_OPA_COVER ||
        lv_obj_get_style_image_opa(object, LV_PART_MAIN) != LV_OPA_COVER ||
        lv_obj_get_style_clip_corner(object, LV_PART_MAIN)) return;
    lv_area_t coordinates;
    lv_obj_get_coords(object, &coordinates);
    if (lv_area_is_in(info->area, &coordinates, 0)) info->res = LV_COVER_RES_COVER;
}

inline int32_t evaluate(lv_draw_unit_t *base, lv_draw_task_t *task)
{
    auto *u = reinterpret_cast<Unit *>(base);
    auto *dsc = lv_draw_task_get_image_dsc(task);
    if (!u->source || !dsc || dsc->src != u->source ||
        task->target_layer->color_format != LV_COLOR_FORMAT_RGB888 || task->target_layer->parent ||
        (dsc->header.cf != LV_COLOR_FORMAT_RGB888 && dsc->header.cf != LV_COLOR_FORMAT_RGB565) ||
        dsc->opa != LV_OPA_COVER ||
        dsc->rotation || dsc->scale_x != LV_SCALE_NONE || dsc->scale_y != LV_SCALE_NONE ||
        dsc->skew_x || dsc->skew_y || dsc->clip_radius || dsc->bitmap_mask_src ||
        dsc->tile || dsc->sup || dsc->colorkey || dsc->recolor_opa ||
        dsc->blend_mode != LV_BLEND_MODE_NORMAL ||
        lv_area_get_width(&task->area) != int32_t(u->source->header.w) ||
        lv_area_get_height(&task->area) != int32_t(u->source->header.h))
        return 0;
    task->preference_score = 60;
    task->preferred_draw_unit_id = kUnitId;
    return 1;
}

inline bool hardware_copy(Unit *u, lv_draw_buf_t *out, const lv_area_t &area,
                          int32_t sx, int32_t sy, int32_t dx, int32_t dy)
{
#ifdef ESP_PLATFORM
    const auto *src = u->source;
    const bool rgb565 = src->header.cf == LV_COLOR_FORMAT_RGB565;
    const unsigned width = lv_area_get_width(&area), height = lv_area_get_height(&area);
    if (!u->client || out->header.stride != out->header.w * 3U ||
        src->header.stride != src->header.w * (rgb565 ? 2U : 3U) ||
        (uintptr_t(out->data) % kCameraCacheLine) || width < 32U || height < 16U)
        return false;

    // PPA invalidates full destination rows (rounded to cache lines). Preserve
    // previously drawn text/borders in those rows before allowing DMA to write.
    size_t offset = 0, row_bytes = 0;
    if (!factory::camera_cache_range(out->data_size, size_t(dy) * out->header.stride,
        size_t(height) * out->header.stride, kCameraCacheLine, offset, row_bytes)) return false;
    uint8_t *rows = out->data + offset;
    if (esp_cache_msync(rows, row_bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M) != ESP_OK) return false;
    ppa_srm_oper_config_t operation{};
    operation.in.buffer = src->data;
    operation.in.pic_w = src->header.w;
    operation.in.pic_h = src->header.h;
    operation.in.block_w = width;
    operation.in.block_h = height;
    operation.in.block_offset_x = sx;
    operation.in.block_offset_y = sy;
    operation.in.srm_cm = rgb565 ? PPA_SRM_COLOR_MODE_RGB565 : PPA_SRM_COLOR_MODE_RGB888;
    operation.out.buffer = out->data;
    operation.out.buffer_size = out->data_size;
    operation.out.pic_w = out->header.w;
    operation.out.pic_h = out->header.h;
    operation.out.block_offset_x = dx;
    operation.out.block_offset_y = dy;
    operation.out.srm_cm = PPA_SRM_COLOR_MODE_RGB888;
    operation.scale_x = operation.scale_y = 1.0f;
    operation.mode = PPA_TRANS_MODE_BLOCKING;
    const esp_err_t result = ppa_do_scale_rotate_mirror(u->client, &operation);
    // Discard any cache lines fetched while DMA was active. No SW writer runs
    // until this function returns, so neighboring glyph data stays intact.
    const esp_err_t synced = esp_cache_msync(rows, row_bytes, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
    if (result == ESP_OK && synced == ESP_OK) return true;
    ESP_LOGW("camera_blit", "PPA copy/cache failed: %s/%s; using software",
        esp_err_to_name(result), esp_err_to_name(synced));
#endif
    return false;
}

inline int32_t dispatch(lv_draw_unit_t *base, lv_layer_t *layer)
{
    auto *u = reinterpret_cast<Unit *>(base);
    auto *task = lv_draw_get_available_task(layer, nullptr, kUnitId);
    if (!task || task->preferred_draw_unit_id != kUnitId) return LV_DRAW_UNIT_IDLE;
    for (auto *other = layer->draw_task_head; other; other = other->next)
        if (other != task && (other->state == LV_DRAW_TASK_STATE_IN_PROGRESS ||
                              other->state == LV_DRAW_TASK_STATE_QUEUED)) return LV_DRAW_UNIT_IDLE;
    if (!lv_draw_layer_alloc_buf(layer)) return LV_DRAW_UNIT_IDLE;
    task->state = LV_DRAW_TASK_STATE_IN_PROGRESS;
    task->draw_unit = base;
    lv_area_t area;
    if (lv_area_intersect(&area, &task->area, &task->clip_area) &&
        lv_area_intersect(&area, &area, &layer->buf_area))
    {
        const int32_t sx = area.x1 - task->area.x1, sy = area.y1 - task->area.y1;
        const int32_t dx = area.x1 - layer->buf_area.x1, dy = area.y1 - layer->buf_area.y1;
        auto *out = layer->draw_buf;
        const int64_t start = esp_timer_get_time();
        if (hardware_copy(u, out, area, sx, sy, dx, dy)) ++u->hardware;
        else {
            ++u->software;
            const bool rgb565 = u->source->header.cf == LV_COLOR_FORMAT_RGB565;
            const size_t width = lv_area_get_width(&area);
            for (int32_t y = 0; y < lv_area_get_height(&area); ++y) {
                uint8_t *destination = out->data + size_t(dy + y) * out->header.stride + size_t(dx) * 3U;
                const uint8_t *source = u->source->data + size_t(sy + y) * u->source->header.stride +
                    size_t(sx) * (rgb565 ? 2U : 3U);
                if (!rgb565) std::memcpy(destination, source, width * 3U);
                else for (size_t x = 0; x < width; ++x) {
                    uint16_t pixel;
                    std::memcpy(&pixel, source + x * 2U, sizeof(pixel));
                    destination[x * 3U] = uint8_t(((pixel & 31U) * 2106U) >> 8U);
                    destination[x * 3U + 1U] = uint8_t((((pixel >> 5U) & 63U) * 1037U) >> 8U);
                    destination[x * 3U + 2U] = uint8_t(((pixel >> 11U) * 2106U) >> 8U);
                }
            }
        }
        u->total_us += esp_timer_get_time() - start;
        if (u->hardware + u->software == 32U) {
            ESP_LOGI("camera_blit", "preview convert/blit PPA/SW=%u/%u avg=%u us",
                u->hardware, u->software, (unsigned)(u->total_us / 32U));
            u->hardware = u->software = 0;
            u->total_us = 0;
        }
    }
    task->state = LV_DRAW_TASK_STATE_FINISHED;
    lv_draw_dispatch_request();
    return 1;
}

inline void disable()
{
    if (!unit) return;
    unit->source = nullptr;
#ifdef ESP_PLATFORM
    if (unit->client) (void)ppa_unregister_client(unit->client);
    unit->client = nullptr;
#endif
}

inline int32_t destroy(lv_draw_unit_t *) { disable(); unit = nullptr; return 0; }

inline void enable(const lv_image_dsc_t *source)
{
    if (!unit) {
        unit = static_cast<Unit *>(lv_draw_create_unit(sizeof(Unit)));
        if (!unit) return;
        unit->base.name = "CAMERA_COPY";
        unit->base.evaluate_cb = evaluate;
        unit->base.dispatch_cb = dispatch;
        unit->base.delete_cb = destroy;
    }
    unit->source = source;
    unit->hardware = unit->software = 0;
    unit->total_us = 0;
#ifdef ESP_PLATFORM
    if (!unit->client) {
        ppa_client_config_t config{};
        config.oper_type = PPA_OPERATION_SRM;
        config.max_pending_trans_num = 1;
        config.data_burst_length = PPA_DATA_BURST_LENGTH_64;
        const esp_err_t error = ppa_register_client(&config, &unit->client);
        if (error != ESP_OK) ESP_LOGW("camera_blit", "PPA unavailable: %s", esp_err_to_name(error));
        else ESP_LOGI("camera_blit", "camera-only PPA copy enabled, cache line=%u B",
                      unsigned(kCameraCacheLine));
    }
#endif
}
} // namespace factory::ui::camera_blit
