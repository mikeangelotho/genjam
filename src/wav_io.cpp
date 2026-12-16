#include "wav_io.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace genjam {
namespace {

constexpr double kPi = 3.14159265358979323846;

uint16_t read_u16_le(const uint8_t * p) noexcept {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t read_u32_le(const uint8_t * p) noexcept {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

void write_u16_le(uint8_t * p, uint16_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void write_u32_le(uint8_t * p, uint32_t v) noexcept {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

constexpr std::array<uint8_t, 16> kGuidPcm = {
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
    0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71
};

constexpr std::array<uint8_t, 16> kGuidIeeeFloat = {
    0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
    0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71
};

}  // namespace

WavData read_wav_from_memory(const uint8_t * data,
                             size_t size,
                             const std::string & source_label) {
    const std::string label = source_label.empty() ? std::string("<memory>") : source_label;
    if (data == nullptr || size < 12 ||
        std::memcmp(data, "RIFF", 4) != 0 ||
        std::memcmp(data + 8, "WAVE", 4) != 0) {
        throw std::runtime_error("Invalid RIFF/WAVE header in: " + label);
    }

    bool have_fmt = false;
    bool have_data = false;
    uint16_t format_tag = 0;
    uint16_t channels = 0;
    uint32_t sample_rate = 0;
    uint16_t block_align = 0;
    uint16_t bits_per_sample = 0;

    size_t data_offset = 0;
    size_t data_size = 0;

    size_t pos = 12;
    while (pos + 8 <= size) {
        const uint8_t * chunk_hdr = data + pos;
        const uint32_t chunk_size = read_u32_le(chunk_hdr + 4);
        pos += 8;
        const size_t remaining = size - pos;

        if (std::memcmp(chunk_hdr, "fmt ", 4) == 0) {
            if (chunk_size < 16) {
                throw std::runtime_error("Truncated WAV fmt chunk in: " + label);
            }
            if (chunk_size > remaining) {
                throw std::runtime_error("Unexpected EOF in WAV fmt chunk: " + label);
            }
            const uint8_t * fmt = data + pos;
            format_tag = read_u16_le(fmt + 0);
            channels = read_u16_le(fmt + 2);
            sample_rate = read_u32_le(fmt + 4);
            block_align = read_u16_le(fmt + 12);
            bits_per_sample = read_u16_le(fmt + 14);

            if (format_tag == 0xFFFEu) {
                if (chunk_size < 40) {
                    throw std::runtime_error("Truncated WAVE_FORMAT_EXTENSIBLE chunk in: " + label);
                }
                if (std::memcmp(fmt + 24, kGuidPcm.data(), 16) == 0) {
                    format_tag = 1;
                } else if (std::memcmp(fmt + 24, kGuidIeeeFloat.data(), 16) == 0) {
                    format_tag = 3;
                } else {
                    throw std::runtime_error("Unsupported WAVE_FORMAT_EXTENSIBLE subformat in: " + label);
                }
            }
            have_fmt = true;
            pos += chunk_size;
        } else if (std::memcmp(chunk_hdr, "data", 4) == 0) {
            data_offset = pos;
            data_size = std::min<size_t>(chunk_size, remaining);
            have_data = true;
            pos += data_size;
        } else {
            pos += std::min<size_t>(chunk_size, remaining);
        }

        if ((chunk_size & 1u) != 0 && pos < size) {
            ++pos;
        }

        if (have_fmt && have_data) {
            break;
        }
    }

    if (!have_fmt || !have_data) {
        throw std::runtime_error("Missing fmt or data chunk in WAV: " + label);
    }
    if (channels == 0 || sample_rate == 0) {
        throw std::runtime_error("Invalid channels or sample rate in WAV: " + label);
    }

    const uint32_t bytes_per_sample = bits_per_sample / 8;
    if (bytes_per_sample == 0 || (bits_per_sample % 8) != 0) {
        throw std::runtime_error("Unsupported bit depth in WAV: " + std::to_string(bits_per_sample));
    }
    const uint32_t frame_bytes = block_align > 0 ? block_align : static_cast<uint32_t>(channels) * bytes_per_sample;
    if (frame_bytes < static_cast<uint32_t>(channels) * bytes_per_sample) {
        throw std::runtime_error("Invalid block_align in WAV: " + label);
    }

    const uint8_t * raw = data + data_offset;
    const size_t num_frames = data_size / frame_bytes;

    WavData out;
    out.sample_rate = static_cast<int>(sample_rate);
    out.channels = static_cast<int>(channels);
    out.samples.resize(num_frames * static_cast<size_t>(channels));

    if (format_tag == 1 && bits_per_sample == 16) {
        for (size_t f = 0; f < num_frames; ++f) {
            const uint8_t * frame_ptr = raw + f * frame_bytes;
            for (uint16_t c = 0; c < channels; ++c) {
                const uint8_t * s = frame_ptr + c * 2;
                const int16_t v = static_cast<int16_t>(read_u16_le(s));
                out.samples[f * channels + c] = static_cast<float>(v) / 32768.0f;
            }
        }
    } else if (format_tag == 1 && bits_per_sample == 24) {
        for (size_t f = 0; f < num_frames; ++f) {
            const uint8_t * frame_ptr = raw + f * frame_bytes;
            for (uint16_t c = 0; c < channels; ++c) {
                const uint8_t * s = frame_ptr + c * 3;
                int32_t v = static_cast<int32_t>(s[0]) |
                            (static_cast<int32_t>(s[1]) << 8) |
                            (static_cast<int32_t>(s[2]) << 16);
                if (v & 0x800000) {
                    v |= ~0xFFFFFF;
                }
                out.samples[f * channels + c] = static_cast<float>(v) / 8388608.0f;
            }
        }
    } else if (format_tag == 1 && bits_per_sample == 32) {
        for (size_t f = 0; f < num_frames; ++f) {
            const uint8_t * frame_ptr = raw + f * frame_bytes;
            for (uint16_t c = 0; c < channels; ++c) {
                const uint8_t * s = frame_ptr + c * 4;
                const int32_t v = static_cast<int32_t>(read_u32_le(s));
                out.samples[f * channels + c] = static_cast<float>(static_cast<double>(v) / 2147483648.0);
            }
        }
    } else if (format_tag == 3 && bits_per_sample == 32) {
        for (size_t f = 0; f < num_frames; ++f) {
            const uint8_t * frame_ptr = raw + f * frame_bytes;
            for (uint16_t c = 0; c < channels; ++c) {
                float v = 0.0f;
                std::memcpy(&v, frame_ptr + c * 4, sizeof(float));
                out.samples[f * channels + c] = std::isfinite(v) ? v : 0.0f;
            }
        }
    } else {
        throw std::runtime_error(
            "Unsupported WAV format (tag=" + std::to_string(format_tag) +
            ", bits=" + std::to_string(bits_per_sample) + ") in: " + label);
    }

    return out;
}

WavData read_wav(const std::filesystem::path & path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        throw std::runtime_error("Cannot open WAV file: " + path.string());
    }
    const std::streamoff end_pos = file.tellg();
    if (end_pos < 0) {
        throw std::runtime_error("Cannot determine size of WAV file: " + path.string());
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(end_pos));
    file.seekg(0, std::ios::beg);
    if (!bytes.empty()) {
        file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        const auto got = static_cast<size_t>(file.gcount());
        bytes.resize(got);
    }
    return read_wav_from_memory(bytes.data(), bytes.size(), path.string());
}

std::vector<float> resample_stereo_hann_sinc(const std::vector<float> & stereo_in,
                                             int in_rate,
                                             int out_rate,
                                             int zero_crossings) {
    if (in_rate <= 0 || out_rate <= 0) {
        throw std::runtime_error("Resampler requires positive sample rates");
    }
    if (stereo_in.size() % 2 != 0) {
        throw std::runtime_error("Resampler requires interleaved stereo samples");
    }
    if (stereo_in.empty() || in_rate == out_rate) {
        return stereo_in;
    }

    const size_t in_frames = stereo_in.size() / 2;
    const double ratio = static_cast<double>(out_rate) / static_cast<double>(in_rate);
    const size_t out_frames = std::max<size_t>(
        1, static_cast<size_t>(std::llround(static_cast<double>(in_frames) * ratio)));

    const double fc = std::min(1.0, ratio);
    const int half_width = std::max(4, static_cast<int>(std::ceil(static_cast<double>(zero_crossings) / fc)));
    const double inv_half_width = 1.0 / static_cast<double>(half_width);

    std::vector<float> out(out_frames * 2, 0.0f);

    for (size_t n = 0; n < out_frames; ++n) {
        const double src_pos = static_cast<double>(n) / ratio;
        const int64_t center = static_cast<int64_t>(std::floor(src_pos));
        const int64_t k_start = std::max<int64_t>(0, center - half_width);
        const int64_t k_end = std::min<int64_t>(static_cast<int64_t>(in_frames) - 1, center + half_width);

        double sum_l = 0.0;
        double sum_r = 0.0;
        double weight_sum = 0.0;

        for (int64_t k = k_start; k <= k_end; ++k) {
            const double d = src_pos - static_cast<double>(k);
            const double abs_d = std::abs(d);
            if (abs_d >= static_cast<double>(half_width)) {
                continue;
            }
            const double u = d * fc;
            const double sinc = (std::abs(u) < 1e-12)
                                    ? 1.0
                                    : std::sin(kPi * u) / (kPi * u);
            const double hann = 0.5 * (1.0 + std::cos(kPi * d * inv_half_width));
            const double w = fc * sinc * hann;

            const size_t idx = static_cast<size_t>(k) * 2;
            sum_l += w * static_cast<double>(stereo_in[idx]);
            sum_r += w * static_cast<double>(stereo_in[idx + 1]);
            weight_sum += w;
        }

        if (weight_sum > 1e-12) {
            out[n * 2] = static_cast<float>(sum_l / weight_sum);
            out[n * 2 + 1] = static_cast<float>(sum_r / weight_sum);
        }
    }

    return out;
}

WavData read_wav_as_48k_stereo(const std::filesystem::path & path) {
    WavData raw = read_wav(path);
    const size_t frames = raw.num_frames();

    std::vector<float> stereo(frames * 2, 0.0f);
    if (raw.channels == 1) {
        for (size_t i = 0; i < frames; ++i) {
            stereo[2 * i] = raw.samples[i];
            stereo[2 * i + 1] = raw.samples[i];
        }
    } else if (raw.channels == 2) {
        stereo = std::move(raw.samples);
    } else {
        for (size_t i = 0; i < frames; ++i) {
            stereo[2 * i] = raw.samples[i * static_cast<size_t>(raw.channels)];
            stereo[2 * i + 1] = raw.samples[i * static_cast<size_t>(raw.channels) + 1];
        }
    }

    if (raw.sample_rate != 48000) {
        stereo = resample_stereo_hann_sinc(stereo, raw.sample_rate, 48000);
    }

    WavData out;
    out.sample_rate = 48000;
    out.channels = 2;
    out.samples = std::move(stereo);
    return out;
}

StreamingWavWriter::~StreamingWavWriter() {
    try {
        close();
    } catch (...) {
    }
}

void StreamingWavWriter::open(const std::filesystem::path & path, int sample_rate, int channels) {
    close();
    if (sample_rate <= 0 || (channels != 1 && channels != 2)) {
        throw std::runtime_error("StreamingWavWriter requires positive sample_rate and 1 or 2 channels");
    }

    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }

    file_.open(path, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
    if (!file_) {
        throw std::runtime_error("Cannot open output WAV for writing: " + path.string());
    }

    path_ = path;
    sample_rate_ = sample_rate;
    channels_ = channels;
    data_bytes_written_ = 0;
    frames_written_ = 0;
    scratch_.resize(4096);

    uint8_t header[44] = {};
    std::memcpy(header + 0, "RIFF", 4);
    write_u32_le(header + 4, 36);
    std::memcpy(header + 8, "WAVE", 4);
    std::memcpy(header + 12, "fmt ", 4);
    write_u32_le(header + 16, 16);
    write_u16_le(header + 20, 1);
    write_u16_le(header + 22, static_cast<uint16_t>(channels_));
    write_u32_le(header + 24, static_cast<uint32_t>(sample_rate_));
    const uint16_t block_align = static_cast<uint16_t>(channels_ * 2);
    const uint32_t byte_rate = static_cast<uint32_t>(sample_rate_) * block_align;
    write_u32_le(header + 28, byte_rate);
    write_u16_le(header + 32, block_align);
    write_u16_le(header + 34, 16);
    std::memcpy(header + 36, "data", 4);
    write_u32_le(header + 40, 0);

    file_.write(reinterpret_cast<const char *>(header), sizeof(header));
    if (!file_) {
        file_.close();
        throw std::runtime_error("Failed to write WAV header: " + path.string());
    }
}

void StreamingWavWriter::write_frames(const float * interleaved_samples, size_t num_frames) {
    if (!file_.is_open() || num_frames == 0 || interleaved_samples == nullptr) {
        return;
    }

    const size_t total_samples = num_frames * static_cast<size_t>(channels_);
    size_t offset = 0;
    while (offset < total_samples) {
        const size_t chunk = std::min(scratch_.size(), total_samples - offset);
        for (size_t i = 0; i < chunk; ++i) {
            float v = interleaved_samples[offset + i];
            if (!std::isfinite(v)) {
                v = 0.0f;
            }
            v = std::clamp(v, -1.0f, 1.0f);
            const long scaled = std::lrint(v * 32767.0f);
            scratch_[i] = static_cast<int16_t>(std::clamp<long>(scaled, -32768L, 32767L));
        }
        const size_t bytes = chunk * sizeof(int16_t);
        file_.write(reinterpret_cast<const char *>(scratch_.data()), static_cast<std::streamsize>(bytes));
        if (!file_) {
            throw std::runtime_error("Failed writing WAV PCM data to: " + path_.string());
        }
        data_bytes_written_ += bytes;
        offset += chunk;
    }
    frames_written_ += num_frames;
}

void StreamingWavWriter::patch_sizes() {
    if (!file_.is_open()) {
        return;
    }
    const uint64_t max_data_bytes = static_cast<uint64_t>(std::numeric_limits<uint32_t>::max()) - 36ULL;
    const uint32_t data_chunk_size = static_cast<uint32_t>(std::min(data_bytes_written_, max_data_bytes));
    const uint32_t riff_chunk_size = 36u + data_chunk_size;

    uint8_t riff_buf[4] = {};
    uint8_t data_buf[4] = {};
    write_u32_le(riff_buf, riff_chunk_size);
    write_u32_le(data_buf, data_chunk_size);

    file_.flush();
    file_.seekp(4, std::ios::beg);
    file_.write(reinterpret_cast<const char *>(riff_buf), 4);
    file_.seekp(40, std::ios::beg);
    file_.write(reinterpret_cast<const char *>(data_buf), 4);
    file_.seekp(0, std::ios::end);
    file_.flush();
}

void StreamingWavWriter::flush_header() {
    patch_sizes();
}

void StreamingWavWriter::close() {
    if (!file_.is_open()) {
        return;
    }
    patch_sizes();
    file_.close();
}

void write_wav_16bit(const std::filesystem::path & path,
                     const std::vector<float> & interleaved_samples,
                     int sample_rate,
                     int channels) {
    if (channels <= 0 || interleaved_samples.size() % static_cast<size_t>(channels) != 0) {
        throw std::runtime_error("write_wav_16bit: invalid sample count for channels");
    }
    StreamingWavWriter writer;
    writer.open(path, sample_rate, channels);
    writer.write_frames(interleaved_samples.data(), interleaved_samples.size() / static_cast<size_t>(channels));
    writer.close();
}

}  // namespace genjam
