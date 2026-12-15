#include "music_runtime.hpp"
#include "music_config.hpp"
#include "music_profile.hpp"
#include <algorithm>
#include <cstring>
#include "esp_heap_caps.h"
#include "freertos/idf_additions.h"
#include <esp_log.h>
#include <esp_timer.h>
#include <esp_gmf_err.h>
#include <esp_audio_simple_player_advance.h>
#include <esp_gmf_pipeline.h>
#if CONFIG_ESP_AUDIO_SIMPLE_PLAYER_RESAMPLE_EN
#include <esp_gmf_rate_cvt.h>
#endif

namespace bsp::T_PANEL_P4_BSP_NAMESPACE::music_pcm_output
{
    constexpr std::size_t kPcmCapacity = music_config::fifo_bytes;
    constexpr std::size_t kPcmChunk = music_config::chunk_bytes;

    bool write_pcm(MusicRuntime *rt, const std::uint8_t *data, int data_size)
    {
        std::uint32_t peak = 0U;
        for (int offset = 0; offset + 1 < data_size; offset += 8)
        {
            std::int16_t sample = 0;
            std::memcpy(&sample, data + offset, sizeof(sample));
            const std::uint32_t magnitude =
                sample == INT16_MIN ? 32768U
                                    : static_cast<std::uint32_t>(sample < 0 ? -sample : sample);
            peak = std::max(peak, magnitude);
        }
        rt->level_percent.store(
            static_cast<std::uint8_t>(std::min<std::uint32_t>(100U, peak * 100U / 32768U)));
        std::array<std::int16_t, 64> waveform{};
        const std::size_t sample_count =
            static_cast<std::size_t>(data_size) / sizeof(std::int16_t);
        for (std::size_t index = 0U; sample_count > 0U && index < waveform.size(); ++index)
        {
            const std::size_t sample_index =
                sample_count > 1U ? index * (sample_count - 1U) / (waveform.size() - 1U) : 0U;
            std::memcpy(&waveform[index], data + sample_index * sizeof(std::int16_t),
                        sizeof(std::int16_t));
        }
        portENTER_CRITICAL(&rt->lock);
        rt->waveform = waveform;
        portEXIT_CRITICAL(&rt->lock);
        std::size_t total = 0U;
        const int64_t deadline =
            esp_timer_get_time() + static_cast<int64_t>(kOutputTimeoutMs) * 1000LL;
        esp_err_t result = ESP_OK;
        while (total < static_cast<std::size_t>(data_size))
        {
            if (rt->playback_done.load() && !rt->pcm.enabled.load())
                return false;
            std::size_t written = 0U;
            const auto left = deadline - esp_timer_get_time();
            if (left <= 0)
            {
                result = ESP_ERR_TIMEOUT;
                break;
            }
            const auto remaining_ms = static_cast<std::uint32_t>((left + 999) / 1000);
            result =
                rt->board->writeAudio(data + total, static_cast<std::size_t>(data_size) - total,
                                      written, remaining_ms);
            total += written;
            rt->output_bytes.fetch_add(static_cast<std::uint32_t>(written));
            if (written == 0U || result != ESP_OK)
                break;
            if (total < static_cast<std::size_t>(data_size))
                ++rt->output_short_writes;
        }
        if (result != ESP_OK || total != static_cast<std::size_t>(data_size))
        {
            ++rt->output_errors;
            rt->last_error.store(result == ESP_OK ? ESP_FAIL : result);
            rt->playback_error.store(true);
            rt->playback_done.store(true);
            return false;
        }
        return true;
    }

    void pcm_writer(void *argument)
    {
        auto &rt = *static_cast<MusicRuntime *>(argument);
        auto &p = rt.pcm;
        alignas(4) std::uint8_t buffer[kPcmChunk];
        while (!p.exiting.load())
        {
            // Publish activity before testing the gate. Control closes it
            // and waits for the in-flight write before touching DMA/FIFO.
            p.busy.store(true);
            if (!p.running.load() || rt.playback_error.load())
            {
                p.busy.store(false);
                xEventGroupWaitBits(rt.command_events, kWakeWriter, pdTRUE, pdFALSE, portMAX_DELAY);
                continue;
            }
            const auto available = xStreamBufferBytesAvailable(p.fifo);
            if (!p.primed && available < p.prefill && !rt.playback_done.load())
            {
                p.busy.store(false);
                vTaskDelay(std::max<TickType_t>(1, pdMS_TO_TICKS(5)));
                continue;
            }
            p.primed = true;
            const auto count = xStreamBufferReceive(p.fifo, buffer, sizeof(buffer),
                                                     pdMS_TO_TICKS(25));
            if (count)
            {
                if (write_pcm(&rt, buffer, count))
                {
                    p.sent += count;
                    rt.position_ms.store(p.position_base + p.sent * 1000ULL / p.rate);
                }
            }
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
            else if (!rt.playback_done.load() && p.running.load())
                ++p.empty_waits;
#endif
            p.busy.store(false);
        }
        p.exited.store(true);
        vTaskDeleteWithCaps(nullptr);
    }

    static void delete_pcm_fifo(StreamBufferHandle_t &fifo)
    {
        if (!fifo)
            return;

        // ESP-IDF 5.5.3 routes vStreamBufferDeleteWithCaps through vSemaphoreDelete.
        // Save both allocations before vStreamBufferDelete clears the static control block.
        StaticStreamBuffer_t *control = nullptr;
        std::uint8_t *storage = nullptr;
        const BaseType_t result = xStreamBufferGetStaticBuffers(fifo, &storage, &control);
        configASSERT(result == pdTRUE);
        if (result != pdTRUE)
            return;

        vStreamBufferDelete(fifo);
        fifo = nullptr;
        heap_caps_free(control);
        heap_caps_free(storage);
    }

    esp_err_t prepare_pcm(MusicRuntime &rt)
    {
        auto &p = rt.pcm;
        if (!p.writer)
        {
            // Static stream buffers reserve one byte to distinguish full from empty.
            constexpr auto caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
            p.fifo = xStreamBufferCreateWithCaps(kPcmCapacity + 1U, 1U, caps);
            if (!p.fifo)
                return ESP_ERR_NO_MEM;
            if (xTaskCreatePinnedToCoreWithCaps(pcm_writer, "p4_pcm", 8192, &rt, 9,
                                                &p.writer, 1, caps) != pdPASS)
            {
                delete_pcm_fifo(p.fifo);
                return ESP_ERR_NO_MEM;
            }
        }
        p.rate = rt.board->audioConfig().sample_rate_hz * 4U;
        p.sent = 0;
        p.position_base = 0;
        p.primed = false;
        p.prefill = music_config::prefill_bytes(p.rate);
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
        p.produced.store(0);
#endif
        p.enabled.store(true);
        ESP_LOGI(kTag, "PCM FIFO %u B, prefill %u ms, target %u B/s", unsigned(kPcmCapacity),
                 unsigned(p.prefill * 1000U / p.rate), unsigned(p.rate));
        return ESP_OK;
    }

    void start_writer(MusicRuntime &rt)
    {
        auto &p = rt.pcm;
        if (!p.enabled.load())
            return;
        p.last_yield_us = esp_timer_get_time();
        rt.last_output_us.store(p.last_yield_us);
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
        p.report_us = p.last_yield_us;
        p.report_bytes = p.produced.load();
        p.empty_waits.store(0);
        p.max_gap_ms.store(0);
        p.callback_us.store(0);
        music_profile::reset();
#endif
        p.running.store(true);
        xEventGroupSetBits(rt.command_events, kWakeWriter);
    }

    void park_writer(MusicRuntime &rt, bool discard)
    {
        auto &p = rt.pcm;
        if (!p.enabled.load())
            return;
        p.running.store(false);
        while (p.busy.load())
            vTaskDelay(1);
        if (discard)
        {
            // GMF is stopped or paused here. Neither endpoint can be waiting.
            xStreamBufferReset(p.fifo);
            p.primed = false;
            p.sent = 0;
        }
    }

    bool enqueue_pcm(MusicRuntime &rt, const std::uint8_t *data, std::size_t size)
    {
        auto &p = rt.pcm;
        while (size && !rt.playback_done.load())
        {
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
            const auto start = esp_timer_get_time();
#endif
            const auto n = xStreamBufferSend(p.fifo, data, size, pdMS_TO_TICKS(25));
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
            music_profile::record_fifo(start);
#endif
            data += n;
            size -= n;
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
            p.produced.fetch_add(n);
#endif
        }
        return size == 0;
    }

    // Called after GMF builds/resets its pipeline and before the worker runs.
    // Restore the configured rate on every other track, including direct playback.
    int configure_music_rate(esp_asp_handle_t player, void *context)
    {
#if CONFIG_ESP_AUDIO_SIMPLE_PLAYER_RESAMPLE_EN && CONFIG_T_PANEL_P4_MUSIC_FAST_RESAMPLE
        auto &rt = *static_cast<MusicRuntime *>(context);
        auto &pcm = rt.pcm;
        const auto source = rt.format.load();
        constexpr auto destination = CONFIG_AUDIO_SIMPLE_PLAYER_RESAMPLE_DEST_RATE;
        const bool convert = pcm.enabled.load() && destination == 48000 &&
                             source.codec == MusicCodec::mp3 && source.sample_rate_hz == 44100;
        if (pcm.enabled.load())
            ESP_LOGI(kTag, "PCM conversion=%s", convert ? "linear 44100->48000" : "GMF");
        if (!convert && !pcm.convert_44100)
            return ESP_OK;
        esp_gmf_pipeline_handle_t pipe = nullptr;
        esp_gmf_element_handle_t rate = nullptr;
        if (esp_audio_simple_player_get_pipeline(player, &pipe) != ESP_GMF_ERR_OK ||
            esp_gmf_pipeline_get_el_by_name(pipe, "aud_rate_cvt", &rate) != ESP_GMF_ERR_OK ||
            esp_gmf_rate_cvt_set_dest_rate(rate, convert ? 44100 : destination) != ESP_GMF_ERR_OK)
            return ESP_FAIL;
        pcm.convert_44100 = convert;
        pcm.converter = {};
#endif
        return ESP_OK;
    }

    bool convert_and_enqueue(MusicRuntime &rt, const std::uint8_t *data, int bytes)
    {
        using music_pcm::Stereo;
        if (bytes % sizeof(Stereo) != 0)
            return false;
        constexpr unsigned capacity = 512;
        constexpr auto max_frames = decltype(rt.pcm.converter)::max_output_frames;
        static_assert(max_frames <= capacity);
        Stereo output[capacity];
        unsigned used = 0;
        for (int offset = 0; offset < bytes; offset += sizeof(Stereo))
        {
            Stereo input;
            std::memcpy(&input, data + offset, sizeof(input));
            used += rt.pcm.converter.push(input, output + used);
            if (capacity - used < max_frames || offset + int(sizeof(Stereo)) == bytes)
            {
                if (!enqueue_pcm(rt, reinterpret_cast<const std::uint8_t *>(output),
                                 used * sizeof(Stereo)))
                    return false;
                used = 0;
            }
        }
        return true;
    }

    int cancelled_output(const MusicRuntime &rt)
    {
        // GMF treats a cancelled port release as normal during stop/track changes.
        return rt.playback_done.load() && !rt.playback_error.load()
                   ? ESP_GMF_IO_ABORT : ESP_GMF_IO_FAIL;
    }

    int player_output_cb(std::uint8_t *data, int data_size, void *context)
    {
        auto *rt = static_cast<MusicRuntime *>(context);
        if (rt == nullptr || data == nullptr || data_size <= 0 || rt->board == nullptr)
            return ESP_FAIL;
        if (rt->playback_done.load())
            return cancelled_output(*rt);

        rt->output_callback_active.store(true);
        // Close the race with stop_pipeline() between the first done check
        // and publishing callback activity. No writes may start after stop.
        if (rt->playback_done.load())
        {
            const int result = cancelled_output(*rt);
            rt->output_callback_active.store(false);
            return result;
        }
        const auto now = esp_timer_get_time();
        ++rt->output_calls;
        if (rt->difference_mono.load())
        {
            // Work in bytes: decoder buffers need not be int16_t-aligned.
            for (int offset = 0; offset + 3 < data_size; offset += 4)
            {
                std::int16_t left{}, right{};
                std::memcpy(&left, data + offset, sizeof(left));
                std::memcpy(&right, data + offset + sizeof(left), sizeof(right));
                const auto mono = static_cast<std::int16_t>(
                    (static_cast<std::int32_t>(right) - left) / 2);
                std::memcpy(data + offset, &mono, sizeof(mono));
                std::memcpy(data + offset + sizeof(mono), &mono, sizeof(mono));
            }
        }
        bool ok;
        if (rt->pcm.enabled.load())
        {
            auto &p = rt->pcm;
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
            const auto previous = rt->last_output_us.exchange(now);
            const auto gap = now > previous ? static_cast<std::uint32_t>((now - previous) / 1000) : 0U;
            if (gap > p.max_gap_ms.load())
                p.max_gap_ms.store(gap);
#else
            rt->last_output_us.store(now);
#endif
            ok = p.convert_44100 ? convert_and_enqueue(*rt, data, data_size)
                                 : enqueue_pcm(*rt, data, data_size);
            // Count conversion and FIFO backpressure once per GMF block.
            const auto end = esp_timer_get_time();
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
            p.callback_us.fetch_add(static_cast<std::uint32_t>(end - now));
#endif
            // Bound the time the decoder can run ahead of the writer and idle task.
            if (end - p.last_yield_us >= 50000)
            {
                p.last_yield_us = end;
                vTaskDelay(1);
            }
        }
        else
        {
            rt->last_output_us.store(now);
            ok = write_pcm(rt, data, data_size);
            vTaskDelay(1);
        }
        const int result = ok ? ESP_GMF_IO_OK : cancelled_output(*rt);
        rt->output_callback_active.store(false);
        return result;
    }


    void destroy_writer(MusicRuntime &rt)
    {
        if (!rt.pcm.writer)
            return;
        rt.pcm.exiting.store(true);
        xEventGroupSetBits(rt.command_events, kWakeWriter);
        while (!rt.pcm.exited.load())
            vTaskDelay(1);
        delete_pcm_fifo(rt.pcm.fifo);
    }
}
