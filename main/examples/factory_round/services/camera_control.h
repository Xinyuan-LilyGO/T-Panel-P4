#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include <sdkconfig.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

bool camera_control_enter(void);
bool camera_control_leave(void);
const char *camera_control_last_error_name(void);
bool camera_control_get_mode(uint16_t *width, uint16_t *height, uint8_t *frames_per_second);
// Start after camera_control_enter(). Preview buffers are packed RGB565,
// with width * height * 2 bytes. The UI owns its front buffer; a successful
// take exchanges it with the latest complete frame without waiting or copying.
// Two background buffers let sampling proceed while one frame awaits display.
// Stop is included in camera_control_leave(), before any buffer is freed.
bool camera_control_preview_start(uint16_t width, uint16_t height, bool flip_180,
                                  uint8_t *front_pixels);
void camera_control_preview_configure(bool enabled, bool flip_180);
bool camera_control_preview_ready(void);
bool camera_control_preview_take_frame(uint8_t **front_pixels);
// Snapshot the requested orientation when capture starts; saved JPEG pixels
// already have this orientation and must not be flipped again by the album.
bool camera_control_capture_photo(char *path, size_t path_size, bool flip_180);
int camera_control_capture_status(char *path, size_t path_size);
bool camera_control_delete_photo(const char *path);

enum { CAMERA_PAGE_SIZE = 9, CAMERA_THUMB_WIDTH = 144, CAMERA_THUMB_HEIGHT = 81 };
// Called on the UI thread. Published RGB565 pixels remain valid until close.
typedef struct {
    size_t pages;
    size_t count;
    bool unavailable;
    const uint16_t *pixels[CAMERA_PAGE_SIZE];
} camera_gallery_t;
bool camera_gallery_open(size_t page);
// Returns -1 during the scan, then the number of decoded or failed slots.
int camera_gallery_poll(camera_gallery_t *gallery);
void camera_gallery_close(void);

// File information and fitted image for a slot on the current gallery page.
// The service owns name and pixels until the photo or gallery is closed.
typedef struct {
    const char *name;
    uint32_t bytes;
    char modified[20];
    uint16_t original_width, original_height;
    uint16_t width, height;
    const uint16_t *pixels;
} camera_photo_t;
bool camera_photo_open(size_t slot, uint16_t max_width, uint16_t max_height);
// False while decoding. A completed photo with null pixels could not be read.
bool camera_photo_poll(camera_photo_t *photo);
void camera_photo_close(void);

#ifdef __cplusplus
}
#endif

// Shared pixel operations remain inline for the preview hot path.
// Source and destination must be separate buffers. Preserve the original
// nearest-neighbor samples, then reverse their destination order for 180 degrees.
static inline bool camera_scale_rgb565(const uint16_t *source, size_t source_pixels,
                                      uint16_t source_width, uint16_t source_height,
                                      uint16_t *destination, size_t destination_pixels,
                                      uint16_t destination_width, uint16_t destination_height,
                                      bool flip_180)
{
    const size_t count = (size_t)destination_width * destination_height;
    if (source == NULL || destination == NULL || source == destination ||
        source_width == 0U || source_height == 0U ||
        destination_width == 0U || destination_height == 0U ||
        source_pixels < (size_t)source_width * source_height || destination_pixels < count)
        return false;

    const uint32_t x_step = source_width / destination_width;
    const uint32_t y_step = source_height / destination_height;
    const uint32_t x_remainder = source_width % destination_width;
    const uint32_t y_remainder = source_height % destination_height;

    if (x_remainder == 0U && y_remainder == 0U)
    {
        // 1920x1080 -> 640x360: fixed strides of three, no pixel divisions
        // or coordinate remainder checks and no second rotation pass.
        size_t source_row = 0U;
        const size_t row_step = (size_t)y_step * source_width;
        for (uint32_t y = 0U; y < destination_height; ++y, source_row += row_step)
        {
            const size_t output_row = (size_t)y * destination_width;
            size_t input = source_row;
            if (flip_180)
            {
                const size_t output = count - 1U - output_row;
                for (uint32_t x = 0U; x < destination_width; ++x, input += x_step)
                    destination[output - x] = source[input];
            }
            else
            {
                for (uint32_t x = 0U; x < destination_width; ++x, input += x_step)
                    destination[output_row + x] = source[input];
            }
        }
        return true;
    }

    // Quotient/remainder accumulation exactly matches floor(x * src / dst),
    // including noninteger reductions and enlargement, without per-pixel division.
    uint32_t source_y = 0U, y_error = 0U;
    for (uint32_t y = 0U; y < destination_height; ++y)
    {
        const size_t source_row = (size_t)source_y * source_width;
        const size_t output_row = (size_t)y * destination_width;
        uint32_t source_x = 0U, x_error = 0U;
        for (uint32_t x = 0U; x < destination_width; ++x)
        {
            const size_t output = output_row + x;
            destination[flip_180 ? count - 1U - output : output] = source[source_row + source_x];
            source_x += x_step;
            x_error += x_remainder;
            if (x_error >= destination_width)
            {
                ++source_x;
                x_error -= destination_width;
            }
        }
        source_y += y_step;
        y_error += y_remainder;
        if (y_error >= destination_height)
        {
            ++source_y;
            y_error -= destination_height;
        }
    }
    return true;
}

// With source_width + width scratch pixels, burst-copy the source row into
// internal RAM before gathering. This avoids strided halfword PSRAM loads in
// the pixel loop. Width-only scratch retains the direct-gather fallback.
// Display PPA converts this compact, optionally rotated image at 1:1.
static inline bool camera_sample_rgb565_rows(const uint16_t *source, size_t source_pixels,
                                             uint16_t source_width, uint16_t source_height,
                                             uint16_t *destination, size_t destination_pixels,
                                             uint16_t width, uint16_t height, bool flip,
                                             uint16_t *scratch, size_t scratch_pixels)
{
    if (!source || !destination || !scratch || source == destination || source == scratch ||
        destination == scratch || !source_width || !source_height || !width || !height ||
        source_pixels < (size_t)source_width * source_height ||
        destination_pixels < (size_t)width * height || scratch_pixels < width) return false;
    const uint32_t y_step = source_height / height, y_rem = source_height % height;
    const bool staged = scratch_pixels >= (size_t)source_width + width;
    uint16_t *output = scratch + (staged ? source_width : 0U);
    uint32_t source_y = 0U, error = 0U;
    for (uint32_t y = 0U; y < height; ++y)
    {
        const uint16_t *row = source + (size_t)source_y * source_width;
        if (staged) {
            memcpy(scratch, row, (size_t)source_width * sizeof(uint16_t));
            row = scratch;
        }
        if ((uint32_t)source_width * 3U == (uint32_t)width * 8U) {
            // 1920 -> 720: floor(x * 8 / 3) repeats offsets 0, 2, 5.
            // Reverse the destination indices only, preserving the sample set.
            if (flip) {
                for (uint32_t x = width, i = 0; x; x -= 3, i += 8) {
                    output[x - 1] = row[i];
                    output[x - 2] = row[i + 2];
                    output[x - 3] = row[i + 5];
                }
            } else {
                for (uint32_t x = 0, i = 0; x < width; x += 3, i += 8) {
                    output[x] = row[i];
                    output[x + 1] = row[i + 2];
                    output[x + 2] = row[i + 5];
                }
            }
        }
        else if ((uint32_t)source_width == (uint32_t)width * 3U) {
            // Fixed 3:1 camera path. Four samples per iteration, with no
            // divisions or remainder/flip branches inside the pixel loop.
            uint32_t x = 0U;
            if (flip) {
                for (; x + 4U <= width; x += 4U) {
                    output[width - 1U - x] = row[x * 3U];
                    output[width - 2U - x] = row[x * 3U + 3U];
                    output[width - 3U - x] = row[x * 3U + 6U];
                    output[width - 4U - x] = row[x * 3U + 9U];
                }
                for (; x < width; ++x) output[width - 1U - x] = row[x * 3U];
            }
            else {
                for (; x + 4U <= width; x += 4U) {
                    output[x] = row[x * 3U];
                    output[x + 1U] = row[x * 3U + 3U];
                    output[x + 2U] = row[x * 3U + 6U];
                    output[x + 3U] = row[x * 3U + 9U];
                }
                for (; x < width; ++x) output[x] = row[x * 3U];
            }
        }
        else if (!camera_scale_rgb565(row, source_width, source_width, 1U,
                                      output, width, width, 1U, flip)) return false;
        memcpy(destination + (size_t)(flip ? height - 1U - y : y) * width,
            output, (size_t)width * sizeof(uint16_t));
        source_y += y_step;
        error += y_rem;
        if (error >= height) { ++source_y; error -= height; }
    }
    return true;
}

// Sample, rotate and convert directly into one internal-RAM row, then burst
// copy to PSRAM. There is no intermediate RGB565 preview to write/read back.
// All three buffers must be separate. Sampling matches scale-then-rotate.
static inline bool camera_scale_rgb565_to_rgb888(const uint16_t *source, size_t source_pixels,
                                                uint16_t source_width, uint16_t source_height,
                                                uint8_t *destination, size_t destination_bytes,
                                                uint16_t width, uint16_t height, bool flip,
                                                uint8_t *scratch, size_t scratch_bytes)
{
    const size_t stride = (size_t)width * 3U;
    if (source == NULL || destination == NULL || scratch == NULL || destination == scratch ||
        (const void *)source == destination || (const void *)source == scratch ||
        source_width == 0U || source_height == 0U || width == 0U || height == 0U ||
        source_pixels < (size_t)source_width * source_height ||
        scratch_bytes < stride || destination_bytes / 3U < (size_t)width * height)
        return false;
    const uint32_t x_step = source_width / width, x_rem = source_width % width;
    const uint32_t y_step = source_height / height, y_rem = source_height % height;
    uint32_t source_y = 0U, y_error = 0U;
    for (uint32_t y = 0U; y < height; ++y)
    {
        const uint16_t *row = source + (size_t)source_y * source_width;
        uint32_t source_x = 0U, x_error = 0U;
        for (uint32_t x = 0U; x < width; ++x)
        {
            const uint16_t pixel = row[source_x];
            const size_t output = (size_t)(flip ? width - 1U - x : x) * 3U;
            // Match LVGL's software RGB565 -> RGB888 rounding exactly.
            scratch[output] = (uint8_t)(((pixel & 31U) * 2106U) >> 8U);
            scratch[output + 1U] = (uint8_t)((((pixel >> 5U) & 63U) * 1037U) >> 8U);
            scratch[output + 2U] = (uint8_t)(((pixel >> 11U) * 2106U) >> 8U);
            source_x += x_step;
            x_error += x_rem;
            if (x_error >= width)
            {
                ++source_x;
                x_error -= width;
            }
        }
        memcpy(destination + (size_t)(flip ? height - 1U - y : y) * stride, scratch, stride);
        source_y += y_step;
        y_error += y_rem;
        if (y_error >= height)
        {
            ++source_y;
            y_error -= height;
        }
    }
    return true;
}

// Reverse whole RGB565 pixels, preserving the two bytes of each pixel. This
// works for both the display buffer and the camera's JPEG encoder input.
static inline void camera_rotate_rgb565_180(uint16_t *pixels, size_t pixel_count)
{
    if (pixels == NULL)
        return;
    for (size_t index = 0U; index < pixel_count / 2U; ++index)
    {
        const size_t opposite = pixel_count - 1U - index;
        const uint16_t pixel = pixels[index];
        pixels[index] = pixels[opposite];
        pixels[opposite] = pixel;
    }
}

#ifdef __cplusplus
#include <array>
#include <atomic>

// Shared with the display path and desktop camera simulator.
namespace factory {
// Single producer/consumer triple buffer. The producer and UI each own one
// buffer; a single atomic word exchanges the third, with its ready/flip bits.
// A slow UI retains a complete frame while the producer prepares the next one.
class CameraPreviewBuffer {
public:
    void reset(uint8_t *front, uint8_t *back, uint8_t *middle, bool flip)
    {
        pixels_ = {front, back, middle};
        ready_us_ = {};
        front_ = 0;
        back_ = 1;
        writing_ = false;
        middle_.store(2);
        configure(true, flip);
    }
    void configure(bool enabled, bool flip)
    {
        config_.store((enabled ? kEnabled : 0U) | (flip ? kFlip : 0U));
    }
    bool ready() const
    {
        return (config_.load() & kEnabled) && (middle_.load() & kReady);
    }
    uint8_t *begin(bool &flip)
    {
        const unsigned config = config_.load();
        if (!(config & kEnabled) || writing_) return nullptr;
        writing_ = true;
        flip = (config & kFlip) != 0;
        return pixels_[back_];
    }
    // Returns true if an older completed frame was replaced. Failed writes
    // keep both the UI front and any previously completed frame untouched.
    bool publish(bool ok, bool flip, int64_t ready_us = 0)
    {
        if (!writing_) return false;
        writing_ = false;
        if (!ok) return false;
        ready_us_[back_] = ready_us;
        const unsigned old = middle_.exchange(back_ | kReady | (flip ? kFlip : 0U));
        back_ = old & kIndex;
        return (old & kReady) != 0;
    }
    bool take(uint8_t *&front, int64_t *ready_us = nullptr)
    {
        const unsigned config = config_.load();
        if (!(config & kEnabled) || front != pixels_[front_]) return false;
        unsigned old = middle_.load();
        if (!(old & kReady)) return false;
        const bool current = (old & kFlip) == (config & kFlip);
        // A rejected orientation only clears readiness; it does not give the
        // displayed buffer to the producer. A competing publication is retried
        // on the next UI refresh, without blocking or spinning.
        if (!middle_.compare_exchange_strong(old, current ? front_ : (old & kIndex))) return false;
        if (!current) return false;
        front_ = old & kIndex;
        front = pixels_[front_];
        if (ready_us) *ready_us = ready_us_[front_];
        return true;
    }
    // Only after the producer and consumer stop. The UI still owns its front;
    // return the other two allocations regardless of how often they swapped.
    std::array<uint8_t *, 2> release()
    {
        configure(false, false);
        const std::array<uint8_t *, 2> result{pixels_[back_], pixels_[middle_.load() & kIndex]};
        pixels_ = {};
        front_ = 0;
        back_ = 1;
        middle_.store(2);
        writing_ = false;
        return result;
    }
private:
    static constexpr unsigned kIndex = 3U, kReady = 4U, kFlip = 8U, kEnabled = 16U;
    static_assert(std::atomic<unsigned>::is_always_lock_free);
    std::array<uint8_t *, 3> pixels_{};
    std::array<int64_t, 3> ready_us_{};
    std::atomic<unsigned> middle_{2}, config_{0};
    unsigned front_ = 0, back_ = 1;
    bool writing_ = false;
};
} // namespace factory

namespace factory {
#ifdef ESP_PLATFORM
inline constexpr size_t kCameraCacheLine = CONFIG_CACHE_L2_CACHE_LINE_SIZE;
uint8_t *camera_alloc_preview(size_t bytes);
#endif
// The allocation base and size must already be cache-line aligned. Round a
// window outwards without touching bytes outside that allocation.
inline bool camera_cache_range(size_t allocation, size_t offset, size_t bytes,
                               size_t alignment, size_t &start, size_t &length)
{
    if (!alignment || (alignment & (alignment - 1U)) || allocation % alignment ||
        !bytes || offset > allocation || bytes > allocation - offset) return false;
    const size_t mask = alignment - 1U;
    start = offset & ~mask;
    length = ((offset + bytes + mask) & ~mask) - start;
    return true;
}
} // namespace factory
#endif // __cplusplus
