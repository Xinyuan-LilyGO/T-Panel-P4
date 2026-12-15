#include "music_runtime.hpp"
#include "music_file.hpp"
#include "music_memory.hpp"
#include "music_profile.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <sys/stat.h>
#include "esp_heap_caps.h"
#include "freertos/idf_additions.h"
#include <esp_audio_simple_player.h>
#include <esp_audio_simple_player_advance.h>
#include <esp_gmf_err.h>
#include <esp_gmf_pipeline.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/queue.h>
#include <freertos/stream_buffer.h>
#include <freertos/task.h>

namespace bsp::T_PANEL_P4_BSP_NAMESPACE
{
    using namespace music_pcm_output;
    constexpr EventBits_t kCommandComplete = BIT0;
    constexpr std::uint32_t kCommandTimeoutMs = 5000U;
    constexpr std::uint32_t kPlayCommandTimeoutMs = 1000U;
    constexpr std::uint32_t kPlaybackStallTimeoutMs = 10000U;

    enum class CommandType : std::uint8_t
    {
        play,
        pause,
        resume,
        stop,
        seek,
        shutdown,
    };

    struct MusicCommand
    {
        CommandType type{};
        std::uint32_t sequence{};
        char path[kPathBytes]{};
        std::uint32_t position_ms{};
        MusicProbe probe{};
        bool has_probe{};
        bool difference_mono{};
        bool buffered_output{};
    };

    namespace
    {
        void notify_event(MusicRuntime &rt, const MusicEvent &event)
        {
            portENTER_CRITICAL(&rt.lock);
            const MusicEventCallback callback = rt.callback;
            void *const context = rt.callback_context;

            portEXIT_CRITICAL(&rt.lock);
            if (callback != nullptr)
                callback(event, context);
        }

        void set_state(MusicRuntime &rt, MusicState state, esp_err_t error = ESP_OK)
        {
            rt.state.store(state);
            rt.playing.store(state == MusicState::playing || state == MusicState::paused);
            rt.paused.store(state == MusicState::paused);
            if (error != ESP_OK)
                rt.last_error.store(error);
            MusicEvent event{};
            event.type = error == ESP_OK ? MusicEventType::state_changed : MusicEventType::error;
            event.state = state;
            event.format = rt.format.load();
            event.position_ms = rt.position_ms.load();
            event.duration_ms = rt.duration_ms.load();
            event.error = error;
            portENTER_CRITICAL(&rt.lock);
            std::memcpy(event.path.data(), rt.path, event.path.size());
            portEXIT_CRITICAL(&rt.lock);
            notify_event(rt, event);
        }

        void update_duration(MusicRuntime &rt)
        {
            if (rt.duration_ms.load() != 0U)
                return;
            const MusicFormat info = rt.format.load();
            if (info.bitrate_bps <= 0)
                return;
            char path[kPathBytes]{};
            portENTER_CRITICAL(&rt.lock);
            std::memcpy(path, rt.path, sizeof(path));
            portEXIT_CRITICAL(&rt.lock);
            struct stat file_info{};
            if (stat(path, &file_info) != 0 || file_info.st_size <= 0)
                return;
            const std::uint64_t duration = static_cast<std::uint64_t>(file_info.st_size) * 8000ULL /
                                           static_cast<std::uint64_t>(info.bitrate_bps);
            rt.duration_ms.store(static_cast<std::uint32_t>(
                std::min<std::uint64_t>(duration, std::numeric_limits<std::uint32_t>::max())));
        }

        int player_event_cb(esp_asp_event_pkt_t *event, void *context)
        {
            auto *rt = static_cast<MusicRuntime *>(context);
            if (rt == nullptr || event == nullptr || event->payload == nullptr ||
                event->payload_size <= 0)
                return 0;

            if (event->type == ESP_ASP_EVENT_TYPE_MUSIC_INFO &&
                event->payload_size >= static_cast<int>(sizeof(esp_asp_music_info_t)))
            {
                esp_asp_music_info_t info{};

                std::memcpy(&info, event->payload, sizeof(info));
                MusicFormat format{};
                const MusicFormat probed_format = rt->format.load();
                format.codec = probed_format.codec;
                format.sample_rate_hz = rt->pcm.convert_44100 ? 48000 : info.sample_rate;
                // Some decoders report 0 here for VBR/elementary streams. Preserve
                // the value obtained by the BSP's source probe in that case.
                format.bitrate_bps = info.bitrate > 0 ? info.bitrate : probed_format.bitrate_bps;
                format.channels = info.channels;
                format.bits_per_sample = info.bits;
                rt->format.store(format);
                // MUSIC_INFO can describe the source before rate conversion.
                // Only compare it with the hardware clock without a resampler.
#if !CONFIG_ESP_AUDIO_SIMPLE_PLAYER_RESAMPLE_EN
                if (rt->board != nullptr &&
                    format.sample_rate_hz !=
                        static_cast<std::int32_t>(rt->board->audioConfig().sample_rate_hz))
                {
                    ESP_LOGW(kTag,
                             "music format %ld Hz does not match BSP output %lu Hz; "
                             "resampling must be enabled for this file",
                             static_cast<long>(format.sample_rate_hz),
                             static_cast<unsigned long>(rt->board->audioConfig().sample_rate_hz));
                    // With resampling disabled, feeding a different rate to the fixed
                    // BSP I2S clock would play at the wrong speed. Let the pipeline
                    // terminate through the normal error path instead.
                    rt->last_error.store(ESP_ERR_NOT_SUPPORTED);
                    rt->playback_error.store(true);
                    rt->playback_done.store(true);
                }
#endif
                update_duration(*rt);
                MusicEvent output{};
                output.type = MusicEventType::music_info;
                output.state = rt->state.load();
                output.format = format;
                output.position_ms = rt->position_ms.load();
                output.duration_ms = rt->duration_ms.load();
                portENTER_CRITICAL(&rt->lock);
                std::memcpy(output.path.data(), rt->path, output.path.size());
                portEXIT_CRITICAL(&rt->lock);
                notify_event(*rt, output);
                return 0;
            }

            if (event->type != ESP_ASP_EVENT_TYPE_STATE ||
                event->payload_size < static_cast<int>(sizeof(esp_asp_state_t)))
                return 0;
            esp_asp_state_t state = ESP_ASP_STATE_NONE;
            std::memcpy(&state, event->payload, sizeof(state));
            if (state == ESP_ASP_STATE_FINISHED || state == ESP_ASP_STATE_STOPPED)
                rt->playback_done.store(true);
            else if (state == ESP_ASP_STATE_ERROR)
            {
                rt->playback_error.store(true);
                rt->playback_done.store(true);
            }
            return 0;
        }

        esp_err_t stop_pipeline(MusicRuntime &rt);

        esp_err_t start_pipeline(MusicRuntime &rt, const MusicCommand &command)
        {
            const esp_err_t stop_result = stop_pipeline(rt);
            if (stop_result != ESP_OK)
                return stop_result;

            portENTER_CRITICAL(&rt.lock);
            std::strncpy(rt.path, command.path, sizeof(rt.path) - 1U);
            rt.path[sizeof(rt.path) - 1U] = '\0';
            portEXIT_CRITICAL(&rt.lock);
            rt.position_ms.store(0U);
            rt.difference_mono.store(command.difference_mono);
            rt.duration_ms.store(command.has_probe ? command.probe.duration_ms : 0U);
            rt.level_percent.store(0U);
            rt.format.store(command.has_probe ? command.probe.format : MusicFormat{});
            rt.last_error.store(ESP_OK);
            rt.playback_done.store(false);
            rt.playback_error.store(false);
            set_state(rt, MusicState::starting);

            char uri[kPathBytes + 8U]{};
            const int length = std::snprintf(uri, sizeof(uri), "file://%s",
                                             rt.path[0] == '/' ? rt.path + 1 : rt.path);
            if (length <= 0 || static_cast<std::size_t>(length) >= sizeof(uri))
            {
                rt.playback_error.store(true);
                set_state(rt, MusicState::error, ESP_ERR_INVALID_ARG);
                return ESP_ERR_INVALID_ARG;
            }

            const esp_err_t output_result = rt.board->audioConfig().enable_speaker
                                                ? rt.board->setAudioOutputEnabled(true)
                                                : ESP_OK;
            if (output_result != ESP_OK)
            {
                rt.playback_error.store(true);
                set_state(rt, MusicState::error, output_result);
                return output_result;
            }
            rt.pcm.enabled.store(false);
            if (command.buffered_output)
            {
                const auto &source = command.probe.format;
                ESP_LOGI(kTag, "source=%ld Hz %u ch %u bit, %ld bps",
                         long(source.sample_rate_hz), unsigned(source.channels),
                         unsigned(source.bits_per_sample), long(source.bitrate_bps));
                const auto status = prepare_pcm(rt);
                if (status != ESP_OK)
                {
                    (void)rt.board->setSpeakerEnabled(false);
                    set_state(rt, MusicState::error, status);
                    return status;
                }
                start_writer(rt);
            }
#if CONFIG_T_PANEL_P4_MUSIC_MP3_INTERNAL_RAM
            music_memory::prepare_track(command.buffered_output && command.has_probe &&
                                        command.probe.format.codec == MusicCodec::mp3);
#endif
            const esp_gmf_err_t run_result = esp_audio_simple_player_run(rt.player, uri, nullptr);
            if (run_result != ESP_GMF_ERR_OK)
            {
                rt.playback_done.store(true);
                park_writer(rt, true);
                (void)rt.board->setSpeakerEnabled(false);
                rt.playback_error.store(true);
                set_state(rt, MusicState::error, ESP_FAIL);
                return ESP_FAIL;
            }
            rt.playing.store(true);
            rt.paused.store(false);
            set_state(rt, MusicState::playing);
            if (!command.buffered_output)
                rt.last_output_us.store(esp_timer_get_time());
            return ESP_OK;
        }

        bool get_next_track_command(MusicRuntime &rt, MusicCommand &command)
        {
            MusicNextTrackCallback callback = nullptr;
            void *context = nullptr;
            portENTER_CRITICAL(&rt.lock);
            callback = rt.next_track_callback;
            context = rt.next_track_context;
            portEXIT_CRITICAL(&rt.lock);
            if (callback == nullptr || !callback(command.path, sizeof(command.path), context))
                return false;

            MusicProbe probe{};
            if (probe_file(command.path, probe) != ESP_OK)
                return false;
            command.type = CommandType::play;
            command.buffered_output = rt.pcm.enabled.load();
            command.has_probe = true;
            command.probe = probe;
            return true;
        }

        void complete_command(MusicRuntime &rt, const MusicCommand &command, esp_err_t result)
        {
            rt.completed_result.store(result);
            rt.completed_sequence.store(command.sequence);
            if (rt.command_events != nullptr)
                xEventGroupSetBits(rt.command_events, kCommandComplete);
        }

        esp_err_t stop_pipeline(MusicRuntime &rt)
        {
            if (rt.player == nullptr || (!rt.playing.load() && !rt.output_callback_active.load()))
                return ESP_OK;
            // Cut the PA before cancellation, then wait until no TX writer remains.
            rt.playback_done.store(true);
            const esp_err_t pa_result = rt.board->setSpeakerEnabled(false);
            const esp_gmf_err_t result = esp_audio_simple_player_stop(rt.player);
            const TickType_t wait_start = xTaskGetTickCount();
            while (rt.output_callback_active.load() &&
                   xTaskGetTickCount() - wait_start < pdMS_TO_TICKS(kOutputTimeoutMs))
                vTaskDelay(1);
            if (rt.output_callback_active.load())
                return ESP_ERR_TIMEOUT;
            park_writer(rt, true);
            rt.paused.store(false);
            rt.playing.store(false);
            const esp_err_t drain_result = rt.board->drainAudio();
            return result == ESP_GMF_ERR_OK || result == ESP_GMF_ERR_INVALID_STATE
                       ? (pa_result != ESP_OK ? pa_result : drain_result)
                       : ESP_FAIL;
        }

        esp_err_t seek_pipeline(MusicRuntime &rt, std::uint32_t position_ms)
        {
            if (rt.player == nullptr || !rt.playing.load() || rt.playback_done.load())
                return ESP_ERR_INVALID_STATE;
            const std::uint32_t duration = rt.duration_ms.load();
            if (duration == 0U)
                return ESP_ERR_INVALID_STATE;
            if (position_ms > duration)
                position_ms = duration;

            struct stat file_stat{};
            portENTER_CRITICAL(&rt.lock);
            char path[sizeof(rt.path)];
            std::memcpy(path, rt.path, sizeof(path));
            portEXIT_CRITICAL(&rt.lock);
            if (stat(path, &file_stat) != 0 || file_stat.st_size <= 0)
                return ESP_ERR_NOT_FOUND;

            /* GMF only accepts seek while the pipeline is paused/stopped. */
            const bool resume_after_seek = !rt.paused.load();
            if (resume_after_seek && esp_audio_simple_player_pause(rt.player) != ESP_GMF_ERR_OK)
                return ESP_ERR_INVALID_STATE;
            rt.paused.store(true);

            esp_gmf_pipeline_handle_t pipeline = nullptr;
            if (esp_audio_simple_player_get_pipeline(rt.player, &pipeline) != ESP_GMF_ERR_OK ||
                pipeline == nullptr)
            {
                if (resume_after_seek)
                    (void)esp_audio_simple_player_resume(rt.player);
                rt.paused.store(!resume_after_seek);
                return ESP_ERR_INVALID_STATE;
            }
            const std::uint64_t offset =
                static_cast<std::uint64_t>(file_stat.st_size) * position_ms / duration;
            const esp_gmf_err_t result = esp_gmf_pipeline_seek(pipeline, offset);
            if (result == ESP_GMF_ERR_OK)
            {
                park_writer(rt, true);
                rt.pcm.position_base = position_ms;
                rt.pcm.converter = {};
                rt.position_ms.store(position_ms);
                rt.last_output_us.store(esp_timer_get_time());
                if (resume_after_seek)
                {
                    start_writer(rt);
                    if (esp_audio_simple_player_resume(rt.player) != ESP_GMF_ERR_OK)
                    {
                        park_writer(rt, false);
                        set_state(rt, MusicState::paused);
                        return ESP_ERR_INVALID_STATE;
                    }
                    rt.paused.store(false);
                }
                return ESP_OK;
            }
            if (resume_after_seek)
            {
                (void)esp_audio_simple_player_resume(rt.player);
                rt.paused.store(false);
            }
            return ESP_ERR_NOT_SUPPORTED;
        }

        void playback_task(void *argument)
        {
            auto &rt = *static_cast<MusicRuntime *>(argument);
            bool shutdown = false;
            bool active = false;
            int64_t last_tick_us = esp_timer_get_time();
            while (!shutdown)
            {
                MusicCommand command{};
                const TickType_t wait_ticks = active ? pdMS_TO_TICKS(20U) : portMAX_DELAY;
                if (xQueueReceive(rt.commands, &command, wait_ticks) == pdTRUE)
                {
                    esp_err_t result = ESP_OK;
                    switch (command.type)
                    {
                    case CommandType::play:
                        result = start_pipeline(rt, command);
                        active = result == ESP_OK;
                        if (result == ESP_OK)
                        {
                            last_tick_us = esp_timer_get_time();
                        }
                        break;
                    case CommandType::pause:
                        if (!active)
                            result = ESP_ERR_INVALID_STATE;
                        else
                        {
                            result = esp_audio_simple_player_pause(rt.player) == ESP_GMF_ERR_OK
                                         ? ESP_OK
                                         : ESP_FAIL;
                            if (result == ESP_OK)
                            {
                                park_writer(rt, false);
                                result = rt.board->drainAudio();
                                const esp_err_t pa_result = rt.board->setSpeakerEnabled(false);
                                if (result == ESP_OK)
                                    result = pa_result;
                                set_state(rt, MusicState::paused);
                            }
                        }
                        break;
                    case CommandType::resume:
                        if (!active)
                            result = ESP_ERR_INVALID_STATE;
                        else
                        {
                            result = rt.board->audioConfig().enable_speaker
                                         ? rt.board->setAudioOutputEnabled(true)
                                         : ESP_OK;
                            if (result == ESP_OK)
                            {
                                start_writer(rt);
                                if (!rt.playback_done.load() &&
                                    esp_audio_simple_player_resume(rt.player) != ESP_GMF_ERR_OK)
                                    result = ESP_FAIL;
                            }
                            if (result != ESP_OK)
                            {
                                park_writer(rt, false);
                                (void)rt.board->setSpeakerEnabled(false);
                            }

                            if (result == ESP_OK)
                            {
                                last_tick_us = esp_timer_get_time();
                                set_state(rt, MusicState::playing);
                            }
                        }
                        break;
                    case CommandType::stop:
                        result = stop_pipeline(rt);
                        active = false;
                        set_state(rt, MusicState::stopped, result == ESP_OK ? ESP_OK : result);
                        break;
                    case CommandType::seek:
                        result = seek_pipeline(rt, command.position_ms);
                        break;
                    case CommandType::shutdown:
                        result = stop_pipeline(rt);
                        active = false;
                        shutdown = true;
                        break;
                    }
                    complete_command(rt, command, result);
                }

                if (active)
                {
                    if (rt.playback_done.load())
                    {
                        if (rt.pcm.enabled.load() && !rt.playback_error.load())
                        {
                            if (rt.paused.load() || xStreamBufferBytesAvailable(rt.pcm.fifo) != 0)
                                continue;
                            // The last block may already have left the FIFO and still be in writeAudio.
                            park_writer(rt, false);
                        }
                        esp_err_t playback_error =
                            rt.playback_error.load()
                                ? (rt.last_error.load() == ESP_OK ? ESP_FAIL : rt.last_error.load())
                                : ESP_OK;
                        // FINISHED marks decoder completion; play the DMA tail before closing PA.
                        if (playback_error == ESP_OK)
                            playback_error = rt.board->drainAudio();
                        const esp_err_t pa_result = rt.board->setSpeakerEnabled(false);
                        if (playback_error == ESP_OK)
                            playback_error = pa_result;
                        if (playback_error != ESP_OK)
                            (void)stop_pipeline(rt);
                        active = false;
                        set_state(
                            rt, playback_error != ESP_OK ? MusicState::error : MusicState::finished,
                            playback_error);
                        rt.playing.store(false);
                        rt.paused.store(false);

                        if (playback_error == ESP_OK)
                        {
                            MusicCommand next_command{};
                            if (get_next_track_command(rt, next_command))
                            {
                                ESP_LOGI(kTag, "auto next track: %s", next_command.path);
                                if (start_pipeline(rt, next_command) == ESP_OK)
                                {
                                    active = true;
                                    last_tick_us = esp_timer_get_time();
                                }
                            }
                        }
                    }
                    else
                    {
                        const int64_t now = esp_timer_get_time();
                        if (!rt.paused.load() && rt.last_output_us.load() > 0 &&
                            now - rt.last_output_us.load() >

                                static_cast<int64_t>(kPlaybackStallTimeoutMs) * 1000LL)
                        {
                            ++rt.playback_timeouts;
                            rt.last_error.store(ESP_ERR_TIMEOUT);
                            (void)stop_pipeline(rt);
                            active = false;
                            set_state(rt, MusicState::error, ESP_ERR_TIMEOUT);
                            continue;
                        }
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
                        music_profile::report_pcm(rt, now);
#endif
                        if (!rt.pcm.enabled.load() && !rt.paused.load() && now > last_tick_us)
                            rt.position_ms.fetch_add(
                                static_cast<std::uint32_t>((now - last_tick_us) / 1000LL));
                        last_tick_us = now;
                    }
                }
                if (!rt.stack_high_watermark_words.load() || !active)
                    rt.stack_high_watermark_words.store(
                        static_cast<std::uint32_t>(uxTaskGetStackHighWaterMark(nullptr)));
            }
            rt.task_exited.store(true);
            vTaskDeleteWithCaps(nullptr);
        }

        esp_err_t ensure_runtime(MusicRuntime *out)
        {
            if (out == nullptr)
                return ESP_ERR_NO_MEM;
#if !CONFIG_SPIRAM_BOOT_INIT || !CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
            ESP_LOGE(kTag, "music requires PSRAM initialization and external task stacks");
            return ESP_ERR_NOT_SUPPORTED;
#endif
            while (out->initialize_lock.test_and_set(std::memory_order_acquire))
                vTaskDelay(1);
            if (out->task != nullptr)
            {
                out->initialize_lock.clear(std::memory_order_release);
                return ESP_OK;
            }
            out->commands = xQueueCreate(4, sizeof(MusicCommand));
            out->command_mutex = xSemaphoreCreateMutex();
            out->command_events = xEventGroupCreate();
            if (out->commands == nullptr || out->command_mutex == nullptr ||
                out->command_events == nullptr)
            {
                if (out->commands != nullptr)
                    vQueueDelete(out->commands);
                if (out->command_mutex != nullptr)
                    vSemaphoreDelete(out->command_mutex);
                if (out->command_events != nullptr)
                    vEventGroupDelete(out->command_events);
                out->commands = nullptr;
                out->command_mutex = nullptr;
                out->command_events = nullptr;
                out->initialize_lock.clear(std::memory_order_release);
                return ESP_ERR_NO_MEM;
            }

            esp_asp_cfg_t config{};
            config.out.cb = player_output_cb;
            config.out.user_ctx = out;
            config.prev = configure_music_rate;
            config.prev_ctx = out;
            // Let the decoder refill the FIFO before the PCM writer runs.
            config.task_prio = 10;
            config.task_stack = 16 * 1024;
            config.task_core = 1;
            // The decoder is CPU bound for difficult MP3s. An internal stack
            // avoids PSRAM stack/cache contention with the LCD and SD path.
            config.task_stack_in_ext = false;
            if (esp_audio_simple_player_new(&config, &out->player) != ESP_GMF_ERR_OK)
            {
                vQueueDelete(out->commands);
                vSemaphoreDelete(out->command_mutex);
                vEventGroupDelete(out->command_events);
                out->commands = nullptr;
                out->command_mutex = nullptr;
                out->command_events = nullptr;
                out->initialize_lock.clear(std::memory_order_release);
                return ESP_ERR_NO_MEM;
            }
            if (esp_audio_simple_player_set_event(out->player, player_event_cb, out) !=
                ESP_GMF_ERR_OK)
            {
                (void)esp_audio_simple_player_destroy(out->player);
                out->player = nullptr;
                vQueueDelete(out->commands);
                vSemaphoreDelete(out->command_mutex);
                vEventGroupDelete(out->command_events);
                out->commands = nullptr;
                out->command_mutex = nullptr;
                out->command_events = nullptr;
                out->initialize_lock.clear(std::memory_order_release);
                return ESP_FAIL;
            }
            out->task_exited.store(false);
            if (xTaskCreatePinnedToCoreWithCaps(playback_task, "p4_music", 8192, out, 7,
                                                &out->task, tskNO_AFFINITY,
                                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)
            {
                (void)esp_audio_simple_player_destroy(out->player);
                out->player = nullptr;
                vQueueDelete(out->commands);
                vSemaphoreDelete(out->command_mutex);
                vEventGroupDelete(out->command_events);
                out->commands = nullptr;
                out->command_mutex = nullptr;
                out->command_events = nullptr;
                out->initialize_lock.clear(std::memory_order_release);
                return ESP_ERR_NO_MEM;
            }
            out->initialize_lock.clear(std::memory_order_release);
            return ESP_OK;
        }

        esp_err_t submit_command(MusicRuntime &rt, CommandType type, const char *path,
                                 std::uint32_t timeout_ms, std::uint32_t position_ms = 0U,
                                 const MusicProbe *probe = nullptr, bool difference_mono = false,
                                 bool buffered_output = false)
        {
            if (rt.task == nullptr || rt.commands == nullptr || rt.command_mutex == nullptr)
                return ESP_ERR_INVALID_STATE;
            if (xSemaphoreTake(rt.command_mutex, pdMS_TO_TICKS(timeout_ms)) != pdTRUE)
            {
                ++rt.command_timeouts;
                return ESP_ERR_TIMEOUT;
            }
            MusicCommand command{};
            command.type = type;
            command.position_ms = position_ms;
            command.difference_mono = difference_mono;
            command.buffered_output = buffered_output;
            command.sequence = rt.next_sequence.fetch_add(1U) + 1U;
            if (path != nullptr)
            {
                const std::size_t length = std::strlen(path);
                if (length >= sizeof(command.path))
                {
                    xSemaphoreGive(rt.command_mutex);
                    return ESP_ERR_INVALID_ARG;
                }
                std::memcpy(command.path, path, length + 1U);
            }
            if (probe != nullptr)
            {
                command.probe = *probe;
                command.has_probe = true;
            }
            xEventGroupClearBits(rt.command_events, kCommandComplete);
            if (xQueueSend(rt.commands, &command, pdMS_TO_TICKS(timeout_ms)) != pdTRUE)
            {
                xSemaphoreGive(rt.command_mutex);
                ++rt.command_timeouts;
                return ESP_ERR_TIMEOUT;
            }
            const TickType_t start = xTaskGetTickCount();
            esp_err_t result = ESP_ERR_TIMEOUT;
            for (;;)
            {
                const TickType_t elapsed = xTaskGetTickCount() - start;
                if (timeout_ms != portMAX_DELAY && elapsed >= pdMS_TO_TICKS(timeout_ms))
                    break;
                const TickType_t remaining = timeout_ms == portMAX_DELAY
                                                 ? portMAX_DELAY
                                                 : pdMS_TO_TICKS(timeout_ms) - elapsed;
                xEventGroupWaitBits(rt.command_events, kCommandComplete, pdTRUE, pdFALSE,
                                    remaining);
                if (rt.completed_sequence.load() == command.sequence)
                {
                    result = rt.completed_result.load();
                    break;
                }
            }
            xSemaphoreGive(rt.command_mutex);
            if (result == ESP_ERR_TIMEOUT)
                ++rt.command_timeouts;
            if (result != ESP_OK)
                rt.last_error.store(result);
            return result;
        }
    } // namespace

    MusicRuntime *Board::ensureMusicRuntime()
    {
        if (music_runtime_ == nullptr)
            music_runtime_ = new (std::nothrow) MusicRuntime{};
        if (music_runtime_ != nullptr)
            music_runtime_->board = this;
        return music_runtime_;
    }

    esp_err_t Board::playMusicFile(const char *path)
    {
        return playMusicFile(path, MusicPlaybackConfig{});
    }

    esp_err_t Board::playMusicFile(const char *path, const MusicPlaybackConfig &config)
    {
        if (path == nullptr || !isAudioInitialized())
            return ESP_ERR_INVALID_STATE;
        if (config.difference_mono || config.buffered_output)
        {
            // The output callback receives the pipeline's converted PCM.
#if !CONFIG_ESP_AUDIO_SIMPLE_PLAYER_CH_CVT_EN || CONFIG_AUDIO_SIMPLE_PLAYER_CH_CVT_DEST != 2 || \
    !CONFIG_ESP_AUDIO_SIMPLE_PLAYER_BIT_CVT_EN || CONFIG_AUDIO_SIMPLE_PLAYER_BIT_CVT_DEST_BITS != 16
            return ESP_ERR_NOT_SUPPORTED;
#else
            if (audioConfig().word_length != AudioWordLength::bits16 ||
                audioConfig().slot_mode != I2S_SLOT_MODE_STEREO)
                return ESP_ERR_NOT_SUPPORTED;
#endif
        }

        MusicProbe probe{};
        // Playback always needs one internal probe so the decoder receives the
        // source format and duration. Call the internal parser directly here;
        // probeMusicFile() remains the optional public preflight API and should
        // not add another dispatch layer to the normal playback path.
        const esp_err_t probe_result = probe_file(path, probe);
        if (probe_result == ESP_ERR_NOT_FOUND)
            return probe_result;
        if (probe_result != ESP_OK && config.reject_unknown_format)
            return probe_result;
        if (config.reject_unknown_format && probe.format.codec == MusicCodec::unknown)
            return ESP_ERR_NOT_SUPPORTED;

        // The compiled GMF pipeline always uses its configured destination
        // rate when resampling is enabled. Reconfiguring I2S to the source
        // rate would then feed, for example, 48 kHz PCM into a 16 kHz clock.
#if CONFIG_ESP_AUDIO_SIMPLE_PLAYER_RESAMPLE_EN
        const std::uint32_t output_rate = CONFIG_AUDIO_SIMPLE_PLAYER_RESAMPLE_DEST_RATE;
#else
        const std::uint32_t output_rate =
            probe.format.sample_rate_hz > 0
                ? static_cast<std::uint32_t>(probe.format.sample_rate_hz)
                : audioConfig().sample_rate_hz;
#endif
#if CONFIG_ESP_AUDIO_SIMPLE_PLAYER_RESAMPLE_EN
        const bool configure_output = config.auto_configure_audio;
#else
        const bool configure_output = config.auto_configure_audio && !config.allow_resample;
#endif
        if (output_rate != audioConfig().sample_rate_hz)
        {
            if (!configure_output)
            {
                ESP_LOGE(kTag, "player output %lu Hz does not match I2S %lu Hz",
                         static_cast<unsigned long>(output_rate),
                         static_cast<unsigned long>(audioConfig().sample_rate_hz));
                return ESP_ERR_NOT_SUPPORTED;
            }
            AudioConfig audio_config = audioConfig();
            audio_config.sample_rate_hz = output_rate;

            const esp_err_t reconfigure_result = reconfigureAudio(audio_config);
            if (reconfigure_result != ESP_OK)
                return reconfigure_result;
        }

        MusicRuntime *rt = nullptr;
        rt = ensureMusicRuntime();
        esp_err_t result = ensure_runtime(rt);
        if (result != ESP_OK)
            return result;
        return submit_command(*rt, CommandType::play, path, kPlayCommandTimeoutMs, 0U, &probe,
                              config.difference_mono, config.buffered_output);
    }

    esp_err_t Board::pauseMusic(bool paused)
    {
        if (!isAudioInitialized() || music_runtime_ == nullptr)
            return ESP_ERR_INVALID_STATE;
        return submit_command(*music_runtime_, paused ? CommandType::pause : CommandType::resume,
                              nullptr, kCommandTimeoutMs);
    }

    esp_err_t Board::stopMusic()
    {
        return stopMusic(kCommandTimeoutMs);
    }

    esp_err_t Board::stopMusic(std::uint32_t timeout_ms)
    {
        if (music_runtime_ == nullptr)
            return ESP_OK;
        return submit_command(*music_runtime_, CommandType::stop, nullptr, timeout_ms);
    }

    esp_err_t Board::deinitializeMusic()
    {
        MusicRuntime *rt = music_runtime_;
        if (rt == nullptr)
            return ESP_OK;
        if (rt->task == nullptr)
        {
            if (rt->commands != nullptr)
                vQueueDelete(rt->commands);
            if (rt->command_mutex != nullptr)
                vSemaphoreDelete(rt->command_mutex);
            if (rt->command_events != nullptr)
                vEventGroupDelete(rt->command_events);
            delete rt;
            music_runtime_ = nullptr;
            return ESP_OK;
        }
        const esp_err_t result =
            submit_command(*rt, CommandType::shutdown, nullptr, kCommandTimeoutMs);
        if (result != ESP_OK)
            return result;
        const TickType_t start = xTaskGetTickCount();
        while (!rt->task_exited.load())
        {
            if (xTaskGetTickCount() - start >= pdMS_TO_TICKS(kCommandTimeoutMs))
                return ESP_ERR_TIMEOUT;
            vTaskDelay(1);
        }
        if (rt->player != nullptr)
            (void)esp_audio_simple_player_destroy(rt->player);
        destroy_writer(*rt);
        rt->task = nullptr;
        if (rt->commands != nullptr)
            vQueueDelete(rt->commands);
        if (rt->command_mutex != nullptr)
            vSemaphoreDelete(rt->command_mutex);
        if (rt->command_events != nullptr)
            vEventGroupDelete(rt->command_events);
        delete rt;
        music_runtime_ = nullptr;
        return ESP_OK;
    }

    esp_err_t Board::setMusicEventCallback(MusicEventCallback callback, void *context)
    {
        MusicRuntime *rt = nullptr;
        rt = ensureMusicRuntime();
        const esp_err_t result = ensure_runtime(rt);
        if (result != ESP_OK)
            return result;
        portENTER_CRITICAL(&rt->lock);
        rt->callback = callback;
        rt->callback_context = context;
        portEXIT_CRITICAL(&rt->lock);
        return ESP_OK;
    }

    esp_err_t Board::setMusicNextTrackCallback(MusicNextTrackCallback callback, void *context)
    {
        MusicRuntime *rt = ensureMusicRuntime();
        const esp_err_t result = ensure_runtime(rt);
        if (result != ESP_OK)
            return result;
        portENTER_CRITICAL(&rt->lock);
        rt->next_track_callback = callback;
        rt->next_track_context = context;
        portEXIT_CRITICAL(&rt->lock);
        return ESP_OK;
    }

    MusicState Board::musicState() const noexcept
    {
        return music_runtime_ == nullptr ? MusicState::idle : music_runtime_->state.load();
    }

    MusicFormat Board::musicFormat() const noexcept
    {
        return music_runtime_ == nullptr ? MusicFormat{} : music_runtime_->format.load();
    }

    esp_err_t Board::musicLastError() const noexcept
    {
        return music_runtime_ == nullptr ? ESP_OK : music_runtime_->last_error.load();
    }

    const char *Board::musicLastErrorName() const noexcept
    {
        return esp_err_to_name(musicLastError());
    }

    MusicStatistics Board::musicStatistics() const noexcept
    {
        MusicStatistics result{};
        if (music_runtime_ == nullptr)
            return result;
        result.output_calls = music_runtime_->output_calls.load();
        result.output_bytes = music_runtime_->output_bytes.load();
        result.output_short_writes = music_runtime_->output_short_writes.load();
        result.output_errors = music_runtime_->output_errors.load();
        result.playback_timeouts = music_runtime_->playback_timeouts.load();
        result.command_timeouts = music_runtime_->command_timeouts.load();
        result.task_stack_high_watermark_words = music_runtime_->stack_high_watermark_words.load();
        return result;
    }

    void Board::resetMusicStatistics() noexcept
    {
        if (music_runtime_ == nullptr)
            return;
        music_runtime_->output_calls.store(0);
        music_runtime_->output_bytes.store(0);
        music_runtime_->output_short_writes.store(0);
        music_runtime_->output_errors.store(0);
        music_runtime_->playback_timeouts.store(0);
        music_runtime_->command_timeouts.store(0);
    }

    bool Board::isMusicPlaying() const noexcept
    {
        return music_runtime_ != nullptr && music_runtime_->playing.load();
    }

    bool Board::isMusicPaused() const noexcept
    {
        return music_runtime_ != nullptr && music_runtime_->paused.load();
    }

    std::uint32_t Board::musicPositionMs() const noexcept
    {
        return music_runtime_ == nullptr ? 0U : music_runtime_->position_ms.load();
    }

    std::uint32_t Board::musicDurationMs() const noexcept
    {
        return music_runtime_ == nullptr ? 0U : music_runtime_->duration_ms.load();
    }

    std::uint8_t Board::musicLevelPercent() const noexcept
    {
        return music_runtime_ == nullptr ? 0U : music_runtime_->level_percent.load();
    }

    void Board::getCurrentMusicPath(char *path, std::size_t size) const noexcept
    {
        if (path == nullptr || size == 0U)
            return;
        path[0] = '\0';
        if (music_runtime_ == nullptr)
            return;

        portENTER_CRITICAL(const_cast<portMUX_TYPE *>(&music_runtime_->lock));
        std::strncpy(path, music_runtime_->path, size - 1U);
        path[size - 1U] = '\0';
        portEXIT_CRITICAL(const_cast<portMUX_TYPE *>(&music_runtime_->lock));
    }

    void Board::getMusicWaveform(std::int16_t *samples, std::size_t count) const noexcept
    {
        if (samples == nullptr || count == 0U)
            return;
        if (music_runtime_ == nullptr)
        {
            std::fill_n(samples, count, std::int16_t{});
            return;
        }
        const std::size_t copy_count = std::min(count, music_runtime_->waveform.size());
        portENTER_CRITICAL(const_cast<portMUX_TYPE *>(&music_runtime_->lock));
        std::copy_n(music_runtime_->waveform.begin(), copy_count, samples);
        portEXIT_CRITICAL(const_cast<portMUX_TYPE *>(&music_runtime_->lock));
        std::fill(samples + copy_count, samples + count, std::int16_t{});
    }

    esp_err_t Board::seekMusicMs(std::uint32_t position_ms)
    {
        if (music_runtime_ == nullptr)
            return ESP_ERR_INVALID_STATE;
        return submit_command(*music_runtime_, CommandType::seek, nullptr, kCommandTimeoutMs,
                              position_ms);
    }

    esp_err_t Board::getMusicCover(std::vector<std::uint8_t> &cover) const
    {
        cover.clear();
        if (music_runtime_ == nullptr)
            return ESP_ERR_INVALID_STATE;
        char path[kPathBytes]{};
        portENTER_CRITICAL(const_cast<portMUX_TYPE *>(&music_runtime_->lock));
        std::memcpy(path, music_runtime_->path, sizeof(path));
        portEXIT_CRITICAL(const_cast<portMUX_TYPE *>(&music_runtime_->lock));
        return read_id3_metadata(path, &cover, nullptr);
    }

    esp_err_t Board::getMusicLyrics(std::string &lyrics) const
    {
        lyrics.clear();
        if (music_runtime_ == nullptr)
            return ESP_ERR_INVALID_STATE;
        char path[kPathBytes]{};
        portENTER_CRITICAL(const_cast<portMUX_TYPE *>(&music_runtime_->lock));
        std::memcpy(path, music_runtime_->path, sizeof(path));
        portEXIT_CRITICAL(const_cast<portMUX_TYPE *>(&music_runtime_->lock));
        return read_id3_metadata(path, nullptr, &lyrics);
    }

} // namespace bsp::T_PANEL_P4_BSP_NAMESPACE
