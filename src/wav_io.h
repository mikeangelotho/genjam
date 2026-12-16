#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace genjam {

struct WavData {
    int sample_rate = 0;
    int channels = 0;
    std::vector<float> samples;  // interleaved float32 in [-1.0, 1.0]

    [[nodiscard]] size_t num_frames() const noexcept {
        return channels > 0 ? samples.size() / static_cast<size_t>(channels) : 0;
    }
};

WavData read_wav_from_memory(const uint8_t * data,
                             size_t size,
                             const std::string & source_label = "<memory>");

WavData read_wav(const std::filesystem::path & path);

std::vector<float> resample_stereo_hann_sinc(const std::vector<float> & stereo_in,
                                             int in_rate,
                                             int out_rate,
                                             int zero_crossings = 32);

WavData read_wav_as_48k_stereo(const std::filesystem::path & path);

class StreamingWavWriter {
public:
    StreamingWavWriter() = default;
    ~StreamingWavWriter();

    StreamingWavWriter(const StreamingWavWriter &) = delete;
    StreamingWavWriter & operator=(const StreamingWavWriter &) = delete;

    void open(const std::filesystem::path & path, int sample_rate = 48000, int channels = 2);
    void write_frames(const float * interleaved_samples, size_t num_frames);
    void flush_header();
    void close();

    [[nodiscard]] bool is_open() const noexcept { return file_.is_open(); }
    [[nodiscard]] uint64_t frames_written() const noexcept { return frames_written_; }
    [[nodiscard]] const std::filesystem::path & path() const noexcept { return path_; }

private:
    void patch_sizes();

    std::filesystem::path path_;
    std::fstream file_;
    int sample_rate_ = 48000;
    int channels_ = 2;
    uint64_t data_bytes_written_ = 0;
    uint64_t frames_written_ = 0;
    std::vector<int16_t> scratch_;
};

void write_wav_16bit(const std::filesystem::path & path,
                     const std::vector<float> & interleaved_samples,
                     int sample_rate,
                     int channels);

}  // namespace genjam
