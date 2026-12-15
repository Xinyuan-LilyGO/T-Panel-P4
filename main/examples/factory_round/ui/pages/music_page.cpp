#include "page_common.h"
#include "../../services/music_audio.h"

#include "../assets/image/app_icons.h"

#include <cmath>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <iterator>
#include <esp_attr.h>
#include <esp_random.h>
#include <strings.h>
#include <sys/stat.h>

/* Music screen for the round factory UI. The layout follows the Figma frame
 * "Music" (720x720); the queue is populated from the mounted SD card. */

namespace factory::ui
{
    namespace
    {
        constexpr lv_coord_t kCoverX = 35;
        constexpr lv_coord_t kCoverY = 195;
        constexpr lv_coord_t kCoverSize = 288;
        constexpr lv_coord_t kProgressSize = 280;
        constexpr lv_coord_t kSurroundSize = 254;
        constexpr lv_coord_t kVinylSize = 222;
        constexpr lv_coord_t kRecordLabelSize = MUSIC_COVER_SIDE;
        constexpr std::size_t kSpectrumBars = 31;
        constexpr lv_coord_t kBarWidth = 4;
        constexpr lv_coord_t kBarSpacing = 8;
        constexpr lv_coord_t kSpectrumLeft = 374;
        constexpr lv_coord_t kSpectrumBaseline = 469;
        constexpr lv_coord_t kReflectionTop = 477;
        constexpr lv_coord_t kMaxBarHeight = 130;
        constexpr lv_coord_t kSpectrumWidth = (kSpectrumBars - 1) * kBarSpacing + kBarWidth;
        constexpr char kMusicDirectory[] = FACTORY_UI_STORAGE_ROOT "/music";
        constexpr std::size_t kMaxMusicTracks = 32;
        constexpr std::size_t kMusicTextSize = 96;
        constexpr std::size_t kMaxLyricLines = 96;
        constexpr std::size_t kLyricTextSize = 128;
        constexpr std::size_t kSpectrumSamples = 64;
        constexpr std::uint32_t kUiTimerPeriodMs = 50;
        constexpr std::int32_t kProgressArcMax = 360000; // Millidegrees, including for seek.
        constexpr int kProgressWidth = 6;
        constexpr int kKnobSize = 16;

        enum class MusicOrderMode : unsigned
        {
            sequence = 0U,
            shuffle = 1U,
            repeat = 2U,
        };

        constexpr const lv_image_dsc_t *kOrderIcons[] = {
            &audio_shunxun, &audio_shuiji, &audio_xunhuan};
        constexpr const char *kOrderNames[] = {"Sequence", "Shuffle", "Repeat one"};

        struct MusicTrack
        {
            char path[192]{};
            char title[kMusicTextSize]{};
            char artist[kMusicTextSize]{};
        };

        struct LyricLine
        {
            std::uint32_t time_ms{};
            char text[kLyricTextSize]{};
        };

        lv_obj_t *s_play_icon{};
        lv_obj_t *s_order_icon{};
        lv_obj_t *s_volume_arc{};
        lv_obj_t *s_volume_label{};
        lv_obj_t *s_title_label{};
        lv_obj_t *s_artist_label{};
        lv_obj_t *s_elapsed_label{};
        lv_obj_t *s_duration_label{};
        lv_obj_t *s_queue_overlay{};
        lv_obj_t *s_queue_list{};
        lv_obj_t *s_queue_count{};
        lv_obj_t *s_progress_arc{};
        lv_obj_t *s_cover_image{};
        lv_obj_t *s_cover_fallback{};
        lv_draw_buf_t *s_cover_buf{};
        lv_obj_t *s_lyric_previous{};
        lv_obj_t *s_lyric_current{};
        lv_obj_t *s_lyric_next{};
        lv_timer_t *s_timer{};
        lv_obj_t *s_spectrum{};
        std::uint16_t s_spectrum_levels[kSpectrumBars]{};
        bool s_playing{};
        bool s_finished_handled{};
        bool s_progress_dragging{};
        MusicOrderMode s_order_mode{MusicOrderMode::sequence};
        std::uint8_t s_shuffled[kMaxMusicTracks]{};
        unsigned s_track_index{};
        EXT_RAM_BSS_ATTR MusicTrack s_tracks[kMaxMusicTracks]{};
        std::size_t s_track_count{};
        EXT_RAM_BSS_ATTR LyricLine s_lyrics[kMaxLyricLines]{};
        std::size_t s_lyric_count{};
        std::size_t s_next_lyric{};
        std::uint32_t s_elapsed_seconds{};
        std::uint32_t s_duration_seconds{};
        struct ProgressClock
        {
            std::uint32_t sample{};
            std::uint32_t visual{};
            std::uint32_t tick{};
            std::uint32_t duration{};
        } s_progress_clock;

        void playClicked(lv_event_t *event);
        void previousClicked(lv_event_t *event);
        void nextClicked(lv_event_t *event);
        void orderClicked(lv_event_t *event);
        void queueClicked(lv_event_t *event);
        void queueCloseClicked(lv_event_t *event);
        void queueItemClicked(lv_event_t *event);
        void volumeChanged(lv_event_t *event);
        void musicPageEnter(Page *page);
        void musicTimer(lv_timer_t *timer);
        void progressChanged(lv_event_t *event);
        void updateTimeLabel(lv_obj_t *label, std::uint32_t milliseconds, std::uint32_t &shown_seconds);
        void updateQueueCount();

        bool isMusicFile(const char *name)
        {
            if (name == nullptr || name[0] == '.')
                return false;
            const char *extension = std::strrchr(name, '.');
            if (extension == nullptr)
                return false;
            return strcasecmp(extension, ".mp3") == 0 ||
                   strcasecmp(extension, ".wav") == 0;
        }

        void scanMusicDirectory()
        {
            // A rescan can reorder directory entries or remove the last selection.
            char selected[sizeof(MusicTrack::path)]{};
            if (s_track_index < s_track_count)
                std::memcpy(selected, s_tracks[s_track_index].path, sizeof(selected));
            s_track_index = 0U;
            s_track_count = 0U;
            for (MusicTrack &track : s_tracks)
                track = {};
            DIR *directory = opendir(kMusicDirectory);
            if (directory == nullptr)
                return;

            while (s_track_count < kMaxMusicTracks)
            {
                dirent *entry = readdir(directory);
                if (entry == nullptr)
                    break;
                if (!isMusicFile(entry->d_name))
                    continue;

                MusicTrack &track = s_tracks[s_track_count];
                const int path_length = std::snprintf(track.path, sizeof(track.path),
                                                       "%s/%s", kMusicDirectory,
                                                       entry->d_name);
                if (path_length <= 0 || static_cast<std::size_t>(path_length) >= sizeof(track.path))
                    continue;
                struct stat file_info{};
                if (stat(track.path, &file_info) != 0 || !S_ISREG(file_info.st_mode))
                    continue;
                // Keep the extension in the filename fallback so the queue
                // shows the actual file stored on the SD card.
                const std::size_t name_length = std::strlen(entry->d_name);
                const std::size_t copy_length = name_length < sizeof(track.title) - 1U
                    ? name_length : sizeof(track.title) - 1U;
                std::memcpy(track.title, entry->d_name, copy_length);
                track.title[copy_length] = '\0';
                std::snprintf(track.artist, sizeof(track.artist), "%s", "Unknown artist");

                char metadata_title[kMusicTextSize]{};
                char metadata_artist[kMusicTextSize]{};
                char metadata_album[kMusicTextSize]{};
                if (music_audio_read_metadata(track.path,
                                               metadata_title, sizeof(metadata_title),
                                               metadata_artist, sizeof(metadata_artist),
                                               metadata_album, sizeof(metadata_album)))
                {
                    if (metadata_title[0] != '\0')
                        std::snprintf(track.title, sizeof(track.title), "%s", metadata_title);
                    if (metadata_artist[0] != '\0')
                        std::snprintf(track.artist, sizeof(track.artist), "%s", metadata_artist);
                }
                if (std::strcmp(track.path, selected) == 0)
                    s_track_index = s_track_count;
                ++s_track_count;
            }
            closedir(directory);
        }

        void clearLyrics()
        {
            s_lyric_count = 0U;
            s_next_lyric = kMaxLyricLines + 1U; // Force a refresh even at the same index on a new track.
            for (LyricLine &line : s_lyrics)
                line = {};
        }

        void parseLyrics(const char *text)
        {
            if (text == nullptr)
                return;
            const char *cursor = text;
            while (*cursor != '\0' && s_lyric_count < kMaxLyricLines)
            {
                const char *line_end = std::strchr(cursor, '\n');
                const std::size_t line_size = line_end != nullptr
                    ? static_cast<std::size_t>(line_end - cursor) : std::strlen(cursor);
                if (line_size >= 6U && cursor[0] == '[')
                {
                    const char *colon = static_cast<const char *>(std::memchr(cursor + 1, ':', line_size - 1U));
                    const char *close = static_cast<const char *>(std::memchr(cursor + 1, ']', line_size - 1U));
                    if (colon != nullptr && close != nullptr && colon < close)
                    {
                        const unsigned minutes = static_cast<unsigned>(std::atoi(cursor + 1));
                        const unsigned seconds = static_cast<unsigned>(std::atoi(colon + 1));
                        std::uint32_t fraction_ms = 0U;
                        const char *dot = static_cast<const char *>(std::memchr(colon + 1, '.',
                                                                                  static_cast<std::size_t>(close - colon - 1)));
                        if (dot != nullptr && dot + 1 < close)
                        {
                            const unsigned fraction = static_cast<unsigned>(std::atoi(dot + 1));
                            const std::size_t digits = static_cast<std::size_t>(close - dot - 1);
                            fraction_ms = digits == 1U ? fraction * 100U
                                         : digits == 2U ? fraction * 10U : fraction;
                        }
                        const std::uint32_t time_ms = (minutes * 60U + seconds) * 1000U + fraction_ms;
                        const char *lyric = close + 1;
                        const std::size_t lyric_size = line_size - static_cast<std::size_t>(lyric - cursor);
                        if (lyric_size > 0U)
                        {
                            LyricLine &entry = s_lyrics[s_lyric_count++];
                            entry.time_ms = time_ms;
                            const std::size_t copy_size = lyric_size < sizeof(entry.text) - 1U
                                ? lyric_size : sizeof(entry.text) - 1U;
                            std::memcpy(entry.text, lyric, copy_size);
                            entry.text[copy_size] = '\0';
                        }
                    }
                }
                cursor = line_end != nullptr ? line_end + 1 : cursor + line_size;
            }
        }
        void updateLyricLabels(std::uint32_t position_ms)
        {
            std::size_t next_index = s_next_lyric;
            if (next_index > s_lyric_count ||
                (next_index > 0U && s_lyrics[next_index - 1U].time_ms > position_ms))
                next_index = 0U;
            while (next_index < s_lyric_count && s_lyrics[next_index].time_ms <= position_ms)
                ++next_index;
            if (next_index == s_next_lyric)
                return;
            s_next_lyric = next_index;
            const char *previous = next_index >= 2U ? s_lyrics[next_index - 2U].text : "";
            const char *current = next_index > 0U ? s_lyrics[next_index - 1U].text : "";
            const char *next = next_index < s_lyric_count ? s_lyrics[next_index].text : "";
            if (s_lyric_previous != nullptr)
                lv_label_set_text(s_lyric_previous, previous);
            if (s_lyric_current != nullptr)
                lv_label_set_text(s_lyric_current, current[0] != '\0' ? current : "No lyrics");
            if (s_lyric_next != nullptr)
                lv_label_set_text(s_lyric_next, next);
        }

        lv_obj_t *musicLabel(lv_obj_t *parent, const char *text, const lv_font_t *font,
                             lv_coord_t x, lv_coord_t y, lv_coord_t width,
                             lv_opa_t opacity = LV_OPA_COVER)
        {
            lv_obj_t *label = page_ui_label(parent, text, font, BG_COLOR_WHITE);
            lv_obj_set_pos(label, x, y);
            lv_obj_set_width(label, width);
            lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_CLIP);
            lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_set_style_text_opa(label, opacity, 0);
            lv_obj_remove_flag(label, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_flag(label, LV_OBJ_FLAG_GESTURE_BUBBLE);
            return label;
        }

        lv_obj_t *musicCircle(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                              lv_coord_t size, lv_opa_t opacity)
        {
            lv_obj_t *circle = lv_obj_create(parent);
            lv_obj_remove_style_all(circle);
            lv_obj_set_pos(circle, x, y);
            lv_obj_set_size(circle, size, size);
            lv_obj_set_style_radius(circle, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(circle, lv_color_hex(BG_COLOR_WHITE), 0);
            lv_obj_set_style_bg_opa(circle, opacity, 0);
            lv_obj_remove_flag(circle, static_cast<lv_obj_flag_t>(
                                           LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
            lv_obj_add_flag(circle, LV_OBJ_FLAG_GESTURE_BUBBLE);
            return circle;
        }

        lv_obj_t *musicImageButton(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                                   lv_coord_t size, const lv_image_dsc_t *source,
                                   std::uint16_t scale, lv_event_cb_t callback,
                                   lv_obj_t **icon_out = nullptr)
        {
            lv_obj_t *button = musicCircle(parent, x, y, size, LV_OPA_20);
            lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
            if (callback != nullptr)
                lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, nullptr);

            lv_obj_t *image = lv_image_create(button);
            lv_image_set_src(image, source);
            lv_image_set_scale(image, scale);
            lv_obj_center(image);
            lv_obj_remove_flag(image, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_flag(image, LV_OBJ_FLAG_GESTURE_BUBBLE);
            if (icon_out != nullptr)
                *icon_out = image;
            return button;
        }

        void releaseCover()
        {
            if (s_cover_image != nullptr)
                lv_image_set_src(s_cover_image, nullptr);
            if (s_cover_buf != nullptr)
                lv_draw_buf_destroy(s_cover_buf);
            s_cover_buf = nullptr;
            if (s_cover_fallback != nullptr)
                lv_obj_clear_flag(s_cover_fallback, LV_OBJ_FLAG_HIDDEN);
        }

        void applyTrackMetadata()
        {
            music_metadata_t *metadata = music_audio_take_metadata();
            if (metadata == nullptr)
                return;

            clearLyrics();
            parseLyrics(metadata->external_lyrics);
            if (s_lyric_count == 0U)
                parseLyrics(metadata->embedded_lyrics);

            if (metadata->has_cover && s_cover_image != nullptr)
            {
                s_cover_buf = lv_draw_buf_create(kRecordLabelSize, kRecordLabelSize,
                                                 LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
                if (s_cover_buf != nullptr)
                {
                    for (unsigned row = 0; row < MUSIC_COVER_SIDE; ++row)
                        std::memcpy(s_cover_buf->data + row * s_cover_buf->header.stride,
                                    metadata->pixels + row * MUSIC_COVER_SIDE,
                                    MUSIC_COVER_SIDE * sizeof(std::uint16_t));
                    lv_image_set_src(s_cover_image, s_cover_buf);
                    lv_obj_add_flag(s_cover_fallback, LV_OBJ_FLAG_HIDDEN);
                }
            }
            music_audio_free_metadata(metadata);
        }

        void updateTrack(unsigned index)
        {
            if (s_track_count == 0U)
            {
                s_track_index = 0U;
                clearLyrics();
                releaseCover();
                if (s_title_label != nullptr)
                    lv_label_set_text(s_title_label, "No music files");
                if (s_artist_label != nullptr)
                    lv_label_set_text(s_artist_label, "Add audio files to /sdcard/music");
                return;
            }
            s_track_index = index % s_track_count;
            releaseCover();
            clearLyrics();
            music_audio_request_metadata(s_tracks[s_track_index].path);
            if (s_title_label != nullptr)
                lv_label_set_text(s_title_label, s_tracks[s_track_index].title);
            if (s_artist_label != nullptr)
                lv_label_set_text(s_artist_label, s_tracks[s_track_index].artist);
        }

        void setPlayIcon(bool playing)
        {
            if (s_playing == playing)
                return;
            s_playing = playing;
            if (s_play_icon != nullptr)
                lv_image_set_src(s_play_icon, playing ? &audio_suspend : &audio_play);
        }

        bool playTrack(unsigned index)
        {
            if (s_track_count == 0U || index >= s_track_count)
                return false;
            // Stop the previous pipeline before scheduling the next card read.
            const music_audio_state_t previous_state = music_audio_state();
            if (previous_state == MUSIC_AUDIO_STATE_PLAYING ||
                previous_state == MUSIC_AUDIO_STATE_PAUSED)
                music_audio_stop();
            if (index != s_track_index)
                updateTrack(index);
            (void)music_audio_enter();
            const bool started = music_audio_play(s_tracks[s_track_index].path);
            // A failed probe can leave the previous FINISHED state latched.
            s_finished_handled = !started;
            s_progress_dragging = false;
            s_progress_clock = {};
            setPlayIcon(started);
            if (s_progress_arc != nullptr)
                lv_arc_set_value(s_progress_arc, 0);
            return started;
        }

        void shuffleTracks()
        {
            if (s_order_mode != MusicOrderMode::shuffle || s_track_count < 2U)
                return;
            // Keep the current song first and shuffle the rest once. Walking
            // the same permutation backwards also works across the wrap.
            for (unsigned i = 0; i < s_track_count; ++i)
                s_shuffled[i] = i;
            std::swap(s_shuffled[0], s_shuffled[s_track_index]);
            for (unsigned i = s_track_count - 1U; i > 1U; --i)
                std::swap(s_shuffled[i], s_shuffled[1U + esp_random() % i]);
        }

        void advanceTrack(bool previous)
        {
            const unsigned count = s_track_count;
            if (count == 0U)
                return;
            const unsigned step = previous ? count - 1U : 1U;
            if (s_order_mode == MusicOrderMode::shuffle && count > 1U)
            {
                const auto current = std::find(s_shuffled, s_shuffled + count, s_track_index);
                (void)playTrack(s_shuffled[(current - s_shuffled + step) % count]);
            }
            else
                (void)playTrack((s_track_index + step) % count);
        }

        void playClicked(lv_event_t *event)
        {
            if (event == nullptr || lv_event_get_code(event) != LV_EVENT_CLICKED ||
                s_play_icon == nullptr)
                return;

            const music_audio_state_t state = music_audio_state();
            s_progress_clock = {};
            if (state == MUSIC_AUDIO_STATE_PLAYING || state == MUSIC_AUDIO_STATE_PAUSED)
            {
                const bool pause = state == MUSIC_AUDIO_STATE_PLAYING;
                music_audio_pause(pause);
                setPlayIcon(!pause);
            }
            else if (s_track_count > 0U)
            {
                (void)music_audio_enter();
                const bool started = music_audio_play(s_tracks[s_track_index].path);
                s_finished_handled = !started;
                setPlayIcon(started);
            }
        }

        void previousClicked(lv_event_t *event)
        {
            if (event == nullptr || lv_event_get_code(event) != LV_EVENT_CLICKED)
                return;

            advanceTrack(true);
        }

        void nextClicked(lv_event_t *event)
        {
            if (event == nullptr || lv_event_get_code(event) != LV_EVENT_CLICKED)
                return;

            advanceTrack(false);
        }

        void orderClicked(lv_event_t *event)
        {
            if (event == nullptr || lv_event_get_code(event) != LV_EVENT_CLICKED ||
                s_order_icon == nullptr)
                return;

            const auto mode = (static_cast<unsigned>(s_order_mode) + 1U) % std::size(kOrderIcons);
            s_order_mode = static_cast<MusicOrderMode>(mode);
            shuffleTracks();
            lv_image_set_src(s_order_icon, kOrderIcons[mode]);
            updateQueueCount();
        }

        void setQueueVisible(bool visible)
        {
            if (s_queue_overlay == nullptr)
                return;

            if (visible)
                lv_obj_clear_flag(s_queue_overlay, LV_OBJ_FLAG_HIDDEN);
            else
                lv_obj_add_flag(s_queue_overlay, LV_OBJ_FLAG_HIDDEN);
        }

        void queueClicked(lv_event_t *event)
        {
            if (event == nullptr || lv_event_get_code(event) != LV_EVENT_CLICKED)
                return;
            const bool visible = s_queue_overlay != nullptr &&
                                 !lv_obj_has_flag(s_queue_overlay, LV_OBJ_FLAG_HIDDEN);
            setQueueVisible(!visible);
        }

        void queueCloseClicked(lv_event_t *event)
        {
            if (event == nullptr || lv_event_get_code(event) != LV_EVENT_CLICKED)
                return;
            setQueueVisible(false);
        }

        void queueItemClicked(lv_event_t *event)
        {
            if (event == nullptr || lv_event_get_code(event) != LV_EVENT_CLICKED)
                return;

            const unsigned index = static_cast<unsigned>(reinterpret_cast<std::uintptr_t>(
                lv_event_get_user_data(event)));
            if (index >= s_track_count)
                return;
            (void)playTrack(index);
            shuffleTracks();
            setQueueVisible(false);
        }

        lv_obj_t *queueRow(lv_obj_t *parent, lv_coord_t y, const char *title,
                           const char *artist, unsigned index)
        {
            lv_obj_t *row = page_ui_list_row(parent, 454, 68);
            lv_obj_set_pos(row, 0, y);
            lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(row, queueItemClicked, LV_EVENT_CLICKED,
                                reinterpret_cast<void *>(static_cast<std::uintptr_t>(index)));

            lv_obj_t *title_label = musicLabel(row, title, &lv_font_Inter_18pt_Regular_20,
                                               20, 8, 330);
            lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_LEFT, 0);
            lv_obj_t *artist_label = musicLabel(row, artist, &lv_font_Inter_18pt_Regular_16,
                                                20, 36, 330, LV_OPA_70);
            lv_obj_set_style_text_align(artist_label, LV_TEXT_ALIGN_LEFT, 0);
            return row;
        }

        void createQueueCard(lv_obj_t *parent)
        {
            s_queue_overlay = page_ui_list_overlay(parent, "Music queue",
                                                    queueCloseClicked, &s_queue_list);
            if (s_queue_overlay == nullptr || s_queue_list == nullptr)
                return;
            lv_obj_t *card = lv_obj_get_parent(s_queue_list);
            s_queue_count = musicLabel(card, "0 tracks", &lv_font_Inter_18pt_Regular_16,
                                         24, 376, 450, LV_OPA_80);
            lv_obj_set_style_text_align(s_queue_count, LV_TEXT_ALIGN_CENTER, 0);
            for (std::size_t index = 0U; index < s_track_count; ++index)
                queueRow(s_queue_list, static_cast<lv_coord_t>(index * 76U),
                         s_tracks[index].title, s_tracks[index].artist,
                         static_cast<unsigned>(index));
            if (s_track_count == 0U)
                queueRow(s_queue_list, 0, "No music files", "Add audio files to /sdcard/music", 0);

        }

        void updateQueueCount()
        {
            if (s_queue_count != nullptr)
                lv_label_set_text_fmt(s_queue_count, "%u track%s  /  %s", static_cast<unsigned>(s_track_count),
                                      s_track_count == 1U ? "" : "s", kOrderNames[static_cast<unsigned>(s_order_mode)]);
        }

        void volumeChanged(lv_event_t *event)
        {
            if (event == nullptr || s_volume_arc == nullptr)
                return;

            const lv_event_code_t code = lv_event_get_code(event);
            if (code != LV_EVENT_VALUE_CHANGED && code != LV_EVENT_RELEASED &&
                code != LV_EVENT_PRESS_LOST && code != LV_EVENT_CLICKED)
                return;

            const int value = static_cast<int>(lv_arc_get_value(s_volume_arc));
            music_audio_set_volume_percent(value);
            if (s_volume_label != nullptr)
                lv_label_set_text_fmt(s_volume_label, "%d%%", value);
        }

        std::uint32_t progressPosition(std::uint32_t position, std::uint32_t duration, bool playing)
        {
            auto &clock = s_progress_clock;
            const auto now = lv_tick_get();
            position = std::min(position, duration);
            std::uint32_t visual = position;
            if (playing && clock.duration == duration && position > clock.sample && clock.sample != 0)
            {
                // Advance at real time through PCM block jitter, but never drift
                // more than half a UI tick from the writer or coast through a stall.
                const std::int64_t predicted = std::int64_t(clock.visual) + (now - clock.tick);
                constexpr std::int64_t tolerance = kUiTimerPeriodMs / 2;
                const auto error = predicted - position;
                if (std::abs(error) <= tolerance)
                    visual = std::min<std::int64_t>(predicted, duration);
            }
            else if (playing && clock.duration == duration && position == clock.sample)
                visual = clock.visual;
            clock = playing ? ProgressClock{position, visual, now, duration} : ProgressClock{};
            return visual;
        }

        void drawProgressKnob(lv_event_t *event)
        {
            // LVGL rounds the arc and its knob to whole degrees. The knob covers
            // the resulting < 2.4 px gap while its antialiased edge moves smoothly.
            auto *arc = lv_event_get_target_obj(event);
            const float angle = lv_arc_get_value(arc) * (6.28318530718f / kProgressArcMax);
            constexpr float radius = (kProgressSize - kProgressWidth) * 0.5f;
            const float x = radius * std::sin(angle);
            const float y = -radius * std::cos(angle);
            const int ix = static_cast<int>(std::floor(x));
            const int iy = static_cast<int>(std::floor(y));
            lv_area_t bounds;
            lv_obj_get_coords(arc, &bounds);
            const int left = bounds.x1 + kProgressSize / 2 + ix - 7;
            const int top = bounds.y1 + kProgressSize / 2 + iy - 7;
            const lv_area_t area{left, top, left + kKnobSize - 1, top + kKnobSize - 1};

            alignas(LV_DRAW_BUF_ALIGN) static std::uint8_t alpha[kKnobSize * kKnobSize];
            static lv_image_dsc_t mask{};
            mask.header.magic = LV_IMAGE_HEADER_MAGIC;
            mask.header.cf = LV_COLOR_FORMAT_A8;
            mask.header.w = mask.header.h = mask.header.stride = kKnobSize;
            mask.data_size = sizeof(alpha);
            mask.data = alpha;
            for (int row = 0; row < kKnobSize; ++row)
            {
                const float dy = row - 7 - (y - iy);
                for (int col = 0; col < kKnobSize; ++col)
                {
                    const float dx = col - 7 - (x - ix);
                    const float coverage = 8.f - std::sqrt(dx * dx + dy * dy);
                    alpha[row * kKnobSize + col] = static_cast<std::uint8_t>(
                        255.f * std::clamp(coverage, 0.f, 1.f));
                }
            }
            lv_draw_image_dsc_t dsc;
            lv_draw_image_dsc_init(&dsc);
            dsc.src = &mask;
            dsc.recolor = lv_color_hex(BG_COLOR_WHITE);
            dsc.recolor_opa = LV_OPA_COVER;
            lv_draw_image(lv_event_get_layer(event), &dsc, &area);
        }

        void progressChanged(lv_event_t *event)
        {
            if (event == nullptr || s_progress_arc == nullptr)
                return;
            const lv_event_code_t code = lv_event_get_code(event);
            if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING &&
                code != LV_EVENT_VALUE_CHANGED && code != LV_EVENT_RELEASED &&
                code != LV_EVENT_PRESS_LOST)
                return;

            if (code == LV_EVENT_PRESSED || code == LV_EVENT_PRESSING)
                s_progress_dragging = true;
            const std::uint32_t duration = music_audio_duration_ms();
            const std::uint32_t position = duration > 0U
                ? static_cast<std::uint32_t>(static_cast<std::uint64_t>(
                    duration) * lv_arc_get_value(s_progress_arc) / kProgressArcMax)
                : 0U;
            updateTimeLabel(s_elapsed_label, position, s_elapsed_seconds);
            updateLyricLabels(position);

            // LVGL sends CLICKED after RELEASED. Commit a single seek per gesture.
            if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST)
            {
                s_progress_dragging = false;
                s_progress_clock = {};
                if (duration > 0U)
                    (void)music_audio_seek_ms(position);
            }
        }

        void createCover(lv_obj_t *parent)
        {
            lv_obj_t *cover = lv_obj_create(parent);
            lv_obj_remove_style_all(cover);
            lv_obj_set_pos(cover, kCoverX, kCoverY);
            lv_obj_set_size(cover, kCoverSize, kCoverSize);
            lv_obj_remove_flag(cover, static_cast<lv_obj_flag_t>(
                                          LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
            lv_obj_add_flag(cover, LV_OBJ_FLAG_GESTURE_BUBBLE);

            musicCircle(cover, (kCoverSize - kSurroundSize) / 2,
                        (kCoverSize - kSurroundSize) / 2, kSurroundSize, LV_OPA_20);

            // Keep the record silhouette and label, but omit the decorative
            // concentric grooves and the spindle dot at the center.
            lv_obj_t *vinyl = musicCircle(
                cover, (kCoverSize - kVinylSize) / 2,
                (kCoverSize - kVinylSize) / 2, kVinylSize, LV_OPA_80);
            lv_obj_set_style_bg_color(vinyl, lv_color_hex(UI_COLOR_NAVY), 0);

            lv_obj_t *recordLabel = musicCircle(
                cover, (kCoverSize - kRecordLabelSize) / 2,
                (kCoverSize - kRecordLabelSize) / 2, kRecordLabelSize, LV_OPA_80);
            lv_obj_set_style_bg_color(recordLabel, lv_color_hex(BG_COLOR_WHITE), 0);
            lv_obj_set_style_clip_corner(recordLabel, true, 0);

            // The decoded artwork is kept at the exact record-label size so
            // it remains clipped to the circular centre.  Until metadata is
            // available, show the compact music glyph as a clear fallback.
            s_cover_image = lv_image_create(recordLabel);
            lv_obj_set_size(s_cover_image, kRecordLabelSize, kRecordLabelSize);
            lv_image_set_inner_align(s_cover_image, LV_IMAGE_ALIGN_CENTER);
            lv_obj_center(s_cover_image);
            lv_obj_remove_flag(s_cover_image, LV_OBJ_FLAG_CLICKABLE);
            s_cover_fallback = lv_image_create(recordLabel);
            lv_image_set_src(s_cover_fallback, &dotted_music_100);
            lv_image_set_scale(s_cover_fallback, 154U); // 100px -> about 60px
            lv_obj_center(s_cover_fallback);
            lv_obj_remove_flag(s_cover_fallback, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_flag(s_cover_fallback, LV_OBJ_FLAG_GESTURE_BUBBLE);

            lv_obj_t *progress = lv_arc_create(cover);
            lv_obj_remove_style_all(progress);
            lv_obj_set_size(progress, kProgressSize, kProgressSize);
            lv_obj_center(progress);
            lv_arc_set_rotation(progress, 270);
            lv_arc_set_bg_angles(progress, 0, 360);
            lv_arc_set_range(progress, 0, kProgressArcMax);
            lv_arc_set_value(progress, 0);
            lv_obj_set_style_arc_color(progress, lv_color_hex(BG_COLOR_WHITE), LV_PART_MAIN);
            lv_obj_set_style_arc_opa(progress, LV_OPA_40, LV_PART_MAIN);
            lv_obj_set_style_arc_width(progress, 3, LV_PART_MAIN);
            lv_obj_set_style_arc_rounded(progress, true, LV_PART_MAIN);
            lv_obj_set_style_arc_color(progress, lv_color_hex(BG_COLOR_WHITE), LV_PART_INDICATOR);
            lv_obj_set_style_arc_width(progress, kProgressWidth, LV_PART_INDICATOR);
            lv_obj_set_style_arc_rounded(progress, true, LV_PART_INDICATOR);
            // Include the fractional offset in LVGL's old/new knob invalidation.
            lv_obj_set_style_bg_opa(progress, LV_OPA_TRANSP, LV_PART_KNOB);
            lv_obj_set_style_pad_all(progress, 8, LV_PART_KNOB);
            lv_obj_add_event_cb(progress, drawProgressKnob, LV_EVENT_DRAW_MAIN_END, nullptr);
            lv_obj_add_flag(progress, static_cast<lv_obj_flag_t>(
                                      LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_ADV_HITTEST));
            lv_obj_add_event_cb(progress, progressChanged, LV_EVENT_ALL, nullptr);
            s_progress_arc = progress;
        }

        void drawSpectrum(lv_event_t *event)
        {
            static const lv_coord_t heights[kSpectrumBars] = {
                12, 20, 30, 23, 40, 57, 45, 72, 94, 66, 84, 112, 98, 76, 89, 63,
                51, 72, 91, 68, 48, 62, 44, 34, 49, 36, 26, 34, 21, 14, 9};
            static const std::uint8_t opacities[kSpectrumBars] = {
                199, 204, 212, 217, 222, 227, 232, 237, 240, 245, 247, 250, 252, 255, 255, 255,
                255, 252, 250, 247, 245, 240, 237, 232, 227, 222, 217, 212, 204, 199, 199};

            lv_layer_t *layer = lv_event_get_layer(event);
            lv_area_t bounds{};
            lv_obj_get_coords(lv_event_get_target_obj(event), &bounds);
            const lv_coord_t baseline = bounds.y1 + kMaxBarHeight;
            const lv_coord_t reflection_top = baseline + (kReflectionTop - kSpectrumBaseline);

            lv_draw_rect_dsc_t bar;
            lv_draw_rect_dsc_init(&bar);
            bar.bg_color = lv_color_hex(BG_COLOR_WHITE);
            bar.radius = 2;
            lv_draw_rect_dsc_t reflection = bar;
            reflection.bg_opa = 46;
            reflection.bg_grad.dir = LV_GRAD_DIR_VER;
            reflection.bg_grad.stops[0].color = lv_color_hex(BG_COLOR_WHITE);
            reflection.bg_grad.stops[0].opa = LV_OPA_COVER;
            reflection.bg_grad.stops[1].color = lv_color_hex(BG_COLOR_WHITE);
            reflection.bg_grad.stops[1].opa = LV_OPA_TRANSP;

            for (std::size_t index = 0; index < kSpectrumBars; ++index)
            {
                const lv_coord_t x = bounds.x1 + static_cast<lv_coord_t>(index) * kBarSpacing;
                // Zero is only used before the first waveform sample.
                const lv_coord_t height = s_spectrum_levels[index] ? s_spectrum_levels[index] : heights[index];
                const lv_coord_t reflection_height = std::max<lv_coord_t>(3, height / 4);
                bar.bg_opa = opacities[index];
                const lv_area_t column{x, baseline - height, x + kBarWidth - 1, baseline - 1};
                const lv_area_t mirror{x, reflection_top, x + kBarWidth - 1, reflection_top + reflection_height - 1};
                lv_draw_rect(layer, &bar, &column);
                lv_draw_rect(layer, &reflection, &mirror);
            }
        }

        void createSpectrum(lv_obj_t *parent)
        {
            constexpr lv_coord_t top = kSpectrumBaseline - kMaxBarHeight;
            s_spectrum = lv_obj_create(parent);
            lv_obj_remove_style_all(s_spectrum);
            lv_obj_set_pos(s_spectrum, kSpectrumLeft, top);
            lv_obj_set_size(s_spectrum, kSpectrumWidth, kReflectionTop + kMaxBarHeight / 4 - top);
            lv_obj_remove_flag(s_spectrum, static_cast<lv_obj_flag_t>(
                LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE));
            lv_obj_add_flag(s_spectrum, LV_OBJ_FLAG_GESTURE_BUBBLE);
            lv_obj_add_event_cb(s_spectrum, drawSpectrum, LV_EVENT_DRAW_MAIN, nullptr);
        }

        void createControls(lv_obj_t *parent)
        {
            musicImageButton(parent, 130, 556, 68, kOrderIcons[static_cast<unsigned>(s_order_mode)],
                             LV_SCALE_NONE, orderClicked, &s_order_icon);

            musicImageButton(parent, 222, 556, 68, &audio_prev,
                             LV_SCALE_NONE, previousClicked);

            lv_obj_t *play = musicCircle(parent, 314, 540, 96, LV_OPA_COVER);
            lv_obj_add_flag(play, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(play, playClicked, LV_EVENT_CLICKED, nullptr);
            lv_obj_t *play_icon = lv_image_create(play);
            lv_image_set_src(play_icon, &audio_play);
            lv_image_set_scale(play_icon, LV_SCALE_NONE);
            lv_obj_center(play_icon);
            lv_obj_remove_flag(play_icon, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_flag(play_icon, LV_OBJ_FLAG_GESTURE_BUBBLE);
            s_play_icon = play_icon;

            musicImageButton(parent, 434, 556, 68, &audio_next,
                             LV_SCALE_NONE, nextClicked);
            musicImageButton(parent, 526, 556, 68, &audio_queue_icon,
                             LV_SCALE_NONE, queueClicked);
        }

        void createVolume(lv_obj_t *parent)
        {
            // The volume control follows the round display edge.  Keep the
            // track behind the controls and use a solid white indicator for
            // the current level.
            lv_obj_t *volume = lv_arc_create(parent);
            lv_obj_remove_style_all(volume);
            lv_obj_set_size(volume, 680, 680);
            lv_obj_center(volume);
            lv_arc_set_bg_angles(volume, 70, 110);
            lv_arc_set_rotation(volume, 270);
            lv_arc_set_mode(volume, LV_ARC_MODE_REVERSE);
            lv_arc_set_range(volume, 0, 100);
            const uint8_t volume_percent = music_audio_get_volume_percent();
            lv_arc_set_value(volume, volume_percent > 0U ? volume_percent : 65U);
            lv_obj_set_style_arc_color(volume, lv_color_hex(BG_COLOR_WHITE), LV_PART_MAIN);
            lv_obj_set_style_arc_opa(volume, LV_OPA_50, LV_PART_MAIN);
            lv_obj_set_style_arc_width(volume, 10, LV_PART_MAIN);
            lv_obj_set_style_arc_rounded(volume, true, LV_PART_MAIN);
            lv_obj_set_style_arc_color(volume, lv_color_hex(BG_COLOR_WHITE), LV_PART_INDICATOR);
            lv_obj_set_style_arc_opa(volume, LV_OPA_COVER, LV_PART_INDICATOR);
            lv_obj_set_style_arc_width(volume, 10, LV_PART_INDICATOR);
            lv_obj_set_style_arc_rounded(volume, true, LV_PART_INDICATOR);
            lv_obj_set_style_bg_color(volume, lv_color_hex(BG_COLOR_WHITE), LV_PART_KNOB);
            lv_obj_set_style_bg_opa(volume, LV_OPA_COVER, LV_PART_KNOB);
            lv_obj_set_style_radius(volume, LV_RADIUS_CIRCLE, LV_PART_KNOB);
            lv_obj_set_style_pad_all(volume, 3, LV_PART_KNOB);
            lv_obj_add_flag(volume, static_cast<lv_obj_flag_t>(
                                         LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_ADV_HITTEST));
            lv_obj_add_flag(volume, LV_OBJ_FLAG_GESTURE_BUBBLE);
            lv_obj_add_event_cb(volume, volumeChanged, LV_EVENT_ALL, nullptr);
            s_volume_arc = volume;

            // Keep both glyph centers on the same angular positions as the
            // 680 x 680 arc. Move them inward along the radius so the glyph
            // bounds stay clear of the arc stroke, as in the design.
            constexpr double kPi = 3.14159265358979323846;
            constexpr double kRadius = 340.0;
            constexpr double kIconInset = 22.0;
            constexpr double kEndpointAngle = 20.0 * kPi / 180.0;
            const double icon_radius = kRadius - kIconInset;
            const lv_coord_t icon_center_x = 360 + static_cast<lv_coord_t>(
                std::lround(icon_radius * std::cos(kEndpointAngle)));
            const lv_coord_t upper_center_y = 360 - static_cast<lv_coord_t>(
                std::lround(icon_radius * std::sin(kEndpointAngle)));
            const lv_coord_t lower_center_y = 360 + static_cast<lv_coord_t>(
                std::lround(icon_radius * std::sin(kEndpointAngle)));

            lv_obj_t *up = lv_image_create(parent);
            lv_image_set_src(up, &audio_volume_up);
            lv_image_set_scale(up, LV_SCALE_NONE);
            lv_obj_set_pos(up, icon_center_x - 10, upper_center_y - 17);
            lv_obj_add_flag(up, LV_OBJ_FLAG_GESTURE_BUBBLE);

            // The supplied volume artwork is the matching arc line glyph. Use
            // the same asset at the lower end so both ends share one visual style.
            lv_obj_t *down = lv_image_create(parent);
            lv_image_set_src(down, &audio_volume_down);
            lv_image_set_scale(down, LV_SCALE_NONE);
            lv_obj_set_pos(down, icon_center_x - 10, lower_center_y + 14);
            lv_obj_add_flag(down, LV_OBJ_FLAG_GESTURE_BUBBLE);

            s_volume_label = musicLabel(parent, "65%", &lv_font_Inter_18pt_Regular_16,
                                        629, 349, 64, 204);
            lv_label_set_text_fmt(s_volume_label, "%u%%", static_cast<unsigned>(lv_arc_get_value(volume)));
        }

        void updateTimeLabel(lv_obj_t *label, std::uint32_t milliseconds, std::uint32_t &shown_seconds)
        {
            const std::uint32_t seconds = milliseconds / 1000U;
            if (label == nullptr || seconds == shown_seconds)
                return;
            shown_seconds = seconds;
            lv_label_set_text_fmt(label, "%02u:%02u", static_cast<unsigned>(seconds / 60U),
                                  static_cast<unsigned>(seconds % 60U));
        }

        void updateSpectrum()
        {
            std::int16_t samples[kSpectrumSamples]{};
            music_audio_get_waveform(samples, kSpectrumSamples);
            bool changed = false;
            for (std::size_t index = 0U; index < kSpectrumBars; ++index)
            {
                const std::size_t first = index * kSpectrumSamples / kSpectrumBars;
                const std::size_t last = (index + 1U) * kSpectrumSamples / kSpectrumBars;
                std::uint32_t level = 0U;
                std::uint32_t peak = 0U;
                std::size_t count = 0U;
                for (std::size_t sample = first; sample < last; ++sample)
                {
                    const std::int32_t value = samples[sample] < 0 ? -samples[sample] : samples[sample];
                    level += static_cast<std::uint32_t>(value);
                    peak = std::max(peak, static_cast<std::uint32_t>(value));
                    ++count;
                }
                const std::uint32_t average = count > 0U ? level / count : 0U;
                // Blend average level with the peak so the bars retain impact
                // without reacting sharply to one isolated waveform sample.
                const std::uint32_t target = (average * 3U + peak) / 4U;
                const lv_coord_t target_height = static_cast<lv_coord_t>(
                    10U + target * (kMaxBarHeight - 10U) / 32768U);
                std::uint16_t &smoothed = s_spectrum_levels[index];
                const std::uint16_t previous = smoothed;
                if (target_height > smoothed)
                    smoothed = static_cast<std::uint16_t>(smoothed +
                        (target_height - smoothed + 2U) / 3U);
                else if (smoothed > target_height)
                    smoothed = static_cast<std::uint16_t>(smoothed -
                        (smoothed - target_height + 5U) / 6U);
                changed |= previous != smoothed;
            }
            if (changed && s_spectrum != nullptr)
                lv_obj_invalidate(s_spectrum);
        }

        void musicTimer(lv_timer_t *)
        {
            applyTrackMetadata();
            const music_audio_state_t state = music_audio_state();
            const std::uint32_t duration = music_audio_duration_ms();
            const std::uint32_t position = music_audio_position_ms();
            if (s_progress_arc != nullptr && !s_progress_dragging)
            {
                const auto visual = progressPosition(position, duration, state == MUSIC_AUDIO_STATE_PLAYING);
                const auto value = duration > 0U ? static_cast<std::int32_t>(
                    static_cast<std::uint64_t>(visual) * kProgressArcMax / duration) : 0;
                if (lv_arc_get_value(s_progress_arc) != value)
                    lv_arc_set_value(s_progress_arc, value);
            }
            setPlayIcon(state == MUSIC_AUDIO_STATE_PLAYING);
            if (!s_progress_dragging)
            {
                updateTimeLabel(s_elapsed_label, position, s_elapsed_seconds);
                updateTimeLabel(s_duration_label, duration, s_duration_seconds);
                updateLyricLabels(position);
            }
            if (s_playing)
                updateSpectrum();
            if (state == MUSIC_AUDIO_STATE_FINISHED && !s_finished_handled)
            {
                s_finished_handled = true;
                if (s_order_mode == MusicOrderMode::repeat)
                    (void)playTrack(s_track_index);
                else
                    advanceTrack(false);
            }
        }

        void musicPageCreate(Page *page)
        {
            if (page == nullptr || page->root == nullptr)
                return;

            s_play_icon = nullptr;
            s_order_icon = nullptr;
            s_volume_arc = nullptr;
            s_volume_label = nullptr;
            s_title_label = nullptr;
            s_artist_label = nullptr;
            s_elapsed_label = nullptr;
            s_duration_label = nullptr;
            s_queue_overlay = nullptr;
            s_queue_list = nullptr;
            s_queue_count = nullptr;
            s_progress_arc = nullptr;
            s_lyric_previous = nullptr;
            s_lyric_current = nullptr;
            s_lyric_next = nullptr;
            s_timer = nullptr;
            s_cover_image = nullptr;
            s_cover_fallback = nullptr;
            s_cover_buf = nullptr;
            s_elapsed_seconds = 0U;
            s_duration_seconds = 0U;
            s_progress_clock = {};
            s_playing = false;
            s_finished_handled = false;
            s_progress_dragging = false;
            clearLyrics();

            scanMusicDirectory();
            shuffleTracks();

            lv_obj_t *root = page->root;
            lv_obj_remove_style_all(root);
            lv_obj_set_size(root, SCREEN_WIDTH, SCREEN_HEIGHT);
            lv_obj_set_style_pad_all(root, 0, 0);
            lv_obj_set_style_text_font(root, &lv_font_Inter_18pt_Regular_16, 0);
            lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);
            lv_obj_set_scrollbar_mode(root, LV_SCROLLBAR_MODE_OFF);
            page_ui_init_app(page);

            musicLabel(root, "Music", &lv_font_Inter_18pt_ExtraBold_36, 160, 41, 400);
            createCover(root);

            s_title_label = musicLabel(root, "Song title", &lv_font_Inter_18pt_ExtraBold_36,
                                       293, 166, 400);
            s_artist_label = musicLabel(root, "artist/album", &lv_font_Inter_18pt_Regular_20,
                                        292, 210, 400, 199);
            updateTrack(s_track_index);
            s_lyric_previous = musicLabel(root, "", &lv_font_Inter_18pt_Regular_20, 340, 252, 300);
            s_lyric_current = musicLabel(root, "No lyrics", &lv_font_Inter_18pt_ExtraBold_24, 340, 284, 300, 217);
            s_lyric_next = musicLabel(root, "", &lv_font_Inter_18pt_Regular_20, 340, 320, 300, 199);

            s_duration_label = musicLabel(root, "00:00", &lv_font_Inter_18pt_Regular_20,
                                          141, 166, 76, 166);
            s_elapsed_label = musicLabel(root, "00:00", &lv_font_Inter_18pt_Regular_20,
                                         139, 491, 76, 217);

            createSpectrum(root);
            createControls(root);
            createVolume(root);
            createQueueCard(root);
            updateQueueCount();
            for (std::uint16_t &level : s_spectrum_levels)
                level = 0U;
            s_timer = lv_timer_create(musicTimer, kUiTimerPeriodMs, nullptr);
            updateLyricLabels(0U);

        }

        void musicPageDestroy(Page *)
        {
            /* All LVGL objects belong to the page root and are released by the
             * page manager. Clear cached handles before the next page enters. */
            music_audio_cancel_metadata();
            releaseCover();
            s_play_icon = nullptr;
            s_order_icon = nullptr;
            s_volume_arc = nullptr;
            s_volume_label = nullptr;
            s_title_label = nullptr;
            s_artist_label = nullptr;
            s_elapsed_label = nullptr;
            s_duration_label = nullptr;
            s_queue_overlay = nullptr;
            s_queue_list = nullptr;
            s_queue_count = nullptr;
            if (s_timer != nullptr)
                lv_timer_del(s_timer);
            s_timer = nullptr;
            s_progress_arc = nullptr;
            s_cover_image = nullptr;
            s_cover_fallback = nullptr;
            s_progress_dragging = false;
            s_spectrum = nullptr;
            s_lyric_previous = nullptr;
            s_lyric_current = nullptr;
            s_lyric_next = nullptr;
            s_playing = false;
            s_finished_handled = false;
        }

        void musicPageEnter(Page *)
        {
            (void)music_audio_enter();
            if (s_volume_arc != nullptr)
                music_audio_set_volume_percent(lv_arc_get_value(s_volume_arc));
            setPlayIcon(music_audio_state() == MUSIC_AUDIO_STATE_PLAYING);
        }

        void musicPageLeave(Page *)
        {
            music_audio_stop();
            (void)music_audio_leave();
            (void)ui_page_destroy(PAGE_MUSIC);
        }

        void registerMusicPage()
        {
            Page page{};
            page.id = PAGE_MUSIC;
            page.name = "music";
            page.on_create = musicPageCreate;
            page.on_enter = musicPageEnter;
            page.on_destroy = musicPageDestroy;
            page.on_leave = musicPageLeave;
            page.on_gesture = page_ui_back_gesture;
            (void)ui_page_register(&page);
        }
    } // namespace
} // namespace factory::ui

extern "C" void music_page_register(void)
{
    factory::ui::registerMusicPage();
}
