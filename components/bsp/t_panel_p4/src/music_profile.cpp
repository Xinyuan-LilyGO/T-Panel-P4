#include "music_profile.hpp"

#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
#include <atomic>
#include <esp_gmf_io.h>
#include <esp_log.h>
#include <esp_timer.h>

namespace music_profile
{
    struct Timing
    {
        std::atomic<unsigned> total{0};
        std::atomic<unsigned> longest{0};
        std::atomic<unsigned> calls{0};

        void record(int64_t start)
        {
            const unsigned us = esp_timer_get_time() - start;
            total.fetch_add(us);
            calls.fetch_add(1);
            if (us > longest.load())
                longest.store(us);
        }

        void reset()
        {
            total.store(0);
            longest.store(0);
            calls.store(0);
        }
    };

    inline Timing read_time, decode_time, fifo_time;

    void record_decode(int64_t start) { decode_time.record(start); }
    void record_fifo(int64_t start) { fifo_time.record(start); }

    void reset()
    {
        read_time.reset();
        decode_time.reset();
        fifo_time.reset();
    }

    static void report(int64_t elapsed)
    {
        const auto reads = read_time.calls.exchange(0);
        const auto decodes = decode_time.calls.exchange(0);
        const auto read_us = read_time.total.exchange(0);
        const auto decode_us = decode_time.total.exchange(0);
        const auto fifo_us = fifo_time.total.exchange(0);
        fifo_time.calls.exchange(0);
        ESP_LOGI("t_panel_p4_music",
                 "GMF read=%u%% calls=%u max=%u us decode=%u%% calls=%u avg=%u us max=%u us "
                 "fifo_send=%u%% max=%u us",
                 unsigned(read_us * 100ULL / elapsed), reads, read_time.longest.exchange(0),
                 unsigned(decode_us * 100ULL / elapsed), decodes,
                 decodes ? decode_us / decodes : 0U, decode_time.longest.exchange(0),
                 unsigned(fifo_us * 100ULL / elapsed), fifo_time.longest.exchange(0));
    }

    void report_pcm(bsp::T_PANEL_P4_BSP_NAMESPACE::MusicRuntime &rt, int64_t now)
    {
        auto &p = rt.pcm;
        const auto elapsed = now - p.report_us;
        if (!p.running.load() || elapsed < 3000000)
            return;
        const auto produced = p.produced.load();
        report(elapsed);
        ESP_LOGI("t_panel_p4_music", "PCM in=%u B/s queued=%u ms gap_max=%u ms empty_25ms=%u callback=%u%%",
                 unsigned((produced - p.report_bytes) * 1000000ULL / elapsed),
                 unsigned(xStreamBufferBytesAvailable(p.fifo) * 1000U / p.rate),
                 unsigned(p.max_gap_ms.exchange(0)), unsigned(p.empty_waits.exchange(0)),
                 unsigned(p.callback_us.exchange(0) * 100ULL / elapsed));
        p.report_bytes = produced;
        p.report_us = now;
    }
}

extern "C" {
decltype(esp_gmf_io_acquire_read) __real_esp_gmf_io_acquire_read;
esp_gmf_err_io_t __wrap_esp_gmf_io_acquire_read(esp_gmf_io_handle_t io, esp_gmf_payload_t *payload,
                                               uint32_t size, int ticks)
{
    const auto start = esp_timer_get_time();
    const auto result = __real_esp_gmf_io_acquire_read(io, payload, size, ticks);
    music_profile::read_time.record(start);
    return result;
}
}
#endif
