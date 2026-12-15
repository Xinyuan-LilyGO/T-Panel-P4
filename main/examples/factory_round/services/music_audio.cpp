#include "music_audio.h"
#include "service_context.hpp"
#include <bsp/api/board.hpp>
#include <esp_err.h>
#include <esp_heap_caps.h>
#include <algorithm>
#include <driver/jpeg_decode.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <esp_log.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#define s_board (factory::services::board())
static const char *s_last_error_name = "ESP_OK";
static constexpr char kTag[] = "factory_music";
static bool s_music_heap_logged{};

static void log_music_heap_snapshot()
{
    struct HeapType
    {
        const char *name;
        std::uint32_t capabilities;
    };
    constexpr HeapType heap_types[] = {
        {"INTERNAL", MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT},
        {"JPEG DMA", MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_DEFAULT},
        {"SPIRAM", MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT},
    };

    ESP_LOGI(kTag, "heap snapshot: after music player initialization");
    for (const HeapType &heap : heap_types)
    {
        ESP_LOGI(kTag, "  %-8s free=%u, largest=%u, minimum=%u",
                 heap.name,
                 heap_caps_get_free_size(heap.capabilities),
                 heap_caps_get_largest_free_block(heap.capabilities),
                 heap_caps_get_minimum_free_size(heap.capabilities));
    }
}

static void log_music_diagnostics(const char *reason)
{
    if (s_board == nullptr)
        return;
    const auto music = s_board->musicStatistics();
    const auto audio = s_board->audioStatistics();
    ESP_LOGI(kTag,
             "diagnostics[%s]: music calls=%lu bytes=%lu short=%lu errors=%lu "
             "stall=%lu cmd_timeout=%lu stack_hw=%lu; i2s tx_calls=%lu "
             "tx_bytes=%lu tx_short=%lu tx_timeout=%lu tx_errors=%lu",
             reason != nullptr ? reason : "unknown",
             static_cast<unsigned long>(music.output_calls),
             static_cast<unsigned long>(music.output_bytes),
             static_cast<unsigned long>(music.output_short_writes),
             static_cast<unsigned long>(music.output_errors),
             static_cast<unsigned long>(music.playback_timeouts),
             static_cast<unsigned long>(music.command_timeouts),
             static_cast<unsigned long>(music.task_stack_high_watermark_words),
             static_cast<unsigned long>(audio.tx_calls),
             static_cast<unsigned long>(audio.tx_bytes),
             static_cast<unsigned long>(audio.tx_short_writes),
             static_cast<unsigned long>(audio.tx_timeouts),
             static_cast<unsigned long>(audio.tx_errors));
}

static const char *music_codec_name(bsp::t_panel_p4_round::MusicCodec codec)
{
    using bsp::t_panel_p4_round::MusicCodec;
    switch (codec)
    {
    case MusicCodec::mp3: return "MP3";
    case MusicCodec::wav: return "WAV";
    default: return "UNKNOWN";
    }
}

static void music_event_callback(
    const bsp::t_panel_p4_round::MusicEvent &event, void *)
{
    if (event.type == bsp::t_panel_p4_round::MusicEventType::music_info)
    {
        ESP_LOGI(kTag, "format=%ld Hz, %u ch, %u bit, duration=%lu ms",
                 static_cast<long>(event.format.sample_rate_hz),
                 static_cast<unsigned>(event.format.channels),
                 static_cast<unsigned>(event.format.bits_per_sample),
                 static_cast<unsigned long>(event.duration_ms));
        if (!s_music_heap_logged)
        {
            s_music_heap_logged = true;
            log_music_heap_snapshot();
        }
    }
    else if (event.type == bsp::t_panel_p4_round::MusicEventType::state_changed &&
             event.state == bsp::t_panel_p4_round::MusicState::finished)
    {
        log_music_diagnostics("finished");
    }
    else if (event.type == bsp::t_panel_p4_round::MusicEventType::error)
    {
        ESP_LOGE(kTag, "playback error: %s", esp_err_to_name(event.error));
        log_music_diagnostics("error");
        log_music_heap_snapshot();
    }
}
extern "C" bool music_audio_enter(void)
{
    if (!s_board)
    {
        s_last_error_name = "ESP_ERR_INVALID_STATE";
        return false;
    }
    const esp_err_t result = s_board->setMusicEventCallback(music_event_callback);
    s_last_error_name = esp_err_to_name(result);
    /* Playback is queued to the dedicated music task. A timeout means the
     * command is still pending, so do not make the UI wait for the decoder. */
    return result == ESP_OK || result == ESP_ERR_TIMEOUT;
}
extern "C" bool music_audio_leave(void)
{
    if (!s_board)
    {
        s_last_error_name = "ESP_ERR_INVALID_STATE";
        return false;
    }
    const esp_err_t result = s_board->deinitializeMusic();
    s_last_error_name = esp_err_to_name(result);
    if (result != ESP_OK)
        ESP_LOGE(kTag, "music player deinitialize failed: %s", s_last_error_name);
    return result == ESP_OK;
}
extern "C" bool music_audio_play(const char *path)
{
    if (!s_board)
    {
        s_last_error_name = "ESP_ERR_INVALID_STATE";
        return false;
    }
    bsp::t_panel_p4_round::MusicPlaybackConfig playback_config{};
    // Keep the ES8389/I2S clock fixed and convert each track to the output
    // rate. Reconfiguring the codec while switching tracks is not reliable.
    playback_config.auto_configure_audio = false;
    playback_config.allow_resample = true;
    // 设置拒绝未知格式
    playback_config.reject_unknown_format = true;
    // Recordings retain both microphones on disk; correct their opposite polarity on playback.
    // Normal music tracks keep their original stereo output.
    constexpr char record_directory[] = "/sdcard/record/";
    playback_config.difference_mono = path != nullptr &&
        std::strncmp(path, record_directory, sizeof(record_directory) - 1U) == 0;
    s_board->resetMusicStatistics();
    const esp_err_t result = s_board->playMusicFile(path, playback_config);
    s_last_error_name = esp_err_to_name(result);
    return result == ESP_OK;
}
extern "C" const char *music_audio_last_error_name(void) { return s_last_error_name; }
extern "C" void music_audio_pause(bool paused)
{
    if (s_board)
        (void)s_board->pauseMusic(paused);
}
extern "C" void music_audio_stop(void)
{
    if (s_board)
    {
        log_music_diagnostics("stop");
        (void)s_board->stopMusic();
    }
}
extern "C" bool music_audio_is_playing(void) { return s_board && s_board->isMusicPlaying(); }
extern "C" bool music_audio_is_paused(void) { return s_board && s_board->isMusicPaused(); }
extern "C" music_audio_state_t music_audio_state(void)
{
    if (!s_board)
        return MUSIC_AUDIO_STATE_IDLE;
    return static_cast<music_audio_state_t>(s_board->musicState());
}
extern "C" void music_audio_get_format(music_audio_format_t *format)
{
    if (!format)
        return;
    *format = {};
    format->codec = "UNKNOWN";
    if (!s_board)
        return;
    const bsp::t_panel_p4_round::MusicFormat bsp_format = s_board->musicFormat();
    format->codec = music_codec_name(bsp_format.codec);
    format->sample_rate_hz = bsp_format.sample_rate_hz;
    format->bitrate_bps = bsp_format.bitrate_bps;
    format->channels = bsp_format.channels;
    format->bits_per_sample = bsp_format.bits_per_sample;
}
extern "C" uint32_t music_audio_position_ms(void) { return s_board ? s_board->musicPositionMs() : 0; }
extern "C" uint32_t music_audio_duration_ms(void) { return s_board ? s_board->musicDurationMs() : 0; }
extern "C" uint8_t music_audio_level_percent(void) { return s_board ? s_board->musicLevelPercent() : 0; }
extern "C" bool music_audio_current_path(char *path, size_t size)
{
    if (path == nullptr || size == 0U)
        return false;
    path[0] = '\0';
    if (s_board == nullptr)
        return false;
    s_board->getCurrentMusicPath(path, size);
    return path[0] != '\0';
}
extern "C" void music_audio_get_waveform(int16_t *samples, size_t count)
{
    if (s_board != nullptr)
        s_board->getMusicWaveform(samples, count);
    else if (samples != nullptr)
        std::memset(samples, 0, count * sizeof(*samples));
}
extern "C" bool music_audio_probe_duration(const char *path, uint32_t *duration_ms)
{
    if (duration_ms != nullptr)
        *duration_ms = 0U;
    if (s_board == nullptr || path == nullptr || duration_ms == nullptr)
        return false;
    bsp::t_panel_p4_round::MusicProbe probe{};
    if (s_board->probeMusicFile(path, probe) != ESP_OK)
        return false;
    *duration_ms = probe.duration_ms;
    return probe.duration_ms > 0U;
}
extern "C" bool music_audio_seek_ms(uint32_t position_ms)
{
    if (!s_board)
        return false;
    const esp_err_t result = s_board->seekMusicMs(position_ms);
    if (result != ESP_OK)
        ESP_LOGW(kTag, "music seek failed position=%lu: %s",
                 static_cast<unsigned long>(position_ms), esp_err_to_name(result));
    return result == ESP_OK;
}
extern "C" void music_audio_set_volume_percent(int32_t percent)
{
    if (!s_board)
        return;
    if (percent < 0)
        percent = 0;
    else if (percent > 100)
        percent = 100;
    constexpr float minimum_db = -95.5F;
    constexpr float maximum_db = 32.0F;
    const float db = minimum_db +
                     (maximum_db - minimum_db) * static_cast<float>(percent) / 100.0F;
    (void)s_board->setAudioVolumeDb(db);
}
extern "C" uint8_t music_audio_get_volume_percent(void)
{
    if (!s_board || !s_board->isAudioInitialized())
        return 0U;
    constexpr float minimum_db = -95.5F;
    constexpr float maximum_db = 32.0F;
    const float db = s_board->audioVolumeDb();
    const float ratio = (db - minimum_db) / (maximum_db - minimum_db);
    if (ratio <= 0.0F)
        return 0U;
    if (ratio >= 1.0F)
        return 100U;
    return static_cast<uint8_t>(ratio * 100.0F + 0.5F);
}

namespace
{
    constexpr auto kMetadataCaps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    constexpr unsigned kSide = MUSIC_COVER_SIDE;

    uint16_t rgb565(uint16_t pixel) { return pixel; }
    uint16_t rgb565(uint8_t gray)
    {
        return ((gray >> 3) << 11) | ((gray >> 2) << 5) | (gray >> 3);
    }

    template <typename Pixel>
    void scaleCover(const Pixel *src, unsigned stride, unsigned width, unsigned height,
                    uint16_t *pixels)
    {
        const unsigned longest = std::max(width, height);
        const unsigned w = std::max(1U, width * kSide / longest);
        const unsigned h = std::max(1U, height * kSide / longest);
        const unsigned left = (kSide - w) / 2;
        const unsigned top = (kSide - h) / 2;
        for (unsigned y = 0; y < h; ++y)
        {
            const auto *row = src + ((2 * y + 1) * height / (2 * h)) * stride;
            for (unsigned x = 0; x < w; ++x)
                pixels[(top + y) * kSide + left + x] = rgb565(row[(2 * x + 1) * width / (2 * w)]);
        }
    }

    // IDF 5.5's get_info scans for the first SOF0 byte pair, even inside
    // EXIF thumbnails. Walk segment boundaries to find the main frame.
    bool coverHeader(const std::vector<uint8_t> &jpeg, jpeg_decode_picture_info_t &info)
    {
        if (jpeg.size() < 12 || jpeg[0] != 0xff || jpeg[1] != 0xd8)
            return false;
        size_t pos = 2;
        while (pos + 4 <= jpeg.size() && jpeg[pos] == 0xff)
        {
            const auto marker = jpeg[pos + 1];
            const auto *segment = jpeg.data() + pos + 2;
            const size_t length = (segment[0] << 8) | segment[1];
            if (length < 2 || length > jpeg.size() - pos - 2)
                return false;
            if (marker == 0xda)
                return info.width && info.height && pos + 2 + length < jpeg.size();
            if (marker == 0xc0)
            {
                if (info.width || length < 11 || segment[2] != 8)
                    return false;
                info.height = (segment[3] << 8) | segment[4];
                info.width = (segment[5] << 8) | segment[6];
                if (segment[7] == 1 && length == 11 && segment[9] == 0x11)
                    info.sample_method = JPEG_DOWN_SAMPLING_GRAY;
                else if (segment[7] == 3 && length == 17 && segment[12] == 0x11 && segment[15] == 0x11)
                {
                    switch (segment[9])
                    {
                    case 0x11: info.sample_method = JPEG_DOWN_SAMPLING_YUV444; break;
                    case 0x21: info.sample_method = JPEG_DOWN_SAMPLING_YUV422; break;
                    case 0x22: info.sample_method = JPEG_DOWN_SAMPLING_YUV420; break;
                    default: return false;
                    }
                }
                else
                    return false;
            }
            else if (marker != 0xc4 && marker != 0xdb && marker != 0xdd &&
                     marker != 0xfe && (marker < 0xe0 || marker > 0xef))
                return false;
            pos += 2 + length;
        }
        return false;
    }

    esp_err_t decodeCover(const std::vector<uint8_t> &jpeg, uint16_t *pixels)
    {
        jpeg_decode_picture_info_t info{};
        if (!coverHeader(jpeg, info) || info.width > 4096 || info.height > 4096 ||
            (info.width * info.height) % 8 != 0)
            return ESP_ERR_NOT_SUPPORTED;

        // The P4 pads each scanline and the last row to whole JPEG MCUs.
        const bool gray = info.sample_method == JPEG_DOWN_SAMPLING_GRAY;
        const unsigned blockWidth = gray || info.sample_method == JPEG_DOWN_SAMPLING_YUV444 ? 8 : 16;
        const unsigned blockHeight = info.sample_method == JPEG_DOWN_SAMPLING_YUV420 ? 16 : 8;
        const unsigned stride = (info.width + blockWidth - 1) / blockWidth * blockWidth;
        const unsigned rows = (info.height + blockHeight - 1) / blockHeight * blockHeight;
        const size_t bytes = stride * rows * (gray ? 1U : 2U);
        if (bytes > 12U * 1024 * 1024)
            return ESP_ERR_INVALID_SIZE;

        jpeg_decode_memory_alloc_cfg_t mem{};
        mem.buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER;
        size_t allocated = 0;
        auto *raw = static_cast<uint8_t *>(jpeg_alloc_decoder_mem(bytes, &mem, &allocated));
        if (!raw)
            return ESP_ERR_NO_MEM;

        jpeg_decode_engine_cfg_t engine{};
        engine.timeout_ms = 500;
        jpeg_decoder_handle_t decoder = nullptr;
        esp_err_t status = jpeg_new_decoder_engine(&engine, &decoder);
        if (status == ESP_ERR_NO_MEM)
        {
            constexpr auto caps = MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL | MALLOC_CAP_DEFAULT;
            ESP_LOGW(kTag, "JPEG DMA free=%u largest=%u",
                     unsigned(heap_caps_get_free_size(caps)),
                     unsigned(heap_caps_get_largest_free_block(caps)));
        }
        if (status == ESP_OK)
        {
            jpeg_decode_cfg_t cfg{};
            cfg.output_format = gray ? JPEG_DECODE_OUT_FORMAT_GRAY : JPEG_DECODE_OUT_FORMAT_RGB565;
            cfg.rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR; // Native little-endian RGB565.
            cfg.conv_std = JPEG_YUV_RGB_CONV_STD_BT601;
            uint32_t written = 0;
            status = jpeg_decoder_process(decoder, &cfg, jpeg.data(), jpeg.size(), raw, allocated, &written);
            jpeg_del_decoder_engine(decoder);
            if (status == ESP_OK && written != bytes)
                status = ESP_ERR_INVALID_SIZE;
            if (status == ESP_OK)
            {
                if (gray)
                    scaleCover(raw, stride, info.width, info.height, pixels);
                else
                    scaleCover(reinterpret_cast<const uint16_t *>(raw), stride, info.width, info.height, pixels);
            }
        }
        heap_caps_free(raw);
        return status;
    }

    // A single worker drains the latest request. No LVGL objects cross tasks.
    portMUX_TYPE metadataLock = portMUX_INITIALIZER_UNLOCKED;
    uint32_t generation{};
    char pendingPath[192]{};
    bool workerActive{};
    music_metadata_t *ready{};

    bool currentRequest(uint32_t request)
    {
        portENTER_CRITICAL(&metadataLock);
        const bool current = request == generation;
        portEXIT_CRITICAL(&metadataLock);
        return current;
    }

    void readMetadata(char *path, uint32_t request, music_metadata_t &result)
    {
        std::vector<uint8_t> cover;
        std::string lyrics;
        if (s_board)
            (void)s_board->getMusicMetadata(path, cover, lyrics);
        if (!currentRequest(request))
            return;
        lyrics.copy(result.embedded_lyrics, sizeof(result.embedded_lyrics) - 1);
        char *ext = std::strrchr(path, '.');
        if (ext && std::strlen(ext) == 4)
        {
            std::memcpy(ext, ".lrc", 5);
            if (FILE *file = std::fopen(path, "rb"))
            {
                (void)std::fread(result.external_lyrics, 1, sizeof(result.external_lyrics) - 1, file);
                std::fclose(file);
            }
        }
        if (!cover.empty() && currentRequest(request))
        {
            const auto start = esp_timer_get_time();
            const esp_err_t status = decodeCover(cover, result.pixels);
            result.has_cover = status == ESP_OK;
            ESP_LOGI(kTag, "cover HW JPEG: %u bytes, %s, %u ms", unsigned(cover.size()),
                     esp_err_to_name(status), unsigned((esp_timer_get_time() - start) / 1000));
        }
    }

    void metadataTask(void *)
    {
        for (;;)
        {
            char path[sizeof(pendingPath)];
            portENTER_CRITICAL(&metadataLock);
            if (!pendingPath[0])
            {
                workerActive = false;
                portEXIT_CRITICAL(&metadataLock);
                break;
            }
            const uint32_t request = generation;
            std::memcpy(path, pendingPath, sizeof(path));
            pendingPath[0] = '\0';
            portEXIT_CRITICAL(&metadataLock);

            auto *result = static_cast<music_metadata_t *>(
                heap_caps_calloc(1, sizeof(music_metadata_t), kMetadataCaps));
            if (result)
                readMetadata(path, request, *result);
            else
                ESP_LOGW(kTag, "metadata allocation failed");

            portENTER_CRITICAL(&metadataLock);
            if (request == generation)
            {
                ready = result;
                result = nullptr;
            }
            portEXIT_CRITICAL(&metadataLock);
            heap_caps_free(result);
        }
        vTaskDeleteWithCaps(nullptr);
    }
}

extern "C" void music_audio_request_metadata(const char *path)
{
    const size_t length = path ? std::strlen(path) : 0;
    portENTER_CRITICAL(&metadataLock);
    ++generation;
    auto *old = ready;
    ready = nullptr;
    pendingPath[0] = '\0';
    if (length && length < sizeof(pendingPath))
        std::memcpy(pendingPath, path, length + 1);
    const bool start = pendingPath[0] && !workerActive;
    if (start)
        workerActive = true;
    portEXIT_CRITICAL(&metadataLock);
    heap_caps_free(old);

    if (start && xTaskCreatePinnedToCoreWithCaps(metadataTask, "music_cover", 8192, nullptr,
                                                 2, nullptr, 0, kMetadataCaps) != pdPASS)
    {
        portENTER_CRITICAL(&metadataLock);
        workerActive = false;
        pendingPath[0] = '\0';
        portEXIT_CRITICAL(&metadataLock);
        ESP_LOGW(kTag, "could not start metadata task");
    }
}

extern "C" void music_audio_cancel_metadata(void)
{
    music_audio_request_metadata(nullptr);
}

extern "C" music_metadata_t *music_audio_take_metadata(void)
{
    portENTER_CRITICAL(&metadataLock);
    auto *result = ready;
    ready = nullptr;
    portEXIT_CRITICAL(&metadataLock);
    return result;
}

extern "C" void music_audio_free_metadata(music_metadata_t *metadata)
{
    heap_caps_free(metadata);
}

namespace
{
    std::uint32_t read_be32(const std::uint8_t *data)
    {
        return (static_cast<std::uint32_t>(data[0]) << 24U) |
               (static_cast<std::uint32_t>(data[1]) << 16U) |
               (static_cast<std::uint32_t>(data[2]) << 8U) |
               static_cast<std::uint32_t>(data[3]);
    }

    std::uint32_t read_synchsafe32(const std::uint8_t *data)
    {
        return (static_cast<std::uint32_t>(data[0] & 0x7FU) << 21U) |
               (static_cast<std::uint32_t>(data[1] & 0x7FU) << 14U) |
               (static_cast<std::uint32_t>(data[2] & 0x7FU) << 7U) |
               static_cast<std::uint32_t>(data[3] & 0x7FU);
    }

    void copy_id3_text(const std::uint8_t *data, std::size_t size,
                       char *output, std::size_t output_size)
    {
        if (output == nullptr || output_size == 0U)
            return;
        output[0] = '\0';
        if (data == nullptr || size < 2U)
            return;

        const std::uint8_t encoding = data[0];
        const std::uint8_t *text = data + 1U;
        std::size_t text_size = size - 1U;
        if (encoding == 1U || encoding == 2U)
        {
            if (text_size >= 2U && ((text[0] == 0xFFU && text[1] == 0xFEU) ||
                                    (text[0] == 0xFEU && text[1] == 0xFFU)))
            {
                text += 2U;
                text_size -= 2U;
            }
            std::size_t written = 0U;
            for (std::size_t index = 0U; index + 1U < text_size &&
                                         written + 1U < output_size;
                 index += 2U)
            {
                const std::uint8_t value = encoding == 1U ? text[index] : text[index + 1U];
                if (value == 0U)
                    break;
                output[written++] = static_cast<char>(value);
            }
            output[written] = '\0';
            return;
        }

        std::size_t written = 0U;
        while (written < text_size && written + 1U < output_size && text[written] != 0U)
        {
            output[written] = static_cast<char>(text[written]);
            ++written;
        }
        output[written] = '\0';
    }
}

extern "C" bool music_audio_read_metadata(const char *path,
                                          char *title, size_t title_size,
                                          char *artist, size_t artist_size,
                                          char *album, size_t album_size)
{
    if (title != nullptr && title_size > 0U)
        title[0] = '\0';
    if (artist != nullptr && artist_size > 0U)
        artist[0] = '\0';
    if (album != nullptr && album_size > 0U)
        album[0] = '\0';
    if (path == nullptr)
        return false;

    FILE *file = std::fopen(path, "rb");
    if (file == nullptr)
        return false;
    std::uint8_t header[10]{};
    const bool has_header = std::fread(header, 1, sizeof(header), file) == sizeof(header) &&
                            std::memcmp(header, "ID3", 3) == 0;
    if (!has_header)
    {
        std::fclose(file);
        return false;
    }

    const std::uint8_t version = header[3];
    const std::uint32_t tag_size = read_synchsafe32(header + 6U);
    std::uint32_t offset = 0U;
    bool found = false;
    bool title_done = title == nullptr || title_size == 0U;
    bool artist_done = artist == nullptr || artist_size == 0U;
    bool album_done = album == nullptr || album_size == 0U;
    while (offset + 10U <= tag_size)
    {
        std::uint8_t frame[10]{};
        if (std::fread(frame, 1, sizeof(frame), file) != sizeof(frame))
            break;
        if (frame[0] == 0U && frame[1] == 0U && frame[2] == 0U && frame[3] == 0U)
            break;
        const std::uint32_t frame_size = version >= 4U
                                             ? read_synchsafe32(frame + 4U)
                                             : read_be32(frame + 4U);
        if (frame_size == 0U || frame_size > tag_size - offset - 10U)
            break;
        char *output = nullptr;
        std::size_t output_size = 0U;
        if (std::memcmp(frame, "TIT2", 4) == 0)
        {
            output = title;
            output_size = title_size;
            title_done = true;
        }
        else if (std::memcmp(frame, "TPE1", 4) == 0)
        {
            output = artist;
            output_size = artist_size;
            artist_done = true;
        }
        else if (std::memcmp(frame, "TALB", 4) == 0)
        {
            output = album;
            output_size = album_size;
            album_done = true;
        }
        if (output != nullptr)
        {
            std::vector<std::uint8_t> payload(frame_size);
            if (std::fread(payload.data(), 1, payload.size(), file) != payload.size())
                break;
            copy_id3_text(payload.data(), payload.size(), output, output_size);
            found = output[0] != '\0' || found;
        }
        else if (std::fseek(file, static_cast<long>(frame_size), SEEK_CUR) != 0)
            break;
        offset += 10U + frame_size;
        if (title_done && artist_done && album_done)
            break;
    }
    std::fclose(file);
    return found;
}
