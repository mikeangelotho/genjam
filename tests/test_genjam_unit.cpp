#include "demo_synth.h"
#include "dsp_analyzer.h"
#include "genjam_types.h"
#include "spsc_ring_buffer.h"
#include "wasapi_audio.h"
#include "wav_io.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;

int g_tests_passed = 0;
int g_tests_failed = 0;

void check_impl(bool cond, const char * expr, const char * file, int line) {
    if (!cond) {
        std::ostringstream oss;
        oss << "Assertion failed: " << expr << " at " << file << ":" << line;
        throw std::runtime_error(oss.str());
    }
}

#define CHECK(expr) check_impl((expr), #expr, __FILE__, __LINE__)

void run_test(const char * name, void (*fn)()) {
    try {
        fn();
        ++g_tests_passed;
        std::cout << "  [PASS] " << name << "\n";
    } catch (const std::exception & e) {
        ++g_tests_failed;
        std::cerr << "  [FAIL] " << name << " -> " << e.what() << "\n";
    }
}

void write_u16_le(std::vector<uint8_t> & buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void write_u32_le(std::vector<uint8_t> & buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

std::vector<uint8_t> build_raw_wav_bytes(uint16_t format_tag,
                                         uint16_t channels,
                                         uint32_t sample_rate,
                                         uint16_t bits_per_sample,
                                         const std::vector<uint8_t> & payload) {
    std::vector<uint8_t> bytes;
    const uint32_t data_size = static_cast<uint32_t>(payload.size());
    const uint32_t riff_size = 36u + data_size;
    const uint16_t block_align = static_cast<uint16_t>(channels * (bits_per_sample / 8));
    const uint32_t byte_rate = sample_rate * block_align;

    bytes.insert(bytes.end(), {'R', 'I', 'F', 'F'});
    write_u32_le(bytes, riff_size);
    bytes.insert(bytes.end(), {'W', 'A', 'V', 'E'});
    bytes.insert(bytes.end(), {'f', 'm', 't', ' '});
    write_u32_le(bytes, 16);
    write_u16_le(bytes, format_tag);
    write_u16_le(bytes, channels);
    write_u32_le(bytes, sample_rate);
    write_u32_le(bytes, byte_rate);
    write_u16_le(bytes, block_align);
    write_u16_le(bytes, bits_per_sample);
    bytes.insert(bytes.end(), {'d', 'a', 't', 'a'});
    write_u32_le(bytes, data_size);
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    return bytes;
}

void write_raw_wav(const std::filesystem::path & path,
                   uint16_t format_tag,
                   uint16_t channels,
                   uint32_t sample_rate,
                   uint16_t bits_per_sample,
                   const std::vector<uint8_t> & payload) {
    const std::vector<uint8_t> bytes =
        build_raw_wav_bytes(format_tag, channels, sample_rate, bits_per_sample, payload);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    CHECK(static_cast<bool>(f));
    f.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    CHECK(static_cast<bool>(f));
}

// ---------------------------------------------------------------------------
// 1. SpscRingBuffer tests
// ---------------------------------------------------------------------------
void test_ring_buffer_basic_and_wrap() {
    genjam::SpscRingBuffer rb(10);  // rounds up to power of 2 = 16 frames
    CHECK(rb.capacity() == 16);
    CHECK(rb.available_read() == 0);
    CHECK(rb.available_write() == 16);

    // Push 12 stereo frames
    std::vector<float> in(24);
    for (size_t i = 0; i < 12; ++i) {
        in[2 * i] = static_cast<float>(i + 1);
        in[2 * i + 1] = -static_cast<float>(i + 1);
    }
    CHECK(rb.push(in.data(), 12) == 12);
    CHECK(rb.available_read() == 12);
    CHECK(rb.available_write() == 4);

    // Overflow protection: try pushing 10 more when only 4 slots remain
    std::vector<float> extra(20, 99.0f);
    CHECK(rb.push(extra.data(), 10) == 4);
    CHECK(rb.available_read() == 16);
    CHECK(rb.available_write() == 0);
    CHECK(rb.push(extra.data(), 1) == 0);

    // Pop 10 frames (advances read cursor to 10)
    std::vector<float> out(20, 0.0f);
    CHECK(rb.pop(out.data(), 10) == 10);
    for (size_t i = 0; i < 10; ++i) {
        CHECK(out[2 * i] == static_cast<float>(i + 1));
        CHECK(out[2 * i + 1] == -static_cast<float>(i + 1));
    }
    CHECK(rb.available_read() == 6);
    CHECK(rb.available_write() == 10);

    // Push 8 frames wrapping across capacity boundary (write cursor 16 -> 24)
    std::vector<float> wrap_in(16);
    for (size_t i = 0; i < 8; ++i) {
        wrap_in[2 * i] = 100.0f + static_cast<float>(i);
        wrap_in[2 * i + 1] = -100.0f - static_cast<float>(i);
    }
    CHECK(rb.push(wrap_in.data(), 8) == 8);
    CHECK(rb.available_read() == 14);

    // Pop remaining 14 frames (partial read test: ask for 20, get 14)
    std::vector<float> all_out(40, 0.0f);
    CHECK(rb.pop(all_out.data(), 20) == 14);
    // Frames 0..1 are original 11..12
    CHECK(all_out[0] == 11.0f && all_out[1] == -11.0f);
    CHECK(all_out[2] == 12.0f && all_out[3] == -12.0f);
    // Frames 2..5 are extra 99.0f
    for (size_t i = 2; i < 6; ++i) {
        CHECK(all_out[2 * i] == 99.0f && all_out[2 * i + 1] == 99.0f);
    }
    // Frames 6..13 are wrap_in 100..107
    for (size_t i = 0; i < 8; ++i) {
        CHECK(all_out[2 * (6 + i)] == 100.0f + static_cast<float>(i));
        CHECK(all_out[2 * (6 + i) + 1] == -100.0f - static_cast<float>(i));
    }
    CHECK(rb.available_read() == 0);
    CHECK(rb.available_write() == 16);

    // Test discard and clear
    CHECK(rb.push(in.data(), 6) == 6);
    CHECK(rb.discard(4) == 4);
    CHECK(rb.available_read() == 2);
    rb.clear();
    CHECK(rb.available_read() == 0);
    CHECK(rb.available_write() == 16);
}

void test_ring_buffer_concurrent_integrity() {
    // 100,000 stereo frames = 200,000 float samples through a tiny 256-frame ring
    // to force hundreds of wrap-arounds and backpressure transitions under concurrency.
    constexpr size_t kTotalFrames = 100000;
    genjam::SpscRingBuffer rb(256);
    std::atomic<bool> failed{false};

    std::thread producer([&]() {
        const size_t chunk_sizes[] = {1, 7, 19, 64, 123, 211};
        std::vector<float> buf(512 * 2);
        size_t sent = 0;
        size_t step = 0;
        while (sent < kTotalFrames) {
            const size_t want = std::min(chunk_sizes[step % 6], kTotalFrames - sent);
            for (size_t i = 0; i < want; ++i) {
                const size_t idx = sent + i;
                buf[2 * i] = static_cast<float>(idx);
                buf[2 * i + 1] = -static_cast<float>(idx) - 0.5f;
            }
            size_t offset = 0;
            while (offset < want) {
                const size_t pushed = rb.push(buf.data() + offset * 2, want - offset);
                offset += pushed;
                if (pushed == 0) {
                    std::this_thread::yield();
                }
            }
            sent += want;
            ++step;
        }
    });

    std::thread consumer([&]() {
        const size_t chunk_sizes[] = {3, 13, 47, 96, 177};
        std::vector<float> buf(512 * 2);
        size_t received = 0;
        size_t step = 0;
        while (received < kTotalFrames) {
            const size_t want = std::min(chunk_sizes[step % 5], kTotalFrames - received);
            const size_t got = rb.pop(buf.data(), want);
            if (got == 0) {
                std::this_thread::yield();
                continue;
            }
            for (size_t i = 0; i < got; ++i) {
                const size_t idx = received + i;
                const float exp_l = static_cast<float>(idx);
                const float exp_r = -static_cast<float>(idx) - 0.5f;
                if (buf[2 * i] != exp_l || buf[2 * i + 1] != exp_r) {
                    failed.store(true, std::memory_order_relaxed);
                    return;
                }
            }
            received += got;
            ++step;
        }
    });

    producer.join();
    consumer.join();
    CHECK(!failed.load());
    CHECK(rb.available_read() == 0);
}

// ---------------------------------------------------------------------------
// 2. Controls encoding, operating mode / viz tap parsing, limiter & routing
// ---------------------------------------------------------------------------
void test_controls_and_style_math() {
    // Role string -> exact session.cpp integer IDs
    CHECK(genjam::parse_target_role("masked") == std::optional<int32_t>(-1));
    CHECK(genjam::parse_target_role("bass") == std::optional<int32_t>(0));
    CHECK(genjam::parse_target_role("drums") == std::optional<int32_t>(1));
    CHECK(genjam::parse_target_role("other") == std::optional<int32_t>(2));
    CHECK(genjam::parse_target_role("bass+drums") == std::optional<int32_t>(3));
    CHECK(genjam::parse_target_role("Bass+Drums") == std::optional<int32_t>(3));
    CHECK(genjam::parse_target_role("bass+other") == std::optional<int32_t>(4));
    CHECK(genjam::parse_target_role("drums+other") == std::optional<int32_t>(5));
    CHECK(genjam::parse_target_role("bass+drums+other") == std::optional<int32_t>(6));
    CHECK(!genjam::parse_target_role("guitar").has_value());
    CHECK(std::string(genjam::target_role_name(3)) == "bass+drums");
    CHECK(std::string(genjam::target_role_name(-1)) == "masked");

    // Default controls (matching session.cpp: 1.4, 0.6, 3.6)
    {
        genjam::ControlValues cv;
        cv.target_role = 3;
        cv.guidance_scale = 1.4f;
        cv.audio_guidance_scale = 0.6f;
        cv.role_guidance_scale = 3.6f;
        const auto enc = genjam::encode_mrt3_controls(cv);
        CHECK(enc[0] == 3);
        CHECK(enc[1] == 12);  // (1.4 + 1.0) / 0.2 = 12
        CHECK(enc[2] == 6);   // 0.6 / 0.1 = 6
        CHECK(enc[3] == 23);  // (3.6 + 1.0) / 0.2 = 23
    }

    // Lower bounds: (-1.0, 0.0, -1.0) -> (0, 0, 0)
    {
        genjam::ControlValues cv{-1, -1.0f, 0.0f, -1.0f};
        const auto enc = genjam::encode_mrt3_controls(cv);
        CHECK(enc == (std::array<int32_t, 4>{-1, 0, 0, 0}));
    }

    // Upper bounds: (4.0, 2.0, 4.0) -> (25, 20, 25)
    {
        genjam::ControlValues cv{6, 4.0f, 2.0f, 4.0f};
        const auto enc = genjam::encode_mrt3_controls(cv);
        CHECK(enc == (std::array<int32_t, 4>{6, 25, 20, 25}));
    }

    // Clamping out-of-range live values
    {
        genjam::ControlValues cv{99, -10.0f, 99.0f, 100.0f};
        const auto enc = genjam::encode_mrt3_controls(cv);
        CHECK(enc == (std::array<int32_t, 4>{6, 0, 20, 25}));
    }

    // Validation helper
    CHECK(genjam::validate_guidance_scales(1.4f, 0.6f, 3.6f));
    CHECK(genjam::validate_guidance_scales(-1.0f, 0.0f, -1.0f));
    CHECK(genjam::validate_guidance_scales(4.0f, 2.0f, 4.0f));
    CHECK(!genjam::validate_guidance_scales(-1.1f, 0.6f, 3.6f));
    CHECK(!genjam::validate_guidance_scales(1.4f, -0.1f, 3.6f));
    CHECK(!genjam::validate_guidance_scales(1.4f, 2.1f, 3.6f));
    CHECK(!genjam::validate_guidance_scales(1.4f, 0.6f, 4.1f));
    CHECK(!genjam::validate_guidance_scales(std::numeric_limits<float>::quiet_NaN(), 0.6f, 3.6f));

    // Style RVQ masking
    const std::array<int32_t, 12> raw = {10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120};
    const auto m0 = genjam::mask_style_codes(raw, 0);
    for (int i = 0; i < 12; ++i) CHECK(m0[static_cast<size_t>(i)] == -1);
    const auto m6 = genjam::mask_style_codes(raw, 6);
    for (int i = 0; i < 6; ++i) CHECK(m6[static_cast<size_t>(i)] == (i + 1) * 10);
    for (int i = 6; i < 12; ++i) CHECK(m6[static_cast<size_t>(i)] == -1);
    const auto m12 = genjam::mask_style_codes(raw, 12);
    CHECK(m12 == raw);
}

void test_operating_mode_and_viz_tap_parsing() {
    // OperatingMode parsing & predicates
    CHECK(genjam::parse_operating_mode("visualizer") == genjam::OperatingMode::VisualizerOnly);
    CHECK(genjam::parse_operating_mode("VIZ") == genjam::OperatingMode::VisualizerOnly);
    CHECK(genjam::parse_operating_mode("visualizer-only") == genjam::OperatingMode::VisualizerOnly);
    CHECK(genjam::parse_operating_mode("viz-only") == genjam::OperatingMode::VisualizerOnly);

    CHECK(genjam::parse_operating_mode("magenta") == genjam::OperatingMode::MagentaOnly);
    CHECK(genjam::parse_operating_mode("MRT3") == genjam::OperatingMode::MagentaOnly);
    CHECK(genjam::parse_operating_mode("magenta-only") == genjam::OperatingMode::MagentaOnly);
    CHECK(genjam::parse_operating_mode("band") == genjam::OperatingMode::MagentaOnly);

    CHECK(genjam::parse_operating_mode("both") == genjam::OperatingMode::Both);
    CHECK(genjam::parse_operating_mode("Full") == genjam::OperatingMode::Both);
    CHECK(genjam::parse_operating_mode("all") == genjam::OperatingMode::Both);
    CHECK(genjam::parse_operating_mode("rig") == genjam::OperatingMode::Both);
    CHECK(!genjam::parse_operating_mode("invalid-mode").has_value());

    CHECK(std::string(genjam::operating_mode_name(genjam::OperatingMode::VisualizerOnly)) == "visualizer");
    CHECK(std::string(genjam::operating_mode_name(genjam::OperatingMode::MagentaOnly)) == "magenta");
    CHECK(std::string(genjam::operating_mode_name(genjam::OperatingMode::Both)) == "both");

    CHECK(genjam::mode_uses_visualizer(genjam::OperatingMode::VisualizerOnly));
    CHECK(!genjam::mode_uses_magenta(genjam::OperatingMode::VisualizerOnly));
    CHECK(!genjam::mode_uses_visualizer(genjam::OperatingMode::MagentaOnly));
    CHECK(genjam::mode_uses_magenta(genjam::OperatingMode::MagentaOnly));
    CHECK(genjam::mode_uses_visualizer(genjam::OperatingMode::Both));
    CHECK(genjam::mode_uses_magenta(genjam::OperatingMode::Both));

    // VizTapSource parsing
    CHECK(genjam::parse_viz_tap_source("input") == genjam::VizTapSource::Input);
    CHECK(genjam::parse_viz_tap_source("Guitar") == genjam::VizTapSource::Input);
    CHECK(genjam::parse_viz_tap_source("dry") == genjam::VizTapSource::Input);
    CHECK(genjam::parse_viz_tap_source("band") == genjam::VizTapSource::Band);
    CHECK(genjam::parse_viz_tap_source("wet") == genjam::VizTapSource::Band);
    CHECK(genjam::parse_viz_tap_source("magenta") == genjam::VizTapSource::Band);
    CHECK(genjam::parse_viz_tap_source("mix") == genjam::VizTapSource::Mix);
    CHECK(genjam::parse_viz_tap_source("master") == genjam::VizTapSource::Mix);
    CHECK(genjam::parse_viz_tap_source("both") == genjam::VizTapSource::Mix);
    CHECK(!genjam::parse_viz_tap_source("aux").has_value());

    CHECK(std::string(genjam::viz_tap_source_name(genjam::VizTapSource::Input)) == "input");
    CHECK(std::string(genjam::viz_tap_source_name(genjam::VizTapSource::Band)) == "band");
    CHECK(std::string(genjam::viz_tap_source_name(genjam::VizTapSource::Mix)) == "mix");

    // InputChannelMode parsing
    CHECK(genjam::parse_input_channel_mode("stereo") == genjam::InputChannelMode::Stereo);
    CHECK(genjam::parse_input_channel_mode("left") == genjam::InputChannelMode::Left);
    CHECK(genjam::parse_input_channel_mode("ch1") == genjam::InputChannelMode::Left);
    CHECK(genjam::parse_input_channel_mode("right") == genjam::InputChannelMode::Right);
    CHECK(genjam::parse_input_channel_mode("mono") == genjam::InputChannelMode::Mix);
    CHECK(!genjam::parse_input_channel_mode("surround").has_value());
    CHECK(std::string(genjam::input_channel_mode_name(genjam::InputChannelMode::Mix)) == "mix");

    // Musical chord/key name formatting
    CHECK(std::string(genjam::note_name(0)) == "C");
    CHECK(std::string(genjam::note_name(9)) == "A");
    CHECK(std::string(genjam::note_name(-1)) == "---");
    CHECK(genjam::chord_or_key_name(-1) == "---");
    CHECK(genjam::chord_or_key_name(0) == "C maj");
    CHECK(genjam::chord_or_key_name(21) == "A min");
    CHECK(genjam::chord_or_key_name(23) == "B min");
}

void test_soft_limiter_and_routing() {
    // Linear region |x| <= 0.95
    CHECK(genjam::soft_limit(0.0f) == 0.0f);
    CHECK(genjam::soft_limit(0.5f) == 0.5f);
    CHECK(genjam::soft_limit(-0.95f) == -0.95f);
    CHECK(genjam::soft_limit(0.95f) == 0.95f);

    // Smooth saturation strictly bounded inside [-1, +1]
    const float y1 = genjam::soft_limit(1.0f);
    const float y2 = genjam::soft_limit(1.1f);
    const float y3 = genjam::soft_limit(2.0f);
    const float y4 = genjam::soft_limit(50.0f);
    CHECK(y1 > 0.95f && y1 < 1.0f);
    CHECK(y2 > y1 && y2 < 1.0f);
    CHECK(y3 >= y2 && y3 <= 1.0f);
    CHECK(y4 >= y3 && y4 <= 1.0f);

    // Odd symmetry
    CHECK(std::abs(genjam::soft_limit(-1.5f) + genjam::soft_limit(1.5f)) < 1e-6f);

    // Non-finite sanitization
    CHECK(genjam::soft_limit(std::numeric_limits<float>::quiet_NaN()) == 0.0f);
    CHECK(genjam::soft_limit(std::numeric_limits<float>::infinity()) == 0.0f);
    CHECK(genjam::soft_limit(-std::numeric_limits<float>::infinity()) == 0.0f);

    // Channel routing
    float ol = 0.0f, or_ = 0.0f;
    genjam::route_input_frame(0.4f, -0.2f, genjam::InputChannelMode::Stereo, 2.0f, ol, or_);
    CHECK(std::abs(ol - 0.8f) < 1e-6f && std::abs(or_ - (-0.4f)) < 1e-6f);

    genjam::route_input_frame(0.4f, -0.2f, genjam::InputChannelMode::Left, 1.5f, ol, or_);
    CHECK(std::abs(ol - 0.6f) < 1e-6f && std::abs(or_ - 0.6f) < 1e-6f);

    genjam::route_input_frame(0.4f, -0.2f, genjam::InputChannelMode::Right, 1.0f, ol, or_);
    CHECK(std::abs(ol - (-0.2f)) < 1e-6f && std::abs(or_ - (-0.2f)) < 1e-6f);

    genjam::route_input_frame(0.4f, -0.2f, genjam::InputChannelMode::Mix, 1.0f, ol, or_);
    CHECK(std::abs(ol - 0.1f) < 1e-6f && std::abs(or_ - 0.1f) < 1e-6f);

    // dBFS conversion
    CHECK(std::abs(genjam::linear_to_dbfs(1.0f)) < 1e-5f);
    CHECK(std::abs(genjam::linear_to_dbfs(0.5f) - (-6.0206f)) < 1e-3f);
    CHECK(genjam::linear_to_dbfs(0.0f) == -120.0f);
}

// ---------------------------------------------------------------------------
// 3. WAV I/O & 44.1 kHz -> 48 kHz Hann-sinc resampling tests
// ---------------------------------------------------------------------------
void test_wav_roundtrip_and_resampling() {
    const auto temp_dir = std::filesystem::temp_directory_path() / "genjam_unit_tests";
    std::filesystem::create_directories(temp_dir);

    // (A) Streaming 16-bit PCM 48 kHz stereo round-trip in multiple chunks
    const auto path_16 = temp_dir / "test_48k_16bit.wav";
    constexpr size_t kFrames48 = 9600;  // 200 ms
    std::vector<float> orig_48(kFrames48 * 2);
    for (size_t i = 0; i < kFrames48; ++i) {
        const double t = static_cast<double>(i) / 48000.0;
        orig_48[2 * i] = static_cast<float>(0.7 * std::sin(kTwoPi * 440.0 * t));
        orig_48[2 * i + 1] = static_cast<float>(0.5 * std::cos(kTwoPi * 660.0 * t));
    }

    {
        genjam::StreamingWavWriter writer;
        writer.open(path_16, 48000, 2);
        writer.write_frames(orig_48.data(), 1920);
        writer.write_frames(orig_48.data() + 1920 * 2, 3333);
        writer.write_frames(orig_48.data() + (1920 + 3333) * 2, kFrames48 - 1920 - 3333);
        CHECK(writer.frames_written() == kFrames48);
        writer.close();
    }

    const genjam::WavData read_16 = genjam::read_wav(path_16);
    CHECK(read_16.sample_rate == 48000);
    CHECK(read_16.channels == 2);
    CHECK(read_16.num_frames() == kFrames48);
    float max_err_16 = 0.0f;
    for (size_t i = 0; i < orig_48.size(); ++i) {
        max_err_16 = std::max(max_err_16, std::abs(read_16.samples[i] - orig_48[i]));
    }
    CHECK(max_err_16 < 1.5f / 32768.0f);

    // (B) 24-bit PCM WAV reader test
    const auto path_24 = temp_dir / "test_48k_24bit.wav";
    std::vector<uint8_t> pcm24;
    const float test_vals[] = {0.0f, 0.5f, -0.5f, 0.25f, -0.75f, 0.9f};
    for (float v : test_vals) {
        const int32_t s = static_cast<int32_t>(std::lrint(static_cast<double>(v) * 8388608.0));
        pcm24.push_back(static_cast<uint8_t>(s & 0xFF));
        pcm24.push_back(static_cast<uint8_t>((s >> 8) & 0xFF));
        pcm24.push_back(static_cast<uint8_t>((s >> 16) & 0xFF));
    }
    write_raw_wav(path_24, 1, 2, 48000, 24, pcm24);
    const genjam::WavData read_24 = genjam::read_wav(path_24);
    CHECK(read_24.sample_rate == 48000 && read_24.channels == 2 && read_24.num_frames() == 3);
    for (size_t i = 0; i < 6; ++i) {
        CHECK(std::abs(read_24.samples[i] - test_vals[i]) < 1e-6f);
    }

    // (C) 32-bit float mono WAV -> read_wav_as_48k_stereo expands to stereo
    const auto path_32f = temp_dir / "test_48k_32f_mono.wav";
    const float mono_vals[] = {0.1f, -0.25f, 0.75f, -0.8f};
    std::vector<uint8_t> f32_bytes(sizeof(mono_vals));
    std::memcpy(f32_bytes.data(), mono_vals, sizeof(mono_vals));
    write_raw_wav(path_32f, 3, 1, 48000, 32, f32_bytes);
    const genjam::WavData mono_to_st = genjam::read_wav_as_48k_stereo(path_32f);
    CHECK(mono_to_st.sample_rate == 48000 && mono_to_st.channels == 2 && mono_to_st.num_frames() == 4);
    for (size_t i = 0; i < 4; ++i) {
        CHECK(std::abs(mono_to_st.samples[2 * i] - mono_vals[i]) < 1e-6f);
        CHECK(std::abs(mono_to_st.samples[2 * i + 1] - mono_vals[i]) < 1e-6f);
    }

    // (D) 44.1 kHz -> 48 kHz Hann-windowed sinc resampling accuracy
    const auto path_441 = temp_dir / "test_44100_sine.wav";
    constexpr size_t kFrames441 = 44100;  // 1.0 second @ 44.1 kHz
    std::vector<float> sine_441(kFrames441 * 2);
    for (size_t i = 0; i < kFrames441; ++i) {
        const double t = static_cast<double>(i) / 44100.0;
        sine_441[2 * i] = static_cast<float>(0.8 * std::sin(kTwoPi * 440.0 * t));
        sine_441[2 * i + 1] = static_cast<float>(0.6 * std::sin(kTwoPi * 880.0 * t));
    }

    const auto resamp_f32 = genjam::resample_stereo_hann_sinc(sine_441, 44100, 48000);
    CHECK(resamp_f32.size() == 48000 * 2);
    double sum_sq_err = 0.0;
    double max_err_rs = 0.0;
    size_t checked = 0;
    for (size_t i = 500; i < 47500; ++i) {
        const double t = static_cast<double>(i) / 48000.0;
        const double exp_l = 0.8 * std::sin(kTwoPi * 440.0 * t);
        const double exp_r = 0.6 * std::sin(kTwoPi * 880.0 * t);
        const double el = std::abs(static_cast<double>(resamp_f32[2 * i]) - exp_l);
        const double er = std::abs(static_cast<double>(resamp_f32[2 * i + 1]) - exp_r);
        max_err_rs = std::max(max_err_rs, std::max(el, er));
        sum_sq_err += el * el + er * er;
        checked += 2;
    }
    const double rms_err_rs = std::sqrt(sum_sq_err / static_cast<double>(checked));
    CHECK(rms_err_rs < 1e-4);
    CHECK(max_err_rs < 5e-4);

    // Full WAV file 44.1 kHz -> 48 kHz read_wav_as_48k_stereo
    genjam::write_wav_16bit(path_441, sine_441, 44100, 2);
    const genjam::WavData read_441_as_48 = genjam::read_wav_as_48k_stereo(path_441);
    CHECK(read_441_as_48.sample_rate == 48000);
    CHECK(read_441_as_48.channels == 2);
    CHECK(read_441_as_48.num_frames() == 48000);
    double wav_max_err = 0.0;
    for (size_t i = 500; i < 47500; ++i) {
        const double t = static_cast<double>(i) / 48000.0;
        const double exp_l = 0.8 * std::sin(kTwoPi * 440.0 * t);
        wav_max_err = std::max(wav_max_err, std::abs(static_cast<double>(read_441_as_48.samples[2 * i]) - exp_l));
    }
    CHECK(wav_max_err < 1e-3);

    std::error_code ec;
    std::filesystem::remove_all(temp_dir, ec);
}

// ---------------------------------------------------------------------------
// 4. Mustang LT device matching & real Windows WASAPI enumeration smoke test
// ---------------------------------------------------------------------------
void test_mustang_device_matching() {
    CHECK(genjam::is_mustang_device_name("Line (Mustang LT)"));
    CHECK(genjam::is_mustang_device_name("Fender Mustang LT25"));
    CHECK(genjam::is_mustang_device_name("Digital Audio Interface (FENDER USB)"));
    CHECK(!genjam::is_mustang_device_name("Microphone Array (Realtek High Definition Audio)"));
    CHECK(!genjam::is_mustang_device_name("Focusrite Scarlett 2i2 USB"));

    // Case 1: Mustang LT connected (even when NOT system default) -> auto-selected for capture!
    const std::vector<genjam::AudioDeviceInfo> cap_with_mustang = {
        {"id-0", "Microphone (Realtek Audio)", true, true, 48000, 2, false},
        {"id-1", "Line (Mustang LT)", true, false, 44100, 2, true},
        {"id-2", "Focusrite Scarlett 2i2", true, false, 48000, 2, false},
    };
    CHECK(genjam::select_audio_device_index(cap_with_mustang, "", true) == 1);
    // For render (auto_prefer_mustang = false), prefers default instead of Mustang
    CHECK(genjam::select_audio_device_index(cap_with_mustang, "", false) == 0);
    // Explicit index and substring queries override auto-selection
    CHECK(genjam::select_audio_device_index(cap_with_mustang, "2", true) == 2);
    CHECK(genjam::select_audio_device_index(cap_with_mustang, "scarlett", true) == 2);
    CHECK(genjam::select_audio_device_index(cap_with_mustang, "nonexistent", true) == -1);

    // Case 2: Fender Mustang LT25 present
    const std::vector<genjam::AudioDeviceInfo> cap_lt25 = {
        {"id-0", "Webcam Mic", true, true, 48000, 1, false},
        {"id-1", "Fender Mustang LT25", true, false, 48000, 2, true},
    };
    CHECK(genjam::select_audio_device_index(cap_lt25, "", true) == 1);

    // Case 3: No Mustang LT connected -> falls back to default capture device
    const std::vector<genjam::AudioDeviceInfo> cap_no_mustang = {
        {"id-0", "Webcam Mic", true, false, 48000, 1, false},
        {"id-1", "Microphone (Realtek Audio)", true, true, 48000, 2, false},
    };
    CHECK(genjam::select_audio_device_index(cap_no_mustang, "", true) == 1);
}

void test_wasapi_list_devices_smoke() {
    const genjam::AudioDeviceList list = genjam::list_audio_devices();
    std::cout << "         Enumerated WASAPI devices: "
              << list.capture.size() << " capture, "
              << list.render.size() << " render\n";
    for (size_t i = 0; i < list.capture.size(); ++i) {
        const auto & d = list.capture[i];
        CHECK(!d.id.empty());
        CHECK(!d.name.empty());
        CHECK(d.is_capture);
        std::cout << "           CAP[" << i << "] " << d.name
                  << " (" << d.native_sample_rate << " Hz, " << d.native_channels << " ch)"
                  << (d.is_mustang_lt ? " [MUSTANG]" : "")
                  << (d.is_default ? " [DEFAULT]" : "") << "\n";
    }
    for (size_t i = 0; i < list.render.size(); ++i) {
        const auto & d = list.render[i];
        CHECK(!d.id.empty());
        CHECK(!d.name.empty());
        CHECK(!d.is_capture);
        std::cout << "           REN[" << i << "] " << d.name
                  << " (" << d.native_sample_rate << " Hz, " << d.native_channels << " ch)"
                  << (d.is_mustang_lt ? " [MUSTANG]" : "")
                  << (d.is_default ? " [DEFAULT]" : "") << "\n";
    }
}

// ---------------------------------------------------------------------------
// 5. DspAnalyzer accuracy & telemetry packing tests
// ---------------------------------------------------------------------------
void test_dsp_pure_sine_440hz() {
    constexpr uint32_t kSr = 48000;
    constexpr double kFreq = 440.0;
    constexpr double kAmp = 0.5;
    constexpr size_t kSamples = kSr;  // 1.0 second

    genjam::DspAnalyzer dsp(kSr);
    CHECK(!dsp.snapshot().active);
    dsp.set_active(true);
    CHECK(dsp.snapshot().active);

    std::vector<float> sine(kSamples);
    for (size_t i = 0; i < kSamples; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSr);
        sine[i] = static_cast<float>(kAmp * std::sin(kTwoPi * kFreq * t));
    }

    // Push in realistic 1920-sample (40 ms) blocks
    for (size_t off = 0; off < kSamples; off += 1920) {
        const size_t n = std::min<size_t>(1920, kSamples - off);
        dsp.push_mono(sine.data() + off, n, genjam::VizTapSource::Input);
    }

    const genjam::VizTelemetry t1 = dsp.snapshot();
    CHECK(t1.seq > 0);
    CHECK(t1.sample_rate == kSr);
    CHECK(t1.tap_source == genjam::VizTapSource::Input);
    CHECK(t1.active);

    // Pitch accuracy within +/- 2.0 Hz of 440.0 Hz
    CHECK(std::abs(t1.pitch_hz - 440.0f) <= 2.0f);
    const float exp_pitch_norm = (69.0f - 40.0f) / 36.0f;
    CHECK(std::abs(t1.pitch_norm - exp_pitch_norm) < 0.03f);

    // RMS dB accuracy: 20*log10(0.5 / sqrt(2)) ~= -9.0309 dB
    const float exp_db = 20.0f * std::log10(static_cast<float>(kAmp / std::sqrt(2.0)));
    CHECK(std::abs(t1.db - exp_db) < 0.5f);
    CHECK(std::abs(t1.peak - static_cast<float>(kAmp)) < 0.02f);

    // fast_chroma[9] (A) must be the dominant peak
    size_t max_pc = 0;
    float second_max = 0.0f;
    for (size_t pc = 0; pc < 12; ++pc) {
        if (t1.fast_chroma[pc] > t1.fast_chroma[max_pc]) {
            max_pc = pc;
        }
    }
    for (size_t pc = 0; pc < 12; ++pc) {
        if (pc != max_pc) {
            second_max = std::max(second_max, t1.fast_chroma[pc]);
        }
    }
    CHECK(max_pc == 9);
    CHECK(t1.fast_chroma[9] > 0.8f);
    CHECK(t1.fast_chroma[9] > second_max * 10.0f);
    CHECK(t1.polyphony < 0.15f);

    // Schmitt-triggered pcm_scope verification:
    // (1) Push an arbitrary non-period-aligned continuation (1024 samples = ~9.387 cycles of 440 Hz)
    //     and confirm the 2-pole 320 Hz LPF Schmitt trigger locks to the exact same phase.
    std::vector<float> extra(1024);
    for (size_t i = 0; i < extra.size(); ++i) {
        const double t = static_cast<double>(kSamples + i) / static_cast<double>(kSr);
        extra[i] = static_cast<float>(kAmp * std::sin(kTwoPi * kFreq * t));
    }
    dsp.push_mono(extra.data(), extra.size(), genjam::VizTapSource::Input);
    const genjam::VizTelemetry t2 = dsp.snapshot();
    CHECK(t2.seq > t1.seq);

    double dot = 0.0;
    double n1 = 0.0;
    double n2 = 0.0;
    float scope_peak = 0.0f;
    for (size_t i = 0; i < genjam::kDspScopeLen; ++i) {
        dot += static_cast<double>(t1.pcm_scope[i]) * static_cast<double>(t2.pcm_scope[i]);
        n1 += static_cast<double>(t1.pcm_scope[i]) * static_cast<double>(t1.pcm_scope[i]);
        n2 += static_cast<double>(t2.pcm_scope[i]) * static_cast<double>(t2.pcm_scope[i]);
        scope_peak = std::max(scope_peak, std::abs(t1.pcm_scope[i]));
    }
    const double scope_corr = dot / std::sqrt(n1 * n2);
    CHECK(scope_peak > 0.45f && scope_peak <= 0.51f);
    CHECK(scope_corr > 0.98);

    // (2) Verify Schmitt rising zero-crossing trigger directly on a low-frequency 60 Hz tone
    //     (well below the 320 Hz LPF cutoff) where the LPF-filtered wave crosses 0 going positive:
    //     on 60 Hz @ 48 kHz, 2-pole 320 Hz phase lag is ~21 deg, so raw pcm_scope starts positive
    //     and strictly rising, and applying the same 2-pole LPF to a continuous 60 Hz wave yields
    //     a rising zero crossing right at sample 0 of the triggered window.
    {
        genjam::DspAnalyzer dsp_low(kSr);
        constexpr double kLowFreq = 60.0;
        std::vector<float> low_wave(kSr / 2);
        for (size_t i = 0; i < low_wave.size(); ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(kSr);
            low_wave[i] = static_cast<float>(0.6 * std::sin(kTwoPi * kLowFreq * t));
        }
        dsp_low.push_mono(low_wave.data(), low_wave.size());
        const genjam::VizTelemetry tl = dsp_low.snapshot();
        CHECK(tl.seq > 0);
        // Raw waveform at trigger start is strictly rising (positive slope) just past zero crossing
        CHECK(tl.pcm_scope[0] >= 0.0f);
        CHECK(tl.pcm_scope[4] > tl.pcm_scope[0]);
        CHECK(tl.pcm_scope[16] > tl.pcm_scope[4]);
    }

    // (3) Verify stereo downmix (L=0.8, R=0.2 -> mono 0.5) & tap_source propagation
    dsp.reset(kSr);
    CHECK(dsp.snapshot().seq == 0);
    CHECK(dsp.snapshot().db == -120.0f);
    CHECK(dsp.snapshot().active);  // active state preserved across reset()

    std::vector<float> stereo(kSamples * 2);
    for (size_t i = 0; i < kSamples; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSr);
        const double s = std::sin(kTwoPi * kFreq * t);
        stereo[2 * i] = static_cast<float>(0.8 * s);
        stereo[2 * i + 1] = static_cast<float>(0.2 * s);
    }
    dsp.push_stereo(stereo.data(), kSamples, genjam::VizTapSource::Mix);
    const genjam::VizTelemetry ts = dsp.snapshot();
    CHECK(ts.tap_source == genjam::VizTapSource::Mix);
    CHECK(std::abs(ts.pitch_hz - 440.0f) <= 2.0f);
    CHECK(std::abs(ts.db - exp_db) < 0.5f);

    dsp.set_active(false);
    CHECK(!dsp.snapshot().active);
    CHECK((dsp.binary_snapshot().flags & 2u) == 0u);

    std::cout << "         440 Hz sine -> pitch=" << std::fixed << std::setprecision(2)
              << t1.pitch_hz << " Hz, db=" << t1.db
              << " dB, chroma[A]=" << t1.fast_chroma[9]
              << ", scope_corr=" << std::setprecision(4) << scope_corr << "\n";
}

void test_dsp_chords_major_and_minor_valence() {
    constexpr uint32_t kSr = 48000;
    constexpr size_t kSamples = static_cast<size_t>(kSr * 1.2);  // 1.2 s -> ~96 hops, 5 Step-3 updates

    auto midi_to_hz = [](int midi) -> double {
        return 440.0 * std::pow(2.0, (static_cast<double>(midi) - 69.0) / 12.0);
    };

    // (A) C major triad: C4 (60) + E4 (64) + G4 (67)
    const double c4 = midi_to_hz(60);
    const double e4 = midi_to_hz(64);
    const double g4 = midi_to_hz(67);

    std::vector<float> c_maj(kSamples);
    for (size_t i = 0; i < kSamples; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSr);
        c_maj[i] = static_cast<float>(
            0.25 * std::sin(kTwoPi * c4 * t) +
            0.25 * std::sin(kTwoPi * e4 * t) +
            0.25 * std::sin(kTwoPi * g4 * t));
    }

    genjam::DspAnalyzer dsp(kSr);
    dsp.push_mono(c_maj.data(), c_maj.size(), genjam::VizTapSource::Input);
    const genjam::VizTelemetry tc = dsp.snapshot();

    CHECK(tc.chord_code == 0);  // C maj
    CHECK(genjam::chord_or_key_name(tc.chord_code) == "C maj");
    CHECK(tc.chord_score > 0.7f);
    CHECK(tc.valence > 0.2f);
    CHECK(tc.polyphony > 0.2f);

    // (B) A minor triad: A3 (57) + C4 (60) + E4 (64)
    const double a3 = midi_to_hz(57);
    std::vector<float> a_min(kSamples);
    for (size_t i = 0; i < kSamples; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSr);
        a_min[i] = static_cast<float>(
            0.25 * std::sin(kTwoPi * a3 * t) +
            0.25 * std::sin(kTwoPi * c4 * t) +
            0.25 * std::sin(kTwoPi * e4 * t));
    }

    dsp.reset(kSr);
    dsp.push_mono(a_min.data(), a_min.size(), genjam::VizTapSource::Band);
    const genjam::VizTelemetry ta = dsp.snapshot();

    CHECK(ta.chord_code == 21);  // A min (12 + 9)
    CHECK(genjam::chord_or_key_name(ta.chord_code) == "A min");
    CHECK(ta.chord_score > 0.7f);
    CHECK(ta.valence < -0.2f);

    // (C) Silence decay verification
    std::vector<float> silence(kSr, 0.0f);
    dsp.push_mono(silence.data(), silence.size(), genjam::VizTapSource::Band);
    const genjam::VizTelemetry tsil = dsp.snapshot();
    CHECK(tsil.db < -100.0f);
    CHECK(tsil.chord_code == -1);
    CHECK(tsil.polyphony < 0.05f);

    std::cout << "         C maj -> code=" << tc.chord_code << " (" << genjam::chord_or_key_name(tc.chord_code)
              << ", score=" << std::fixed << std::setprecision(2) << tc.chord_score
              << ", valence=" << tc.valence << ")"
              << " | A min -> code=" << ta.chord_code << " (" << genjam::chord_or_key_name(ta.chord_code)
              << ", score=" << ta.chord_score << ", valence=" << ta.valence << ")\n";
}

void test_dsp_bpm_120_percussive_train() {
    constexpr uint32_t kSr = 48000;
    constexpr double kDurationSec = 6.0;
    constexpr size_t kTotalSamples = static_cast<size_t>(kSr * kDurationSec);
    constexpr double kTargetBpm = 120.0;
    constexpr double kBeatPeriodSec = 60.0 / kTargetBpm;  // 0.500 s

    // Deterministic percussive plucked-guitar click train at exactly 120 BPM.
    // Combines broadband pick-attack transient + harmonic string burst so SuperFlux
    // produces crisp periodic onset spikes across 80..6000 Hz.
    std::vector<float> audio(kTotalSamples, 0.0f);
    uint32_t rng = 0x12345678u;
    auto next_noise = [&]() -> double {
        rng = rng * 1664525u + 1013904223u;
        const double u = static_cast<double>(rng >> 8) / static_cast<double>(1u << 24);
        return u * 2.0 - 1.0;
    };

    const double freqs[] = {110.0, 220.0, 330.0, 440.0, 660.0, 990.0, 1480.0, 2200.0, 3300.0};
    for (size_t i = 0; i < kTotalSamples; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kSr);
        const double t_in_beat = std::fmod(t, kBeatPeriodSec);
        if (t_in_beat < 0.09) {
            const double attack = std::min(1.0, t_in_beat / 0.0015);
            const double env = attack * std::exp(-t_in_beat / 0.022);
            const double transient_env = attack * std::exp(-t_in_beat / 0.005);
            double s = 0.0;
            for (size_t h = 0; h < 9; ++h) {
                s += std::sin(kTwoPi * freqs[h] * t_in_beat) / (1.0 + 0.35 * static_cast<double>(h));
            }
            s = (s * 0.22 * env) + (0.35 * transient_env * next_noise());
            audio[i] = static_cast<float>(std::clamp(s, -0.95, 0.95));
        }
    }

    genjam::DspAnalyzer dsp(kSr);
    // Feed in 1920-sample (40 ms) chunks to mirror real-time streaming cadence
    for (size_t off = 0; off < kTotalSamples; off += 1920) {
        const size_t n = std::min<size_t>(1920, kTotalSamples - off);
        dsp.push_mono(audio.data() + off, n, genjam::VizTapSource::Input);
    }

    const genjam::VizTelemetry t = dsp.snapshot();
    CHECK(t.seq > 0);
    CHECK(t.bpm_locked);
    CHECK(std::abs(t.bpm - static_cast<float>(kTargetBpm)) <= 3.0f);
    CHECK(t.beat_phase >= 0.0f && t.beat_phase < 1.0f);

    float max_flux = 0.0f;
    for (float f : t.flux_trace) {
        max_flux = std::max(max_flux, f);
    }
    CHECK(max_flux > 2.0f);

    std::cout << "         120 BPM click train -> bpm=" << std::fixed << std::setprecision(2)
              << t.bpm << ", locked=" << (t.bpm_locked ? "true" : "false")
              << ", max_flux=" << max_flux << "\n";
}

void test_pack_viz_packet_layout_and_roundtrip() {
    static_assert(sizeof(genjam::VizBinaryPacket) == 3392, "VizBinaryPacket must be 3392 bytes");
    CHECK(sizeof(genjam::VizBinaryPacket) == 3392);
    CHECK(offsetof(genjam::VizBinaryPacket, db) == 32);
    CHECK(offsetof(genjam::VizBinaryPacket, pcm_scope) == 96);

    genjam::VizTelemetry t{};
    t.seq = 42u;
    t.sample_rate = 48000u;
    t.tap_source = genjam::VizTapSource::Band;
    t.active = true;
    t.bpm_locked = true;

    t.db = -12.5f;
    t.peak = 0.72f;
    t.flux = 3.25f;
    t.pitch_hz = 440.25f;
    t.pitch_norm = 0.805f;
    t.centroid = 0.42f;
    t.grit = 0.18f;
    t.polyphony = 0.64f;
    t.valence = -0.35f;
    t.crest_factor = 0.51f;
    t.beat_phase = 0.77f;
    t.bpm = 122.5f;
    t.chord_code = 21;
    t.chord_score = 0.91f;
    t.key_code = 0;
    t.key_score = 0.78f;

    for (size_t i = 0; i < genjam::kDspScopeLen; ++i) {
        t.pcm_scope[i] = static_cast<float>(i) * 0.001f - 0.25f;
    }
    for (size_t i = 0; i < genjam::kDspFluxTraceLen; ++i) {
        t.flux_trace[i] = static_cast<float>(i) * 0.02f;
    }
    for (size_t i = 0; i < 32; ++i) {
        t.spectrum[i] = static_cast<float>(i) / 32.0f;
    }
    for (size_t i = 0; i < 8; ++i) {
        t.bands[i] = static_cast<float>(i) / 8.0f;
    }
    for (size_t i = 0; i < 12; ++i) {
        t.fast_chroma[i] = static_cast<float>(i + 1) / 12.0f;
        t.slow_chroma[i] = static_cast<float>(12 - i) / 12.0f;
    }
    for (size_t i = 0; i < 8; ++i) {
        t.raw_head[i] = -0.4f + static_cast<float>(i) * 0.1f;
    }

    const genjam::VizBinaryPacket p = genjam::pack_viz_packet(t);
    CHECK(p.magic == 0x474A5631u);
    CHECK(p.version == 1u);
    CHECK(p.seq == 42u);
    CHECK(p.sample_rate == 48000u);
    CHECK(p.tap_source == static_cast<int32_t>(genjam::VizTapSource::Band));
    CHECK(p.flags == 3u);  // bit 0: bpm_locked | bit 1: active
    CHECK(p.chord_code == 21);
    CHECK(p.key_code == 0);

    CHECK(p.db == t.db);
    CHECK(p.peak == t.peak);
    CHECK(p.flux == t.flux);
    CHECK(p.pitch_hz == t.pitch_hz);
    CHECK(p.pitch_norm == t.pitch_norm);
    CHECK(p.centroid == t.centroid);
    CHECK(p.grit == t.grit);
    CHECK(p.polyphony == t.polyphony);
    CHECK(p.valence == t.valence);
    CHECK(p.crest_factor == t.crest_factor);
    CHECK(p.beat_phase == t.beat_phase);
    CHECK(p.bpm == t.bpm);
    CHECK(p.key_score == t.key_score);
    CHECK(p.chord_score == t.chord_score);
    CHECK(p.reserved0 == 0.0f);
    CHECK(p.reserved1 == 0.0f);

    for (size_t i = 0; i < genjam::kDspScopeLen; ++i) CHECK(p.pcm_scope[i] == t.pcm_scope[i]);
    for (size_t i = 0; i < genjam::kDspFluxTraceLen; ++i) CHECK(p.flux_trace[i] == t.flux_trace[i]);
    for (size_t i = 0; i < 32; ++i) CHECK(p.spectrum[i] == t.spectrum[i]);
    for (size_t i = 0; i < 8; ++i) CHECK(p.bands[i] == t.bands[i]);
    for (size_t i = 0; i < 12; ++i) CHECK(p.fast_chroma[i] == t.fast_chroma[i]);
    for (size_t i = 0; i < 12; ++i) CHECK(p.slow_chroma[i] == t.slow_chroma[i]);
    for (size_t i = 0; i < 8; ++i) CHECK(p.raw_head[i] == t.raw_head[i]);

    // Check individual flag combinations and non-finite float sanitization
    t.bpm_locked = false;
    t.active = true;
    t.db = std::numeric_limits<float>::quiet_NaN();
    t.bpm = std::numeric_limits<float>::infinity();
    t.pcm_scope[5] = -std::numeric_limits<float>::infinity();
    t.fast_chroma[3] = std::numeric_limits<float>::quiet_NaN();
    const genjam::VizBinaryPacket p2 = genjam::pack_viz_packet(t);
    CHECK(p2.flags == 2u);
    CHECK(p2.db == 0.0f);
    CHECK(p2.bpm == 0.0f);
    CHECK(p2.pcm_scope[5] == 0.0f);
    CHECK(p2.fast_chroma[3] == 0.0f);

    t.bpm_locked = true;
    t.active = false;
    CHECK(genjam::pack_viz_packet(t).flags == 1u);

    t.bpm_locked = false;
    t.active = false;
    CHECK(genjam::pack_viz_packet(t).flags == 0u);
}

// ---------------------------------------------------------------------------
// 6. In-memory WAV decoding & DemoSynth -> DspAnalyzer integration tests
// ---------------------------------------------------------------------------
void test_read_wav_from_memory() {
    // (A) 16-bit stereo PCM in memory
    std::vector<uint8_t> pcm16;
    const int16_t s16[] = {0, 16384, -16384, 32767, -32768, 8192};
    for (int16_t v : s16) {
        write_u16_le(pcm16, static_cast<uint16_t>(v));
    }
    const auto wav16_bytes = build_raw_wav_bytes(1, 2, 48000, 16, pcm16);
    const genjam::WavData w16 = genjam::read_wav_from_memory(wav16_bytes.data(), wav16_bytes.size(), "mem16.wav");
    CHECK(w16.sample_rate == 48000 && w16.channels == 2 && w16.num_frames() == 3);
    CHECK(std::abs(w16.samples[0] - 0.0f) < 1e-6f);
    CHECK(std::abs(w16.samples[1] - 0.5f) < 1e-4f);
    CHECK(std::abs(w16.samples[2] - (-0.5f)) < 1e-4f);
    CHECK(std::abs(w16.samples[4] - (-1.0f)) < 1e-4f);

    // (B) 32-bit float mono in memory
    const float f32[] = {0.25f, -0.5f, 0.75f, -0.125f};
    std::vector<uint8_t> f32_payload(sizeof(f32));
    std::memcpy(f32_payload.data(), f32, sizeof(f32));
    const auto wav32_bytes = build_raw_wav_bytes(3, 1, 44100, 32, f32_payload);
    const genjam::WavData w32 = genjam::read_wav_from_memory(wav32_bytes.data(), wav32_bytes.size());
    CHECK(w32.sample_rate == 44100 && w32.channels == 1 && w32.num_frames() == 4);
    for (size_t i = 0; i < 4; ++i) {
        CHECK(std::abs(w32.samples[i] - f32[i]) < 1e-6f);
    }

    // (C) Reject invalid/truncated buffers cleanly
    bool threw_null = false;
    try { (void)genjam::read_wav_from_memory(nullptr, 0); } catch (const std::runtime_error &) { threw_null = true; }
    CHECK(threw_null);

    const uint8_t garbage[] = {'N', 'O', 'P', 'E', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 0, 0};
    bool threw_bad = false;
    try { (void)genjam::read_wav_from_memory(garbage, sizeof(garbage)); } catch (const std::runtime_error &) { threw_bad = true; }
    CHECK(threw_bad);
}

void test_demo_synth_and_dsp_pipeline() {
    constexpr size_t kBlockFrames = 960;  // 20 ms @ 48 kHz
    constexpr size_t kTotalBlocks = 410;  // 8.2 s (full 4-bar 118 BPM progression)

    genjam::DemoSynth synth;
    genjam::DspAnalyzer dsp_guitar(genjam::kSampleRate);
    genjam::DspAnalyzer dsp_band(genjam::kSampleRate);
    dsp_guitar.set_active(true);
    dsp_band.set_active(true);

    std::vector<float> guitar(kBlockFrames * 2, 0.0f);
    std::vector<float> band(kBlockFrames * 2, 0.0f);

    bool saw_chord = false;
    std::vector<float> first_guitar_block;

    for (size_t b = 0; b < kTotalBlocks; ++b) {
        synth.generate_block(kBlockFrames, guitar.data(), band.data(), 3);
        if (b == 0) {
            first_guitar_block = guitar;
        }
        for (float s : guitar) {
            CHECK(std::isfinite(s) && s >= -1.0f && s <= 1.0f);
        }
        for (float s : band) {
            CHECK(std::isfinite(s) && s >= -1.0f && s <= 1.0f);
        }
        dsp_guitar.push_stereo(guitar.data(), kBlockFrames, genjam::VizTapSource::Input);
        dsp_band.push_stereo(band.data(), kBlockFrames, genjam::VizTapSource::Band);

        if (b % 25 == 24) {
            if (dsp_guitar.snapshot().chord_code >= 0) {
                saw_chord = true;
            }
        }
    }

    const genjam::VizTelemetry tg = dsp_guitar.snapshot();
    const genjam::VizTelemetry tb = dsp_band.snapshot();
    const genjam::VizBinaryPacket pg = dsp_guitar.binary_snapshot();
    const genjam::VizBinaryPacket pg_ref = genjam::pack_viz_packet(tg);
    CHECK(std::memcmp(&pg, &pg_ref, sizeof(pg)) == 0);

    CHECK(tg.seq > 50 && tb.seq > 50);
    CHECK(tg.db > -30.0f && tg.db < 0.0f);
    CHECK(tb.db > -30.0f && tb.db < 0.0f);
    CHECK(saw_chord);

    float guitar_chroma_sum = 0.0f;
    float band_chroma_sum = 0.0f;
    for (size_t i = 0; i < 12; ++i) {
        guitar_chroma_sum += tg.fast_chroma[i];
        band_chroma_sum += tb.fast_chroma[i];
    }
    CHECK(guitar_chroma_sum > 0.5f);
    CHECK(band_chroma_sum > 0.5f);

    float guitar_max_flux = 0.0f;
    float band_max_flux = 0.0f;
    for (float f : tg.flux_trace) guitar_max_flux = std::max(guitar_max_flux, f);
    for (float f : tb.flux_trace) band_max_flux = std::max(band_max_flux, f);
    CHECK(guitar_max_flux > 1.0f);
    CHECK(band_max_flux > 1.5f);

    CHECK(tg.bpm_locked && std::abs(tg.bpm - 118.0f) <= 4.0f);
    CHECK(tb.bpm_locked && std::abs(tb.bpm - 118.0f) <= 4.0f);

    // Determinism across reset() and safety across all MRT3 role codes (-1..6)
    synth.reset();
    synth.generate_block(kBlockFrames, guitar.data(), band.data(), 3);
    CHECK(guitar == first_guitar_block);
    for (int32_t role = -1; role <= 6; ++role) {
        synth.generate_block(kBlockFrames, guitar.data(), band.data(), role);
        for (float s : band) {
            CHECK(std::isfinite(s) && s >= -1.0f && s <= 1.0f);
        }
    }

    std::cout << "         DemoSynth 118 BPM -> guitar(db=" << std::fixed << std::setprecision(1) << tg.db
              << ", bpm=" << tg.bpm << ", chord=" << genjam::chord_or_key_name(tg.chord_code)
              << ", key=" << genjam::chord_or_key_name(tg.key_code)
              << ") | band(db=" << tb.db << ", bpm=" << tb.bpm << ")\n";
}

}  // namespace

int main() {
    std::cout << "=== GenJam Standalone CPU Unit Tests ===\n";
    run_test("SpscRingBuffer wrap-around, partial I/O, overflow & discard", test_ring_buffer_basic_and_wrap);
    run_test("SpscRingBuffer concurrent integrity (100,000 stereo frames)", test_ring_buffer_concurrent_integrity);
    run_test("Controls encoding & style RVQ masking (session.cpp parity)", test_controls_and_style_math);
    run_test("Operating mode, viz tap & musical naming parsers", test_operating_mode_and_viz_tap_parsing);
    run_test("Soft limiter (tanh knee), channel routing & dBFS math", test_soft_limiter_and_routing);
    run_test("WAV 16/24/32f read/write & 44.1->48kHz Hann-sinc resampling", test_wav_roundtrip_and_resampling);
    run_test("WAV in-memory decoding (16-bit PCM, 32-bit float & error checks)", test_read_wav_from_memory);
    run_test("Mustang LT device matching priority & fallback", test_mustang_device_matching);
    run_test("Windows WASAPI list_audio_devices() live COM smoke test", test_wasapi_list_devices_smoke);
    run_test("DspAnalyzer 440 Hz sine (pitch, dB, chroma[A], Schmitt scope)", test_dsp_pure_sine_440hz);
    run_test("DspAnalyzer C maj vs A min triad chords & valence + silence decay", test_dsp_chords_major_and_minor_valence);
    run_test("DspAnalyzer 120 BPM percussive click/pluck train lock & accuracy", test_dsp_bpm_120_percussive_train);
    run_test("pack_viz_packet binary layout (3392 B), roundtrip & NaN sanitization", test_pack_viz_packet_layout_and_roundtrip);
    run_test("DemoSynth 118 BPM stems -> DspAnalyzer (chroma, onset, chord, BPM)", test_demo_synth_and_dsp_pipeline);

    std::cout << "\nResults: " << g_tests_passed << " passed, " << g_tests_failed << " failed.\n";
    return g_tests_failed == 0 ? 0 : 1;
}
