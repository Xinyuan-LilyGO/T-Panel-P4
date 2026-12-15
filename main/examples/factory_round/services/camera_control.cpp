#include "camera_control.h"
#include "service_context.hpp"
#include "libs/tjpgd/tjpgd.h"

#include <bsp/api/board.hpp>
#include <esp_err.h>
#include <esp_log.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <driver/jpeg_encode.h>
#include <cstring>
#include <strings.h>
#include <cstdio>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include <atomic>
#include <algorithm>
#include <dirent.h>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

namespace
{
constexpr char kTag[] = "factory_camera";
#define s_board (factory::services::board())
esp_err_t s_last_error{ESP_OK};
std::atomic<bool> s_capture_busy{false};
std::atomic<bool> s_capture_frame_pending{false};
std::atomic<int> s_capture_result{0};
std::atomic<unsigned> s_camera_generation{0};
char s_capture_path[192]{};
SemaphoreHandle_t s_frame_mutex{};
SemaphoreHandle_t s_preview_done{};
TaskHandle_t s_preview_task{};
std::atomic<bool> s_preview_stop{true};
factory::CameraPreviewBuffer s_preview;
uint16_t s_preview_width{}, s_preview_height{};
uint8_t *s_preview_row{};
size_t s_preview_row_pixels{};
int64_t s_handoff_total_us{}, s_handoff_max_us{};
unsigned s_handoff_frames{};
struct PreviewTiming {
    int64_t wait_us{}, sample_us{};
};

class FrameLock {
public:
    FrameLock() { xSemaphoreTake(s_frame_mutex, portMAX_DELAY); }
    ~FrameLock() { xSemaphoreGive(s_frame_mutex); }
};

void stop_preview()
{
    if (s_preview_task != nullptr)
    {
        s_preview_stop.store(true);
        xTaskNotifyGive(s_preview_task);
        xSemaphoreTake(s_preview_done, portMAX_DELAY);
        s_preview_task = nullptr;
    }
    for (auto *pixels : s_preview.release()) heap_caps_free(pixels);
    heap_caps_free(s_preview_row);
    s_preview_row = nullptr;
    s_preview_row_pixels = 0;
}
}

extern "C" bool camera_control_enter(void)
{
    if (s_board == nullptr)
    {
        s_last_error = ESP_ERR_INVALID_STATE;
        return false;
    }

    // Retained by the service: capture may still be encoding a private copy
    // after the page exits, so this mutex is never deleted by page teardown.
    if (s_frame_mutex == nullptr)
        s_frame_mutex = xSemaphoreCreateMutex();
    if (s_frame_mutex == nullptr)
    {
        s_last_error = ESP_ERR_NO_MEM;
        return false;
    }

    FrameLock lock;
    s_last_error = s_board->initializeCamera();
    if (s_last_error == ESP_OK)
        s_last_error = s_board->startCameraStreaming();
    if (s_last_error != ESP_OK)
        ESP_LOGE(kTag, "camera page start failed: %s", esp_err_to_name(s_last_error));
    return s_last_error == ESP_OK;
}

extern "C" bool camera_control_leave(void)
{
    ++s_camera_generation; // Reject a capture queued by a previous page session.
    stop_preview();
    if (s_board == nullptr)
    {
        s_last_error = ESP_ERR_INVALID_STATE;
        return false;
    }
    if (s_frame_mutex == nullptr)
        return true;
    // A capture releases this lock immediately after copying the source frame.
    // Its later JPEG/SD work does not access camera resources.
    FrameLock lock;
    if (!s_board->isCameraInitialized())
    {
        s_last_error = ESP_OK;
        return true;
    }

    s_last_error = s_board->deinitializeCamera();
    if (s_last_error != ESP_OK)
        ESP_LOGE(kTag, "camera page deinitialize failed: %s", esp_err_to_name(s_last_error));
    return s_last_error == ESP_OK;
}

extern "C" const char *camera_control_last_error_name(void)
{
    return esp_err_to_name(s_last_error);
}

static bool read_frame_rgb565(uint8_t *destination,
                             size_t destination_bytes,
                             uint16_t destination_width,
                             uint16_t destination_height,
                             bool flip_180, PreviewTiming *timing)
{
    if (!s_board || !s_frame_mutex || !destination || !destination_width || !destination_height ||
        destination_bytes / sizeof(uint16_t) < size_t(destination_width) * destination_height)
        return false;
    const int64_t wait_start = esp_timer_get_time();
    FrameLock lock;
    if (s_capture_frame_pending.load()) return false;
    bsp::t_panel_p4_round::CameraFrame frame{};
    if (s_board->acquireCameraFrame(frame, 120U) != ESP_OK || !frame.data) return false;
    const auto mode = s_board->cameraModeInfo();
    const int64_t sample_start = esp_timer_get_time();
    const bool ok = camera_sample_rgb565_rows(reinterpret_cast<const uint16_t *>(frame.data),
        frame.size / sizeof(uint16_t), mode.width, mode.height,
        reinterpret_cast<uint16_t *>(destination), destination_bytes / sizeof(uint16_t),
        destination_width, destination_height, flip_180,
        reinterpret_cast<uint16_t *>(s_preview_row), s_preview_row_pixels);
    if (timing) {
        timing->wait_us = sample_start - wait_start;
        timing->sample_us = esp_timer_get_time() - sample_start;
    }
    (void)s_board->releaseCameraFrame(frame.data);
    return ok;
}

static void camera_preview_task(void *)
{
    // The sensor's frame-ready semaphore paces acquisition. A third preview
    // buffer lets sampling continue while a complete frame waits for the UI.
    int64_t report_start = esp_timer_get_time();
    int64_t wait_us = 0, sample_us = 0, gap_us = 0, previous_complete = 0;
    unsigned frames = 0, failures = 0, replaced = 0;
    uint32_t source_frames = s_board->cameraStatistics().received_frames;
    while (!s_preview_stop.load())
    {
        TickType_t retry_delay = pdMS_TO_TICKS(100);
        bool flip = false;
        if (uint8_t *back = s_preview.begin(flip))
        {
            PreviewTiming timing;
            const int64_t start = esp_timer_get_time();
            const bool ok = read_frame_rgb565(back,
                static_cast<size_t>(s_preview_width) * s_preview_height * sizeof(uint16_t),
                s_preview_width, s_preview_height, flip, &timing);
            if (ok)
            {
                ++frames;
                wait_us += timing.wait_us;
                sample_us += timing.sample_us;
                if (previous_complete) gap_us += start - previous_complete;
            }
            if (!ok) ++failures;
            const int64_t completed = esp_timer_get_time();
            if (s_preview.publish(ok, flip, completed)) ++replaced;
            previous_complete = ok ? completed : 0;
            retry_delay = ok ? 0 : pdMS_TO_TICKS(10);
        }
        else previous_complete = 0;
        const int64_t now = esp_timer_get_time();
        if (now - report_start >= 2000000)
        {
            const auto statistics = s_board->cameraStatistics();
            const unsigned samples = frames != 0U ? frames : 1U;
            ESP_LOGI(kTag, "preview %u frames/%ums, sensor %u frames, failed %u; avg wait/sample/gap=%u/%u/%u us; replaced %u",
                frames, (unsigned)((now - report_start) / 1000),
                (unsigned)(statistics.received_frames - source_frames), failures,
                (unsigned)(wait_us / samples), (unsigned)(sample_us / samples),
                (unsigned)(gap_us / samples), replaced);
            report_start = now;
            source_frames = statistics.received_frames;
            wait_us = sample_us = gap_us = 0;
            frames = failures = replaced = 0;
        }
        if (retry_delay && !s_preview_stop.load())
            (void)ulTaskNotifyTake(pdTRUE, retry_delay);
    }
    // No camera/buffer access after signaling teardown. The semaphore is kept
    // by the service so an immediate reopen cannot delete it under this task.
    xSemaphoreGive(s_preview_done);
    vTaskDelete(nullptr);
}

uint8_t *factory::camera_alloc_preview(size_t bytes)
{
    constexpr size_t mask = kCameraCacheLine - 1;
    if (!bytes || bytes > SIZE_MAX - mask) return nullptr;
    return static_cast<uint8_t *>(heap_caps_aligned_alloc(
        kCameraCacheLine, (bytes + mask) & ~mask, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

extern "C" bool camera_control_preview_start(uint16_t width, uint16_t height, bool flip_180,
                                              uint8_t *front_pixels)
{
    stop_preview();
    if (s_board == nullptr || !s_board->isCameraStreaming() || !front_pixels || width == 0U || height == 0U)
        return false;
    if (s_preview_done == nullptr)
        s_preview_done = xSemaphoreCreateBinary();
    const size_t bytes = static_cast<size_t>(width) * height * sizeof(uint16_t);
    auto *back = factory::camera_alloc_preview(bytes);
    auto *middle = factory::camera_alloc_preview(bytes);
    s_preview_row_pixels = static_cast<size_t>(s_board->cameraModeInfo().width) + width;
    s_preview_row = static_cast<uint8_t *>(heap_caps_malloc(
        s_preview_row_pixels * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (!s_preview_row) {
        s_preview_row_pixels = width;
        s_preview_row = static_cast<uint8_t *>(heap_caps_malloc(
            s_preview_row_pixels * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
    if (s_preview_done == nullptr || back == nullptr || middle == nullptr || s_preview_row == nullptr)
    {
        heap_caps_free(back);
        heap_caps_free(middle);
        heap_caps_free(s_preview_row);
        s_preview_row = nullptr;
        s_preview_row_pixels = 0;
        s_last_error = ESP_ERR_NO_MEM;
        return false;
    }
    s_preview_width = width;
    s_preview_height = height;
    s_preview.reset(front_pixels, back, middle, flip_180);
    s_handoff_frames = 0;
    s_handoff_total_us = s_handoff_max_us = 0;
    ESP_LOGI(kTag, "preview: 3 RGB565 buffers, %u-byte internal row scratch (%s)",
             unsigned(s_preview_row_pixels * sizeof(uint16_t)),
             s_preview_row_pixels > width ? "staged source" : "direct gather");
    s_preview_stop.store(false);
    if (xTaskCreate(camera_preview_task, "camera_preview", 4096, nullptr, 4, &s_preview_task) != pdPASS)
    {
        s_preview_task = nullptr;
        s_preview_stop.store(true);
        stop_preview();
        s_last_error = ESP_ERR_NO_MEM;
        return false;
    }
    return true;
}

extern "C" void camera_control_preview_configure(bool enabled, bool flip_180)
{
    s_preview.configure(enabled, flip_180);
    if (s_preview_task != nullptr)
        xTaskNotifyGive(s_preview_task);
}

extern "C" bool camera_control_preview_take_frame(uint8_t **front_pixels)
{
    int64_t ready_us = 0;
    if (front_pixels == nullptr || !s_preview.take(*front_pixels, &ready_us))
        return false;
    const int64_t age = esp_timer_get_time() - ready_us;
    s_handoff_total_us += age;
    if (age > s_handoff_max_us) s_handoff_max_us = age;
    if (++s_handoff_frames == 32U) {
        ESP_LOGI(kTag, "preview handoff ready avg/max=%u/%u us (32 frames)",
                 unsigned(s_handoff_total_us / 32U), unsigned(s_handoff_max_us));
        s_handoff_frames = 0;
        s_handoff_total_us = s_handoff_max_us = 0;
    }
    return true;
}

extern "C" bool camera_control_preview_ready(void)
{
    return s_preview.ready();
}

extern "C" bool camera_control_get_mode(uint16_t *width, uint16_t *height,
                                        uint8_t *frames_per_second)
{
    if (s_board == nullptr || width == nullptr || height == nullptr ||
        frames_per_second == nullptr || !s_board->isCameraInitialized())
        return false;
    const auto mode = s_board->cameraModeInfo();
    *width = mode.width;
    *height = mode.height;
    *frames_per_second = mode.frames_per_second;
    return *width != 0U && *height != 0U;
}

static uint8_t *copy_capture_frame(uint32_t &width, uint32_t &height, size_t &input_size, unsigned generation)
{
    FrameLock lock;
    if (generation != s_camera_generation.load() || !s_board->isCameraStreaming())
        return nullptr;
    bsp::t_panel_p4_round::CameraFrame frame{};
    if (s_board->acquireCameraFrame(frame, 2000U) != ESP_OK || frame.data == nullptr)
    {
        ESP_LOGW(kTag, "capture frame acquire failed");
        return nullptr;
    }
    const auto mode = s_board->cameraModeInfo();
    width = mode.width;
    height = mode.height;
    const size_t bytes = static_cast<size_t>(width) * height * 2U;
    uint8_t *input = nullptr;
    if (width != 0U && height != 0U && frame.size >= bytes)
    {
        jpeg_encode_memory_alloc_cfg_t config = {.buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER};
        input = static_cast<uint8_t *>(jpeg_alloc_encoder_mem(bytes, &config, &input_size));
        if (input != nullptr)
            std::memcpy(input, frame.data, bytes);
    }
    // Release the sensor frame before rotation, JPEG encoding and all SD I/O.
    // Teardown can now release the camera while this private copy is saved.
    (void)s_board->releaseCameraFrame(frame.data);
    return input;
}

static bool capture_photo_sync(char *path, size_t path_size, bool flip_180, unsigned generation)
{
    uint32_t width = 0U, height = 0U;
    size_t input_size = 0U;
    uint8_t *input = copy_capture_frame(width, height, input_size, generation);
    s_capture_frame_pending.store(false);
    if (input == nullptr)
        return false;
    if (flip_180)
        camera_rotate_rgb565_180(reinterpret_cast<uint16_t *>(input), static_cast<size_t>(width) * height);
    (void)mkdir("/sdcard/camera", 0777);
    bool saved = false;
    bool candidate_created = false;
    uint32_t encoded_size = 0U;
    FILE *file = nullptr;
    char candidate[192]{};
    for (unsigned index = 0U; index < 1000U; ++index)
    {
        std::snprintf(candidate, sizeof(candidate), "/sdcard/camera/PHOTO_%03u.JPG", index);
        file = std::fopen(candidate, "rb");
        if (file != nullptr)
        {
            std::fclose(file);
            file = nullptr;
            continue;
        }
        if (errno != ENOENT) break;
        file = std::fopen(candidate, "wb");
        candidate_created = file != nullptr;
        break;
    }
    if (file != nullptr)
    {
        jpeg_encode_engine_cfg_t engine_cfg = {.intr_priority = 0, .timeout_ms = 5000};
        jpeg_encode_cfg_t encode_cfg = {
            .height = height, .width = width,
            .src_type = JPEG_ENCODE_IN_FORMAT_RGB565,
            .sub_sample = JPEG_DOWN_SAMPLING_YUV422,
            .image_quality = 85,
        };
        jpeg_encode_memory_alloc_cfg_t mem_cfg = {
            .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER};
        size_t output_size = 0U;
        uint8_t *output = static_cast<uint8_t *>(jpeg_alloc_encoder_mem(
            static_cast<size_t>(width) * height * 3U, &mem_cfg, &output_size));
        jpeg_encoder_handle_t encoder = nullptr;
        if (input != nullptr && output != nullptr &&
            jpeg_new_encoder_engine(&engine_cfg, &encoder) == ESP_OK &&
            jpeg_encoder_process(encoder, &encode_cfg,
                                 input, static_cast<uint32_t>(input_size), output,
                                 static_cast<uint32_t>(output_size), &encoded_size) == ESP_OK)
        {
            saved = std::fwrite(output, 1, encoded_size, file) == encoded_size &&
                    std::ferror(file) == 0;
            saved = saved && std::fflush(file) == 0 && fsync(fileno(file)) == 0;
        }
        if (std::fclose(file) != 0) saved = false;
        if (encoder != nullptr)
            (void)jpeg_del_encoder_engine(encoder);
        std::free(output);
    }
    if (file == nullptr)
        ESP_LOGW(kTag, "capture file open failed path=%s errno=%d", candidate, errno);
    std::free(input);
    if (!saved)
    {
        ESP_LOGW(kTag, "capture save failed path=%s errno=%d", candidate, errno);
        if (candidate_created && candidate[0] != '\0')
            std::remove(candidate);
        return false;
    }
    ESP_LOGI(kTag, "capture saved path=%s bytes=%u", candidate,
             static_cast<unsigned>(encoded_size));
    std::snprintf(path, path_size, "%s", candidate);
    return true;
}

static void camera_capture_task(void *argument)
{
    char path[192]{};
    const uintptr_t request = reinterpret_cast<uintptr_t>(argument);
    const bool flip_180 = (request & 1U) != 0U;
    const bool ok = capture_photo_sync(path, sizeof(path), flip_180, static_cast<unsigned>(request >> 1U));
    if (ok)
        std::snprintf(s_capture_path, sizeof(s_capture_path), "%s", path);
    s_capture_result = ok ? 1 : -1;
    s_capture_busy = false;
    vTaskDelete(nullptr);
}

extern "C" bool camera_control_capture_photo(char *path, size_t path_size, bool flip_180)
{
    if (s_board == nullptr || s_frame_mutex == nullptr || !s_board->isCameraStreaming() ||
        s_capture_busy.exchange(true))
        return false;
    s_capture_path[0] = '\0';
    s_capture_result = 0;
    s_capture_frame_pending.store(true);
    const uintptr_t request = (static_cast<uintptr_t>(s_camera_generation.load()) << 1U) | flip_180;
    if (xTaskCreate(camera_capture_task, "camera_save", 8192,
                    reinterpret_cast<void *>(request), 5, nullptr) != pdPASS)
    {
        s_capture_frame_pending.store(false);
        s_capture_result = -1;
        s_capture_busy = false;
        return false;
    }
    if (path != nullptr && path_size > 0U)
        path[0] = '\0';
    return true;
}

extern "C" int camera_control_capture_status(char *path, size_t path_size)
{
    if (s_capture_busy.load())
        return 0;
    if (path != nullptr && path_size > 0U)
        std::snprintf(path, path_size, "%s", s_capture_path);
    return s_capture_result.load();
}

extern "C" bool camera_control_delete_photo(const char *path)
{
    constexpr char kPhotoPrefix[] = "/sdcard/camera/";
    if (path == nullptr || std::strncmp(path, kPhotoPrefix, sizeof(kPhotoPrefix) - 1U) != 0)
        return false;
    /* Only allow a direct JPEG entry; reject path traversal or subdirectories. */
    const char *name = path + sizeof(kPhotoPrefix) - 1U;
    if (*name == '\0' || std::strchr(name, '/') != nullptr ||
        std::strchr(name, '\\') != nullptr)
        return false;
    const char *extension = std::strrchr(path, '.');
    if (extension == nullptr || (strcasecmp(extension, ".JPG") != 0 &&
                                strcasecmp(extension, ".JPEG") != 0))
        return false;
    return std::remove(path) == 0;
}

namespace {
constexpr char kPhotoDir[] = "/sdcard/camera";

struct GalleryJob {
    size_t page{};
    std::string paths[CAMERA_PAGE_SIZE];
    camera_gallery_t result{};
    std::atomic<bool> cancelled{false};
    std::atomic<int> ready{-1};
    ~GalleryJob() {
        for (auto *pixels : result.pixels) heap_caps_free(const_cast<uint16_t *>(pixels));
    }
};
// UI and worker each retain the job until they finish using its buffers.
std::shared_ptr<GalleryJob> s_gallery_job;

struct PhotoJob {
    std::string path;
    camera_photo_t result{};
    std::atomic<bool> cancelled{false};
    std::atomic<bool> done{false};
    ~PhotoJob() { heap_caps_free(const_cast<uint16_t *>(result.pixels)); }
};
std::shared_ptr<PhotoJob> s_photo_job;

struct JpegReader {
    FILE *file;
    uint16_t *pixels;
    const std::atomic<bool> &cancelled;
    unsigned width, height;
};

size_t jpeg_input(JDEC *decoder, uint8_t *buffer, size_t size) {
    auto &reader = *static_cast<JpegReader *>(decoder->device);
    if (reader.cancelled.load()) return 0;
    if (!buffer) return std::fseek(reader.file, size, SEEK_CUR) == 0 ? size : 0;
    return std::fread(buffer, 1, size, reader.file);
}

int jpeg_output(JDEC *decoder, void *bitmap, JRECT *rect) {
    auto &reader = *static_cast<JpegReader *>(decoder->device);
    if (reader.cancelled.load()) return 0;
    const unsigned w = decoder->width, h = decoder->height;
    // Only sample output pixels covered by this MCU. LVGL's TJpgDec emits BGR888.
    const unsigned dw = reader.width, dh = reader.height;
    const unsigned x0 = (rect->left * dw + w - 1) / w;
    const unsigned x1 = ((rect->right + 1) * dw + w - 1) / w;
    const unsigned y0 = (rect->top * dh + h - 1) / h;
    const unsigned y1 = ((rect->bottom + 1) * dh + h - 1) / h;
    const unsigned stride = rect->right - rect->left + 1;
    for (unsigned y = y0; y < y1; ++y) {
        const unsigned row = (y * h / dh - rect->top) * stride;
        for (unsigned x = x0; x < x1; ++x) {
            const auto *p = static_cast<const uint8_t *>(bitmap) +
                            3 * (row + x * w / dw - rect->left);
            reader.pixels[y * dw + x] =
                ((p[2] & 0xf8) << 8) | ((p[1] & 0xfc) << 3) | (p[0] >> 3);
        }
    }
    return 1;
}

uint16_t *load_jpeg(const char *path, const std::atomic<bool> &cancelled,
                    camera_photo_t *photo = nullptr) {
    FILE *file = std::fopen(path, "rb");
    if (!file) return nullptr;
    JpegReader reader{file, nullptr, cancelled, CAMERA_THUMB_WIDTH, CAMERA_THUMB_HEIGHT};
    JDEC decoder{};
    void *work = std::malloc(4096);
    if (work && jd_prepare(&decoder, jpeg_input, work, 4096, &reader) == JDR_OK &&
        decoder.width && decoder.height && decoder.width <= 4096 && decoder.height <= 4096) {
        if (photo) {
            const unsigned w = decoder.width, h = decoder.height;
            photo->original_width = w;
            photo->original_height = h;
            if (photo->width * h > photo->height * w)
                photo->width = std::max(1U, (photo->height * w + h / 2) / h);
            else
                photo->height = std::max(1U, (photo->width * h + w / 2) / w);
            reader.width = photo->width;
            reader.height = photo->height;
        }
        reader.pixels = static_cast<uint16_t *>(heap_caps_malloc(
            reader.width * reader.height * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (reader.pixels && jd_decomp(&decoder, jpeg_output, 0) != JDR_OK) {
            heap_caps_free(reader.pixels);
            reader.pixels = nullptr;
        }
    }
    std::free(work);
    std::fclose(file);
    return reader.pixels;
}

void read_photo(PhotoJob &job) {
    auto &photo = job.result;
    photo.name = job.path.c_str() + sizeof(kPhotoDir);
    struct stat info{};
    if (!job.cancelled.load() && stat(job.path.c_str(), &info) == 0) {
        photo.bytes = info.st_size;
        struct tm local{};
        if (info.st_mtime > 0 && localtime_r(&info.st_mtime, &local))
            std::strftime(photo.modified, sizeof(photo.modified), "%Y-%m-%d %H:%M:%S", &local);
        photo.pixels = load_jpeg(job.path.c_str(), job.cancelled, &photo);
    }
    job.done = true;
}

void read_gallery(GalleryJob &job) {
    // A shutter press immediately followed by opening the gallery must not
    // expose the partially written JPEG.
    while (s_capture_busy.load() && !job.cancelled.load()) vTaskDelay(pdMS_TO_TICKS(20));
    if (job.cancelled.load()) return;
    DIR *dir = opendir(kPhotoDir);
    if (!dir) {
        struct stat root{};
        job.result.unavailable = errno != ENOENT || stat("/sdcard", &root) != 0;
        job.ready = 0;
        return;
    }
    struct Photo { std::string path; time_t modified; };
    std::vector<Photo> photos;
    while (!job.cancelled.load()) {
        errno = 0;
        auto *entry = readdir(dir);
        if (!entry) {
            job.result.unavailable = errno != 0;
            break;
        }
        const char *ext = std::strrchr(entry->d_name, '.');
        if (!ext || (strcasecmp(ext, ".jpg") && strcasecmp(ext, ".jpeg"))) continue;
        std::string path = std::string(kPhotoDir) + "/" + entry->d_name;
        struct stat info{};
        if (stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode))
            photos.push_back({std::move(path), info.st_mtime});
    }
    closedir(dir);
    if (job.cancelled.load()) return;
    std::sort(photos.begin(), photos.end(), [](const Photo &a, const Photo &b) {
        return a.modified != b.modified ? a.modified > b.modified : a.path > b.path;
    });
    job.result.pages = (photos.size() + CAMERA_PAGE_SIZE - 1) / CAMERA_PAGE_SIZE;
    const size_t first = std::min(job.page * CAMERA_PAGE_SIZE, photos.size());
    job.result.count = std::min<size_t>(CAMERA_PAGE_SIZE, photos.size() - first);
    job.ready = 0;
    for (size_t i = 0; i < job.result.count && !job.cancelled.load(); ++i) {
        job.paths[i] = std::move(photos[first + i].path);
        job.result.pixels[i] = load_jpeg(job.paths[i].c_str(), job.cancelled);
        job.ready = i + 1;
    }
}

template <typename Job, void (*Read)(Job &)>
bool start_reader(const std::shared_ptr<Job> &job, const char *name, unsigned priority) {
    auto *owner = new (std::nothrow) std::shared_ptr<Job>(job);
    auto task = [](void *arg) {
        auto *worker = static_cast<std::shared_ptr<Job> *>(arg);
        Read(**worker);
        delete worker;
        vTaskDelete(nullptr);
    };
    if (owner && xTaskCreate(task, name, 8192, owner, priority, nullptr) == pdPASS)
        return true;
    delete owner;
    return false;
}
} // namespace

extern "C" bool camera_gallery_open(size_t page) {
    camera_gallery_close();
    auto job = std::make_shared<GalleryJob>();
    job->page = page;
    if (!start_reader<GalleryJob, read_gallery>(job, "camera_album", 3)) return false;
    s_gallery_job = std::move(job);
    return true;
}

extern "C" int camera_gallery_poll(camera_gallery_t *gallery) {
    if (!gallery || !s_gallery_job) return -1;
    const int ready = s_gallery_job->ready.load();
    if (ready < 0) return ready;
    const auto &result = s_gallery_job->result;
    gallery->pages = result.pages;
    gallery->count = result.count;
    gallery->unavailable = result.unavailable;
    // The worker may still be writing the next slot.
    std::copy_n(result.pixels, ready, gallery->pixels);
    return ready;
}

extern "C" void camera_gallery_close(void) {
    camera_photo_close();
    if (s_gallery_job) s_gallery_job->cancelled = true;
    s_gallery_job.reset();
}

extern "C" bool camera_photo_open(size_t slot, uint16_t max_width, uint16_t max_height) {
    camera_photo_close();
    if (!s_gallery_job || !max_width || !max_height || max_width > 720 || max_height > 720 ||
        slot >= CAMERA_PAGE_SIZE || s_gallery_job->ready.load() <= static_cast<int>(slot) ||
        !s_gallery_job->result.pixels[slot]) return false;
    auto job = std::make_shared<PhotoJob>();
    job->path = s_gallery_job->paths[slot];
    job->result.width = max_width;
    job->result.height = max_height;
    if (!start_reader<PhotoJob, read_photo>(job, "camera_photo", 4)) return false;
    s_photo_job = std::move(job);
    return true;
}

extern "C" bool camera_photo_poll(camera_photo_t *photo) {
    if (!photo || !s_photo_job || !s_photo_job->done.load()) return false;
    *photo = s_photo_job->result;
    return true;
}

extern "C" void camera_photo_close(void) {
    if (s_photo_job) s_photo_job->cancelled = true;
    s_photo_job.reset();
}
