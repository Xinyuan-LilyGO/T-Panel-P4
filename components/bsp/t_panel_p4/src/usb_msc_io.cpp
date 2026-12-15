#include <sdkconfig.h>

#if CONFIG_TINYUSB_MSC_ENABLED
#include "usb_msc_io.hpp"

#include <algorithm>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_private/esp_cache_private.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#if CONFIG_T_PANEL_P4_USB_MSC_DIAGNOSTICS
#include <esp_timer.h>
#endif

namespace
{
    constexpr char kTag[] = "t_panel_p4_msc";
    sdmmc_card_t *active_card{};
    void *write_buffer{};
    size_t write_sectors{};

    class IoLock
    {
    public:
        IoLock()
        {
            static StaticSemaphore_t storage;
            static SemaphoreHandle_t mutex = xSemaphoreCreateMutexStatic(&storage);
            mutex_ = mutex;
            xSemaphoreTake(mutex_, portMAX_DELAY);
        }
        ~IoLock() { xSemaphoreGive(mutex_); }
        IoLock(const IoLock &) = delete;
        IoLock &operator=(const IoLock &) = delete;

    private:
        SemaphoreHandle_t mutex_;
    };

#if CONFIG_T_PANEL_P4_USB_MSC_DIAGNOSTICS
    struct Stats
    {
        uint32_t calls{}, staged{}, unaligned{}, errors{};
        size_t max_sectors{};
        uint64_t bytes{}, time_us{}, max_us{};
    };
    Stats reads, writes;
    int64_t last_report_us{};

    void report(const char *direction, const Stats &stats)
    {
        if (stats.calls == 0)
            return;
        const double rate = stats.time_us ? stats.bytes * 1000000.0 / stats.time_us / 1024.0 : 0;
        ESP_LOGI(kTag, "%s calls=%lu bytes=%llu staged=%lu unaligned=%lu errors=%lu "
                 "max_sectors=%u sd_ms=%.1f max_ms=%.1f sd_KiB_s=%.1f",
                 direction, static_cast<unsigned long>(stats.calls),
                 static_cast<unsigned long long>(stats.bytes),
                 static_cast<unsigned long>(stats.staged),
                 static_cast<unsigned long>(stats.unaligned),
                 static_cast<unsigned long>(stats.errors),
                 static_cast<unsigned>(stats.max_sectors), stats.time_us / 1000.0,
                 stats.max_us / 1000.0, rate);
    }

    void record(Stats &stats, size_t bytes, size_t sectors, bool staged, bool aligned,
                int64_t elapsed, esp_err_t error)
    {
        ++stats.calls;
        stats.bytes += bytes;
        stats.staged += staged;
        stats.unaligned += !aligned;
        stats.errors += error != ESP_OK;
        stats.time_us += elapsed;
        if (static_cast<uint64_t>(elapsed) > stats.max_us)
            stats.max_us = elapsed;
        if (sectors > stats.max_sectors)
            stats.max_sectors = sectors;
        const auto now = esp_timer_get_time();
        if (now - last_report_us >= 2000000)
        {
            report("READ", reads);
            report("WRITE", writes);
            reads = {};
            writes = {};
            last_report_us = now;
        }
    }
#endif
}

namespace bsp::detail
{
    esp_err_t initializeUsbMscIo(sdmmc_card_t *card)
    {
        if (!card || !card->host.check_buffer_alignment || card->csd.sector_size == 0 ||
            CONFIG_TINYUSB_MSC_BUFSIZE < card->csd.sector_size ||
            CONFIG_TINYUSB_MSC_BUFSIZE % card->csd.sector_size != 0)
            return ESP_ERR_INVALID_ARG;

        IoLock lock;
        if (active_card)
            return ESP_ERR_INVALID_STATE;
        size_t alignment = 0;
        const auto error = esp_cache_get_alignment(0, &alignment);
        if (error != ESP_OK)
            return error;
        if (alignment < 4)
            alignment = 4;
        constexpr auto caps = MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL;
        const size_t sector_size = card->csd.sector_size;
        size_t sectors = CONFIG_TINYUSB_MSC_BUFSIZE / sector_size;
        for (; sectors > 0; sectors /= 2)
        {
            const size_t bytes = sectors * sector_size;
            if (bytes > heap_caps_get_largest_free_block(caps))
                continue;
            write_buffer = heap_caps_aligned_alloc(alignment, bytes, caps);
            if (write_buffer)
                break;
        }
        if (!write_buffer)
            return ESP_ERR_NO_MEM;
        if (!card->host.check_buffer_alignment(card->host.slot, write_buffer, sectors * sector_size))
        {
            heap_caps_free(write_buffer);
            write_buffer = nullptr;
            return ESP_ERR_INVALID_STATE;
        }
        write_sectors = sectors;
        active_card = card;
#if CONFIG_T_PANEL_P4_USB_MSC_DIAGNOSTICS
        reads = {};
        writes = {};
        last_report_us = esp_timer_get_time();
#endif
        ESP_LOGI(kTag, "write staging: %u bytes, FIFO=%u, alignment=%u, buffer=%p",
                 static_cast<unsigned>(sectors * sector_size), CONFIG_TINYUSB_MSC_BUFSIZE,
                 static_cast<unsigned>(alignment), write_buffer);
        if (CONFIG_TINYUSB_MSC_BUFSIZE < 32768)
            ESP_LOGW(kTag, "MSC FIFO is %u bytes; select 32768 in menuconfig for tested throughput",
                     CONFIG_TINYUSB_MSC_BUFSIZE);
        return ESP_OK;
    }

    void deinitializeUsbMscIo(sdmmc_card_t *card)
    {
        IoLock lock;
        if (active_card != card)
            return;
#if CONFIG_T_PANEL_P4_USB_MSC_DIAGNOSTICS
        report("READ", reads);
        report("WRITE", writes);
#endif
        active_card = nullptr;
        write_sectors = 0;
        heap_caps_free(write_buffer);
        write_buffer = nullptr;
    }
}

extern "C" esp_err_t __real_sdmmc_write_sectors(sdmmc_card_t *, const void *, size_t, size_t);

extern "C" esp_err_t __wrap_sdmmc_write_sectors(sdmmc_card_t *card, const void *src,
                                               size_t start, size_t sectors)
{
    // Serialize staging and teardown. Writes outside the registered MSC card
    // retain ESP-IDF's normal path (including its own alignment fallback).
    IoLock lock;
    if (card != active_card || !write_buffer)
        return __real_sdmmc_write_sectors(card, src, start, sectors);

    const size_t bytes = sectors * card->csd.sector_size;
#if CONFIG_T_PANEL_P4_USB_MSC_DIAGNOSTICS
    const auto begin = esp_timer_get_time();
#endif
    const bool staged = sectors > 0 && sectors <= CONFIG_TINYUSB_MSC_BUFSIZE / card->csd.sector_size &&
                        !card->host.check_buffer_alignment(card->host.slot, src, bytes);
    esp_err_t error = ESP_OK;
    if (staged)
    {
        const auto *data = static_cast<const unsigned char *>(src);
        for (size_t offset = 0; offset < sectors;)
        {
            const size_t count = std::min(write_sectors, sectors - offset);
            const size_t length = count * card->csd.sector_size;
            std::memcpy(write_buffer, data, length);
            error = __real_sdmmc_write_sectors(card, write_buffer, start + offset, count);
            if (error != ESP_OK)
                break;
            data += length;
            offset += count;
        }
    }
    else
        error = __real_sdmmc_write_sectors(card, src, start, sectors);
#if CONFIG_T_PANEL_P4_USB_MSC_DIAGNOSTICS
    record(writes, bytes, sectors, staged,
           staged || card->host.check_buffer_alignment(card->host.slot, src, bytes),
           esp_timer_get_time() - begin, error);
#endif
    return error;
}

#if CONFIG_T_PANEL_P4_USB_MSC_DIAGNOSTICS
extern "C" esp_err_t __real_sdmmc_read_sectors(sdmmc_card_t *, void *, size_t, size_t);

extern "C" esp_err_t __wrap_sdmmc_read_sectors(sdmmc_card_t *card, void *dest,
                                              size_t start, size_t sectors)
{
    IoLock lock;
    if (card != active_card || !write_buffer)
        return __real_sdmmc_read_sectors(card, dest, start, sectors);
    const size_t bytes = sectors * card->csd.sector_size;
    const auto begin = esp_timer_get_time();
    const auto error = __real_sdmmc_read_sectors(card, dest, start, sectors);
    record(reads, bytes, sectors, false,
           card->host.check_buffer_alignment(card->host.slot, dest, bytes),
           esp_timer_get_time() - begin, error);
    return error;
}
#endif
#endif
