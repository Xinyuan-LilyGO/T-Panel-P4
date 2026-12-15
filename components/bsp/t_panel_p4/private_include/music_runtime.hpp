#pragma once

#include <bsp/api/board.hpp>
#include "music_resampler.hpp"
#include <atomic>
#include <esp_audio_simple_player.h>
#include <freertos/FreeRTOS.h>
#include <freertos/event_groups.h>
#include <freertos/queue.h>
#include <freertos/stream_buffer.h>
#include <freertos/task.h>

namespace bsp::T_PANEL_P4_BSP_NAMESPACE
{
    constexpr char kTag[] = "t_panel_p4_music";
    constexpr std::size_t kPathBytes = 192U;
    constexpr EventBits_t kWakeWriter = BIT1;
    constexpr std::uint32_t kOutputTimeoutMs = 1000U;

    struct PcmOutput
    {
        StreamBufferHandle_t fifo{};
        TaskHandle_t writer{};
        std::atomic<bool> enabled{false};
        std::atomic<bool> running{false};
        std::atomic<bool> busy{false};
        std::atomic<bool> exiting{false};
        std::atomic<bool> exited{false};
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
        std::atomic<std::uint32_t> max_gap_ms{0};
        std::atomic<std::uint32_t> callback_us{0};
        std::atomic<std::uint32_t> empty_waits{0};
        std::atomic<std::uint32_t> produced{0};
#endif
        std::uint32_t rate{};
        std::uint32_t position_base{};
        std::uint64_t sent{};
        std::size_t prefill{};
        bool primed{};
        bool convert_44100{};
        music_pcm::Upsample44100 converter{};
        int64_t last_yield_us{};
        int64_t report_us{};
        std::uint32_t report_bytes{};
    };

    struct MusicRuntime
    {
        Board *board{};
        TaskHandle_t task{};
        QueueHandle_t commands{};
        SemaphoreHandle_t command_mutex{};
        EventGroupHandle_t command_events{};
        esp_asp_handle_t player{};
        PcmOutput pcm{};

        std::atomic<bool> task_exited{false};
        std::atomic<bool> playing{false};
        std::atomic<bool> paused{false};
        std::atomic<bool> difference_mono{false};
        std::atomic<bool> output_callback_active{false};
        std::atomic<MusicState> state{MusicState::idle};
        std::atomic<MusicFormat> format{};
        std::atomic<std::uint32_t> position_ms{0};
        std::atomic<std::uint32_t> duration_ms{0};
        std::atomic<std::uint8_t> level_percent{0};
        std::array<std::int16_t, 64> waveform{};
        std::atomic<esp_err_t> last_error{ESP_OK};
        std::atomic<std::uint32_t> next_sequence{0};
        std::atomic<std::uint32_t> completed_sequence{0};
        std::atomic<esp_err_t> completed_result{ESP_OK};
        std::atomic<std::uint32_t> output_calls{0};
        std::atomic<std::uint32_t> output_bytes{0};
        std::atomic<std::uint32_t> output_short_writes{0};
        std::atomic<std::uint32_t> output_errors{0};
        std::atomic<std::uint32_t> playback_timeouts{0};
        std::atomic<std::uint32_t> command_timeouts{0};
        std::atomic<std::uint32_t> stack_high_watermark_words{0};

        char path[kPathBytes]{};
        portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
        MusicEventCallback callback{};
        void *callback_context{};
        MusicNextTrackCallback next_track_callback{};
        void *next_track_context{};
        std::atomic<bool> playback_done{false};
        std::atomic<bool> playback_error{false};
        std::atomic<int64_t> last_output_us{0};
        std::atomic_flag initialize_lock = ATOMIC_FLAG_INIT;
    };

    namespace music_pcm_output
    {
        esp_err_t prepare_pcm(MusicRuntime &rt);
        void start_writer(MusicRuntime &rt);
        void park_writer(MusicRuntime &rt, bool discard);
        void destroy_writer(MusicRuntime &rt);
        int configure_music_rate(esp_asp_handle_t player, void *context);
        int player_output_cb(std::uint8_t *data, int data_size, void *context);
    }
}
