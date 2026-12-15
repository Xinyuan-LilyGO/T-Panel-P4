#include "music_file.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <limits>

namespace bsp::T_PANEL_P4_BSP_NAMESPACE
{
    constexpr std::size_t kMaxId3Bytes = 1024U * 1024U;
    namespace
    {

        std::uint32_t read_be32(const std::uint8_t *data) noexcept
        {
            return (static_cast<std::uint32_t>(data[0]) << 24U) |
                   (static_cast<std::uint32_t>(data[1]) << 16U) |
                   (static_cast<std::uint32_t>(data[2]) << 8U) |
                   static_cast<std::uint32_t>(data[3]);
        }

        std::uint16_t read_le16(const std::uint8_t *data) noexcept
        {
            return static_cast<std::uint16_t>(data[0] | data[1] << 8U);
        }

        std::uint32_t read_le32(const std::uint8_t *data) noexcept
        {
            return static_cast<std::uint32_t>(data[0]) |
                   (static_cast<std::uint32_t>(data[1]) << 8U) |
                   (static_cast<std::uint32_t>(data[2]) << 16U) |
                   (static_cast<std::uint32_t>(data[3]) << 24U);
        }

        std::uint32_t read_syncsafe32(const std::uint8_t *data) noexcept
        {
            return (static_cast<std::uint32_t>(data[0] & 0x7FU) << 21U) |
                   (static_cast<std::uint32_t>(data[1] & 0x7FU) << 14U) |
                   (static_cast<std::uint32_t>(data[2] & 0x7FU) << 7U) |
                   static_cast<std::uint32_t>(data[3] & 0x7FU);
        }

        std::string lower_extension(const char *path)
        {
            if (path == nullptr)
                return {};
            const char *extension = std::strrchr(path, '.');
            if (extension == nullptr)
                return {};
            std::string result(extension);
            std::transform(result.begin(), result.end(), result.begin(), [](unsigned char value)
                           { return static_cast<char>(std::tolower(value)); });
            return result;
        }

        MusicCodec codec_from_extension(const std::string &extension) noexcept
        {
            if (extension == ".mp3")
                return MusicCodec::mp3;
            if (extension == ".wav")
                return MusicCodec::wav;
            if (extension == ".aac")
                return MusicCodec::aac;
            if (extension == ".flac")
                return MusicCodec::flac;
            if (extension == ".m4a" || extension == ".mp4")
                return MusicCodec::m4a;
            if (extension == ".opus" || extension == ".ogg")
                return MusicCodec::opus;
            if (extension == ".ts")
                return MusicCodec::ts;
            return MusicCodec::unknown;
        }

        esp_err_t probe_mp3(FILE *file, std::uint64_t file_size, MusicProbe &probe)
        {
            // probe_file() has already consumed the magic bytes. ID3 offsets
            // are relative to the start of the file, including large cover tags.
            if (std::fseek(file, 0, SEEK_SET) != 0)
                return ESP_FAIL;
            std::uint8_t header[10]{};
            std::uint64_t offset = 0;
            if (file_size >= sizeof(header) &&
                std::fread(header, 1, sizeof(header), file) == sizeof(header) &&
                std::memcmp(header, "ID3", 3) == 0 && header[3] >= 3 && header[3] <= 4)
            {
                const std::uint64_t tag_size = read_syncsafe32(header + 6U);
                offset = 10U + tag_size + ((header[5] & 0x10U) != 0U ? 10U : 0U);
                probe.has_id3 = true;
            }

            if (offset + 4U > file_size ||
                std::fseek(file, static_cast<long>(offset), SEEK_SET) != 0)
                return ESP_ERR_INVALID_SIZE;

            constexpr std::uint32_t kMaxScanBytes = 256U * 1024U;
            const std::uint64_t scan_end =
                std::min<std::uint64_t>(file_size - 4U, offset + kMaxScanBytes);
            /* Read the scan window in blocks. The previous implementation
             * performed one fseek/fread pair for every byte, which made
             * playlist creation very slow on an SD card. */
            auto parse_frame = [&](const std::uint8_t *frame, std::uint64_t position) -> bool
            {
                const std::uint32_t value = read_be32(frame);
                if ((value & 0xFFE00000U) != 0xFFE00000U)
                    return false;
                const std::uint32_t version = (value >> 19U) & 0x3U;
                const std::uint32_t layer = (value >> 17U) & 0x3U;
                const std::uint32_t bitrate_index = (value >> 12U) & 0xFU;
                const std::uint32_t sample_index = (value >> 10U) & 0x3U;
                if (version == 1U || layer != 1U || bitrate_index == 0U || bitrate_index == 15U ||
                    sample_index >= 3U)
                    return false;

                constexpr int kMpeg1Bitrates[] = {32,  40,  48,  56,  64,  80,  96,
                                                  112, 128, 160, 192, 224, 256, 320};
                constexpr int kMpeg2Bitrates[] = {8,  16, 24, 32,  40,  48,  56,
                                                  64, 80, 96, 112, 128, 144, 160};
                constexpr int kMpeg1Rates[] = {44100, 48000, 32000};

                constexpr int kMpeg2Rates[] = {22050, 24000, 16000};
                constexpr int kMpeg25Rates[] = {11025, 12000, 8000};
                const bool mpeg1 = version == 3U;
                const int *bitrates = mpeg1 ? kMpeg1Bitrates : kMpeg2Bitrates;
                const int *rates =
                    version == 2U ? kMpeg2Rates : (version == 0U ? kMpeg25Rates : kMpeg1Rates);
                const int bitrate = bitrates[bitrate_index - 1U] * 1000;
                const int sample_rate = rates[sample_index];
                const std::uint8_t channels = ((value >> 6U) & 0x3U) == 3U ? 1U : 2U;
                probe.format.codec = MusicCodec::mp3;
                probe.format.sample_rate_hz = sample_rate;
                probe.format.bitrate_bps = bitrate;
                probe.format.channels = channels;
                probe.format.bits_per_sample = 16U;
                const std::uint64_t audio_bytes = file_size - position;
                probe.duration_ms = static_cast<std::uint32_t>(std::min<std::uint64_t>(
                    audio_bytes * 8000ULL / static_cast<std::uint64_t>(bitrate),
                    std::numeric_limits<std::uint32_t>::max()));
                return true;
            };

            constexpr std::size_t kScanBufferSize = 4096U;
            std::uint8_t scan_buffer[kScanBufferSize + 3U]{};
            std::size_t carry = 0U;
            std::uint64_t buffer_position = offset;
            const std::uint64_t scan_limit = scan_end + 4U;
            while (buffer_position + carry < scan_limit)
            {
                const std::size_t capacity = sizeof(scan_buffer) - carry;
                const std::uint64_t remaining = scan_limit - (buffer_position + carry);
                const std::size_t request =
                    static_cast<std::size_t>(std::min<std::uint64_t>(capacity, remaining));
                const std::size_t read = std::fread(scan_buffer + carry, 1, request, file);
                if (read == 0U)
                    break;
                const std::size_t available = carry + read;
                for (std::size_t index = 0U; index + 4U <= available; ++index)
                {
                    const std::uint64_t position = buffer_position + index;
                    if (position > scan_end)
                        break;
                    if (parse_frame(scan_buffer + index, position))
                        return ESP_OK;
                }
                carry = available < 3U ? available : 3U;
                if (carry > 0U)
                    std::memmove(scan_buffer, scan_buffer + available - carry, carry);
                buffer_position += available - carry;
            }
            return ESP_ERR_NOT_SUPPORTED;
        }

        esp_err_t probe_wav(FILE *file, std::uint64_t file_size, MusicProbe &probe)
        {
            std::uint8_t header[12]{};
            if (file_size < sizeof(header) || std::fseek(file, 0, SEEK_SET) != 0 ||
                std::fread(header, 1, sizeof(header), file) != sizeof(header) ||
                std::memcmp(header, "RIFF", 4) != 0 || std::memcmp(header + 8U, "WAVE", 4) != 0)
                return ESP_ERR_NOT_SUPPORTED;

            bool found_format = false;
            bool found_data = false;
            std::uint32_t sample_rate = 0;
            std::uint16_t channels = 0;
            std::uint16_t bits = 0;
            std::uint32_t data_size = 0;
            std::uint64_t offset = 12U;
            while (offset + 8U <= file_size)
            {
                std::uint8_t chunk[8]{};
                if (std::fseek(file, static_cast<long>(offset), SEEK_SET) != 0 ||
                    std::fread(chunk, 1, sizeof(chunk), file) != sizeof(chunk))
                    return ESP_ERR_INVALID_SIZE;
                const std::uint32_t size = read_le32(chunk + 4U);
                const std::uint64_t payload = offset + 8U;
                if (payload + size > file_size)
                    return ESP_ERR_INVALID_SIZE;
                if (std::memcmp(chunk, "fmt ", 4) == 0 && size >= 16U)
                {
                    std::uint8_t format[16]{};
                    if (std::fseek(file, static_cast<long>(payload), SEEK_SET) != 0 ||
                        std::fread(format, 1, sizeof(format), file) != sizeof(format))
                        return ESP_ERR_INVALID_SIZE;
                    if (read_le16(format) != 1U && read_le16(format) != 3U)
                        return ESP_ERR_NOT_SUPPORTED;
                    channels = read_le16(format + 2U);
                    sample_rate = read_le32(format + 4U);
                    bits = read_le16(format + 14U);
                    found_format = channels != 0U && sample_rate != 0U && bits != 0U;
                }
                else if (std::memcmp(chunk, "data", 4) == 0 && !found_data)
                {
                    data_size = size;
                    found_data = true;
                }
                offset = payload + size + (size & 1U);
            }
            if (!found_format || !found_data)
                return ESP_ERR_NOT_SUPPORTED;
            const std::uint64_t byte_rate =
                static_cast<std::uint64_t>(sample_rate) * channels * bits / 8U;
            if (byte_rate == 0U)
                return ESP_ERR_INVALID_SIZE;
            probe.format.codec = MusicCodec::wav;
            probe.format.sample_rate_hz = static_cast<std::int32_t>(sample_rate);
            probe.format.bitrate_bps = static_cast<std::int32_t>(byte_rate * 8U);
            probe.format.channels = static_cast<std::uint8_t>(channels);
            probe.format.bits_per_sample = static_cast<std::uint8_t>(bits);
            probe.duration_ms = static_cast<std::uint32_t>(
                std::min<std::uint64_t>(static_cast<std::uint64_t>(data_size) * 1000ULL / byte_rate,
                                        std::numeric_limits<std::uint32_t>::max()));
            return ESP_OK;
        }

        esp_err_t probe_flac(FILE *file, std::uint64_t file_size, MusicProbe &probe)
        {
            std::uint8_t stream_info[42]{};
            if (file_size < sizeof(stream_info) || std::fseek(file, 0, SEEK_SET) != 0 ||
                std::fread(stream_info, 1, sizeof(stream_info), file) != sizeof(stream_info) ||
                std::memcmp(stream_info, "fLaC", 4) != 0 ||

                (stream_info[4] & 0x7FU) != 0U ||
                ((static_cast<std::uint32_t>(stream_info[5]) << 16U) |
                 (static_cast<std::uint32_t>(stream_info[6]) << 8U) | stream_info[7]) < 34U)
                return ESP_ERR_NOT_SUPPORTED;
            const std::uint32_t sample_rate = (static_cast<std::uint32_t>(stream_info[18]) << 12U) |
                                              (static_cast<std::uint32_t>(stream_info[19]) << 4U) |
                                              (stream_info[20] >> 4U);
            const std::uint8_t channels =
                static_cast<std::uint8_t>(((stream_info[20] >> 1U) & 0x7U) + 1U);
            const std::uint8_t bits = static_cast<std::uint8_t>(
                (((stream_info[20] & 0x1U) << 4U) | (stream_info[21] >> 4U)) + 1U);
            const std::uint64_t samples =
                (static_cast<std::uint64_t>(stream_info[21] & 0x0FU) << 32U) |
                (static_cast<std::uint64_t>(stream_info[22]) << 24U) |
                (static_cast<std::uint64_t>(stream_info[23]) << 16U) |
                (static_cast<std::uint64_t>(stream_info[24]) << 8U) | stream_info[25];
            if (sample_rate == 0U || samples == 0U)
                return ESP_ERR_NOT_SUPPORTED;
            probe.format.codec = MusicCodec::flac;
            probe.format.sample_rate_hz = static_cast<std::int32_t>(sample_rate);
            probe.format.channels = channels;
            probe.format.bits_per_sample = bits;
            probe.format.bitrate_bps = static_cast<std::int32_t>(
                static_cast<std::uint64_t>(file_size) * 8ULL * sample_rate / samples);
            probe.duration_ms = static_cast<std::uint32_t>(std::min<std::uint64_t>(
                samples * 1000ULL / sample_rate, std::numeric_limits<std::uint32_t>::max()));
            return ESP_OK;
        }

        esp_err_t probe_aac(FILE *file, std::uint64_t file_size, MusicProbe &probe)
        {
            std::uint8_t header[7]{};
            if (file_size < sizeof(header) || std::fseek(file, 0, SEEK_SET) != 0 ||
                std::fread(header, 1, sizeof(header), file) != sizeof(header) ||
                header[0] != 0xFFU || (header[1] & 0xF6U) != 0xF0U)
                return ESP_ERR_NOT_SUPPORTED;
            constexpr int kRates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000,
                                      22050, 16000, 12000, 11025, 8000,  7350};
            const std::uint32_t rate_index = (header[2] >> 2U) & 0x0FU;
            if (rate_index >= sizeof(kRates) / sizeof(kRates[0]))
                return ESP_ERR_NOT_SUPPORTED;
            const std::uint8_t channels =
                static_cast<std::uint8_t>(((header[2] & 0x1U) << 2U) | (header[3] >> 6U));
            if (channels == 0U)
                return ESP_ERR_NOT_SUPPORTED;
            probe.format.codec = MusicCodec::aac;
            probe.format.sample_rate_hz = kRates[rate_index];
            probe.format.channels = channels;
            probe.format.bits_per_sample = 16U;
            return ESP_OK;
        }

    } // namespace

    esp_err_t probe_file(const char *path, MusicProbe &probe)
    {
        probe = MusicProbe{};
        if (path == nullptr)
            return ESP_ERR_INVALID_ARG;
        FILE *file = std::fopen(path, "rb");
        if (file == nullptr)
            return ESP_ERR_NOT_FOUND;
        if (std::fseek(file, 0, SEEK_END) != 0)
        {
            std::fclose(file);
            return ESP_ERR_INVALID_SIZE;
        }
        const long size = std::ftell(file);
        const std::uint64_t file_size = size < 0 ? 0U : static_cast<std::uint64_t>(size);
        const std::string extension = lower_extension(path);
        std::uint8_t magic[4]{};
        std::fseek(file, 0, SEEK_SET);
        const std::size_t magic_size = std::fread(magic, 1, sizeof(magic), file);
        esp_err_t result = ESP_ERR_NOT_SUPPORTED;
        if (magic_size == sizeof(magic) && std::memcmp(magic, "RIFF", 4) == 0)
            result = probe_wav(file, file_size, probe);
        else if (magic_size == sizeof(magic) && std::memcmp(magic, "fLaC", 4) == 0)
            result = probe_flac(file, file_size, probe);
        else if (extension == ".mp3")
            result = probe_mp3(file, file_size, probe);
        else if (extension == ".aac")
            result = probe_aac(file, file_size, probe);
        else
            probe.format.codec = codec_from_extension(extension);
        std::fclose(file);
        return result == ESP_OK || probe.format.codec != MusicCodec::unknown ? ESP_OK : result;
    }

    namespace
    {
        void append_utf8(std::string &output, std::uint32_t codepoint)
        {
            if (codepoint <= 0x7FU)
                output.push_back(static_cast<char>(codepoint));
            else if (codepoint <= 0x7FFU)
            {
                output.push_back(static_cast<char>(0xC0U | (codepoint >> 6U)));
                output.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
            }
            else if (codepoint <= 0xFFFFU)
            {
                output.push_back(static_cast<char>(0xE0U | (codepoint >> 12U)));
                output.push_back(static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU)));
                output.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
            }
            else if (codepoint <= 0x10FFFFU)
            {
                output.push_back(static_cast<char>(0xF0U | (codepoint >> 18U)));
                output.push_back(static_cast<char>(0x80U | ((codepoint >> 12U) & 0x3FU)));
                output.push_back(static_cast<char>(0x80U | ((codepoint >> 6U) & 0x3FU)));
                output.push_back(static_cast<char>(0x80U | (codepoint & 0x3FU)));
            }
        }

        std::size_t skip_id3_string(const std::uint8_t *data, std::size_t size, std::size_t cursor,
                                    std::uint8_t encoding)
        {
            if (encoding == 1U || encoding == 2U)
            {
                while (cursor + 1U < size)
                {
                    if (data[cursor] == 0U && data[cursor + 1U] == 0U)
                        return cursor + 2U;
                    cursor += 2U;
                }
                return size;
            }
            while (cursor < size && data[cursor] != 0U)
                ++cursor;
            return cursor < size ? cursor + 1U : size;
        }

        std::string decode_id3_string(const std::uint8_t *data, std::size_t size,
                                      std::uint8_t encoding)
        {
            std::string output;
            if (data == nullptr || size == 0U)
                return output;
            if (encoding == 3U)
            {
                while (size > 0U && data[size - 1U] == 0U)
                    --size;
                output.assign(reinterpret_cast<const char *>(data), size);
                return output;
            }
            if (encoding == 0U)
            {
                for (std::size_t index = 0; index < size && data[index] != 0U; ++index)
                    append_utf8(output, data[index]);
                return output;
            }

            bool little_endian = false;
            std::size_t cursor = 0U;
            if (encoding == 1U && size >= 2U)
            {
                if (data[0] == 0xFFU && data[1] == 0xFEU)
                    little_endian = true;
                else if (data[0] != 0xFEU || data[1] != 0xFFU)
                    little_endian = true;
                else
                    little_endian = false;
                if ((data[0] == 0xFFU && data[1] == 0xFEU) ||
                    (data[0] == 0xFEU && data[1] == 0xFFU))
                    cursor = 2U;
            }
            while (cursor + 1U < size)
            {
                const std::uint16_t first =
                    little_endian
                        ? static_cast<std::uint16_t>(data[cursor] | data[cursor + 1U] << 8U)
                        : static_cast<std::uint16_t>(data[cursor] << 8U | data[cursor + 1U]);
                cursor += 2U;
                if (first == 0U)
                    break;
                std::uint32_t codepoint = first;
                if (first >= 0xD800U && first <= 0xDBFFU && cursor + 1U < size)
                {
                    const std::uint16_t second =
                        little_endian
                            ? static_cast<std::uint16_t>(data[cursor] | data[cursor + 1U] << 8U)
                            : static_cast<std::uint16_t>(data[cursor] << 8U | data[cursor + 1U]);
                    if (second >= 0xDC00U && second <= 0xDFFFU)
                    {
                        cursor += 2U;
                        codepoint = 0x10000U +
                                    ((static_cast<std::uint32_t>(first) - 0xD800U) << 10U) +
                                    (static_cast<std::uint32_t>(second) - 0xDC00U);
                    }
                }
                append_utf8(output, codepoint);
            }
            return output;
        }
    } // namespace

    esp_err_t read_id3_metadata(const char *path, std::vector<std::uint8_t> *cover,
                                std::string *lyrics)
    {
        if (path == nullptr || (cover == nullptr && lyrics == nullptr))
            return ESP_ERR_INVALID_ARG;
        FILE *file = std::fopen(path, "rb");
        if (file == nullptr)
            return ESP_ERR_NOT_FOUND;
        std::uint8_t header[10]{};
        if (std::fread(header, 1, sizeof(header), file) != sizeof(header) ||
            std::memcmp(header, "ID3", 3) != 0 || header[3] < 3 || header[3] > 4)
        {
            std::fclose(file);
            return ESP_ERR_NOT_FOUND;
        }
        const std::uint32_t total = (std::uint32_t(header[6] & 0x7f) << 21) |
                                    (std::uint32_t(header[7] & 0x7f) << 14) |
                                    (std::uint32_t(header[8] & 0x7f) << 7) | (header[9] & 0x7fU);
        if (total == 0U || total > kMaxId3Bytes)
        {
            std::fclose(file);
            return ESP_ERR_NOT_SUPPORTED;
        }
        std::vector<std::uint8_t> tag(total);
        const std::size_t read = std::fread(tag.data(), 1, tag.size(), file);

        std::fclose(file);
        if (read != tag.size())
            return ESP_ERR_INVALID_SIZE;

        bool found = false;
        std::size_t first_frame = 0U;
        if ((header[5] & 0x40U) != 0U && tag.size() >= 4U)
        {
            const std::uint32_t extended_size =
                header[3] == 4U ? read_syncsafe32(tag.data()) : read_be32(tag.data());
            first_frame = header[3] == 4U ? extended_size : 4U + extended_size;
            if (first_frame > tag.size())
                return ESP_ERR_INVALID_SIZE;
        }
        for (std::size_t offset = first_frame; offset + 10U <= tag.size();)
        {
            const std::uint32_t size =
                header[3] == 4
                    ? (std::uint32_t(tag[offset + 4] & 0x7f) << 21) |
                          (std::uint32_t(tag[offset + 5] & 0x7f) << 14) |
                          (std::uint32_t(tag[offset + 6] & 0x7f) << 7) | (tag[offset + 7] & 0x7f)
                    : (std::uint32_t(tag[offset + 4]) << 24) |
                          (std::uint32_t(tag[offset + 5]) << 16) |
                          (std::uint32_t(tag[offset + 6]) << 8) | tag[offset + 7];
            if (size == 0U || offset + 10U + size > tag.size())
                break;
            const std::uint8_t *data = tag.data() + offset + 10U;
            if (cover != nullptr && std::memcmp(tag.data() + offset, "APIC", 4) == 0 && size > 4U)
            {
                const std::uint8_t encoding = data[0];
                std::size_t cursor = 1U;
                while (cursor < size && data[cursor] != 0U)
                    ++cursor;
                if (cursor < size)
                {
                    cursor += 1U;
                    if (cursor + 1U < size)
                    {
                        cursor += 1U;
                        cursor = skip_id3_string(data, size, cursor, encoding);
                        if (cursor < size)
                            cover->assign(data + cursor, data + size);
                    }
                }
                found = !cover->empty() || found;
            }
            else if (lyrics != nullptr && std::memcmp(tag.data() + offset, "USLT", 4) == 0 &&
                     size > 5U)
            {
                const std::uint8_t encoding = data[0];
                std::size_t cursor = skip_id3_string(data, size, 4U, encoding);
                if (cursor < size)
                {
                    *lyrics = decode_id3_string(data + cursor, size - cursor, encoding);
                    found = !lyrics->empty() || found;
                }
            }
            offset += 10U + size;
        }
        return found ? ESP_OK : ESP_ERR_NOT_FOUND;
    }

    esp_err_t Board::probeMusicFile(const char *path, MusicProbe &probe) const
    {
        return probe_file(path, probe);
    }

    esp_err_t Board::getMusicCover(const char *path, std::vector<std::uint8_t> &cover) const
    {
        cover.clear();
        return path == nullptr ? ESP_ERR_INVALID_ARG : read_id3_metadata(path, &cover, nullptr);
    }

    esp_err_t Board::getMusicLyrics(const char *path, std::string &lyrics) const
    {
        lyrics.clear();
        return path == nullptr ? ESP_ERR_INVALID_ARG : read_id3_metadata(path, nullptr, &lyrics);
    }

    esp_err_t Board::getMusicMetadata(const char *path, std::vector<std::uint8_t> &cover,
                                      std::string &lyrics) const
    {
        cover.clear();
        lyrics.clear();
        return path == nullptr ? ESP_ERR_INVALID_ARG : read_id3_metadata(path, &cover, &lyrics);
    }

} // namespace bsp::T_PANEL_P4_BSP_NAMESPACE
