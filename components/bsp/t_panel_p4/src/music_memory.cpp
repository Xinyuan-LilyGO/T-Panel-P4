#include "music_memory.hpp"
#include "music_profile.hpp"
#include <esp_heap_caps.h>
#include <esp_gmf_io_file.h>
#include <esp_audio_simple_dec.h>
#include <esp_log.h>
#include <esp_memory_utils.h>
#include <esp_timer.h>
#include <cstdio>
#include <cstring>

#if CONFIG_T_PANEL_P4_MUSIC_MP3_INTERNAL_RAM
namespace music_memory
{
    // esp_audio_codec 2.5.0 allocates the Layer III state on the first
    // decode. Its module allocator is shared with other codecs and parsers.
    constexpr uint32_t kSram = MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    constexpr uint32_t kPsram = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    constexpr size_t kDmaHeadroom = CONFIG_T_PANEL_P4_MUSIC_DMA_HEADROOM;

    struct Mp3Workspace
    {
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
        struct Block
        {
            unsigned bytes;
            void *address;
        };
        Block blocks[8]{};
#endif
        unsigned count{};
        bool pending{};

        void *allocate(size_t bytes)
        {
            // Leave space for allocator metadata and peripheral DMA requests.
            const bool fits = heap_caps_get_free_size(kSram) >= kDmaHeadroom + bytes + 256U;
            void *ptr = fits ? heap_caps_calloc_prefer(1, bytes, 2, kSram, kPsram)
                             : heap_caps_calloc(1, bytes, kPsram);
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
            blocks[count] = {unsigned(bytes), ptr};
#endif
            ++count;
            return ptr;
        }

#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
        void log() const
        {
            unsigned internal = 0, external = 0;
            char detail[192]{};
            size_t used = 0;
            for (unsigned i = 0; i < count; ++i)
            {
                const auto &block = blocks[i];
                const bool ram = block.address && esp_ptr_internal(block.address);
                if (ram)
                    internal += block.bytes;
                else if (block.address)
                    external += block.bytes;
                const int n = std::snprintf(detail + used, sizeof(detail) - used, " %u@%p",
                                            block.bytes, block.address);
                if (n > 0 && size_t(n) < sizeof(detail) - used)
                    used += n;
            }
            ESP_LOGI("t_panel_p4_music",
                     "MP3 workspace blocks=%u SRAM=%u PSRAM=%u DMA_free=%u largest=%u%s",
                     count, internal, external, unsigned(heap_caps_get_free_size(kSram)),
                     unsigned(heap_caps_get_largest_free_block(kSram)), detail);
        }
#endif
    };

    // Reset only with the previous pipeline stopped. The TLS pointer limits
    // the allocation override to synchronous calls on the decoder task.
    inline Mp3Workspace workspace;
    inline thread_local Mp3Workspace *active_workspace{};

    void prepare_track(bool mp3)
    {
        workspace = {};
        workspace.pending = mp3;
    }
}

extern "C" {
void *__real_media_lib_module_calloc(const char *module, size_t count, size_t size);

void *__wrap_media_lib_module_calloc(const char *module, size_t count, size_t size)
{
    auto *ws = music_memory::active_workspace;
    // The decoder allocates state, three arrays per channel and a bit reservoir.
    if (ws && ws->count < 8 && count == 1 && module && std::strcmp(module, "AUD_Codec") == 0 &&
        (size == 1968 || size == 4224 || size == 2304 || size == 2312 || size == 8192))
        return ws->allocate(size);
    return __real_media_lib_module_calloc(module, count, size);
}
}
#endif

#if CONFIG_T_PANEL_P4_MUSIC_MP3_INTERNAL_RAM || CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
extern "C" {
decltype(esp_audio_simple_dec_process) __real_esp_audio_simple_dec_process;
esp_audio_err_t __wrap_esp_audio_simple_dec_process(esp_audio_simple_dec_handle_t handle,
                                                    esp_audio_simple_dec_raw_t *input,
                                                    esp_audio_simple_dec_out_t *output)
{
#if CONFIG_T_PANEL_P4_MUSIC_MP3_INTERNAL_RAM
    auto &ws = music_memory::workspace;
    music_memory::active_workspace = ws.pending ? &ws : nullptr;
#endif
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
    const auto start = esp_timer_get_time();
#endif
    const auto result = __real_esp_audio_simple_dec_process(handle, input, output);
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
    music_profile::record_decode(start);
#endif
#if CONFIG_T_PANEL_P4_MUSIC_MP3_INTERNAL_RAM
    music_memory::active_workspace = nullptr;
    if (ws.pending && ((result == ESP_AUDIO_ERR_OK && output && output->decoded_size) ||
                       (result != ESP_AUDIO_ERR_OK && result != ESP_AUDIO_ERR_BUFF_NOT_ENOUGH)))
    {
        ws.pending = false;
#if CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS
        ws.log();
#endif
    }
#endif
    return result;
}
}
#endif

#if CONFIG_ESP_AUDIO_SIMPLE_PLAYER_FILE_EN
extern "C" {
decltype(esp_gmf_io_file_init) __real_esp_gmf_io_file_init;
esp_gmf_err_t __wrap_esp_gmf_io_file_init(file_io_cfg_t *cfg, esp_gmf_io_handle_t *io)
{
    if (!cfg || cfg->dir != ESP_GMF_IO_DIR_READER)
        return __real_esp_gmf_io_file_init(cfg, io);
    auto reader = *cfg;
    reader.cache_size = CONFIG_T_PANEL_P4_MUSIC_FILE_CACHE_SIZE;
    reader.cache_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA;
    return __real_esp_gmf_io_file_init(&reader, io);
}
}
#endif
