#pragma once

#include "genjam_types.h"
#include "spsc_ring_buffer.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace genjam {

struct AudioDeviceInfo {
    std::string id;
    std::string name;
    bool is_capture = false;
    bool is_default = false;
    int native_sample_rate = 0;
    int native_channels = 0;
    bool is_mustang_lt = false;
};

struct AudioDeviceList {
    std::vector<AudioDeviceInfo> capture;
    std::vector<AudioDeviceInfo> render;
};

bool is_mustang_device_name(std::string_view name);

int select_audio_device_index(const std::vector<AudioDeviceInfo> & devices,
                              const std::string & query,
                              bool auto_prefer_mustang);

AudioDeviceList list_audio_devices();

struct WasapiConfig {
    std::string capture_device_id;  // empty = default capture endpoint
    std::string render_device_id;   // empty = default render endpoint
    int sample_rate = kSampleRate;  // 48000 Hz
    int channels = kChannels;       // 2 (stereo)
    int buffer_frames = 2;          // render jitter buffer prefill in 40 ms MRT3 frames
    InputChannelMode input_channel = InputChannelMode::Stereo;
    float input_gain = 1.0f;
    float wet_gain = 1.4f;
    float dry_gain = 0.0f;          // default 0.0 for Fender Mustang LT users (amp monitors guitar)
    bool magenta_active = true;     // false in VisualizerOnly mode (zero render underruns, zero capture backpressure)
    bool viz_enabled = true;        // false in MagentaOnly mode
    bool mix_record_enabled = false;
    VizTapSource viz_tap = VizTapSource::Input;
};

struct AudioStats {
    uint64_t capture_overruns = 0;
    uint64_t render_underruns = 0;
    uint64_t captured_frames = 0;
    uint64_t rendered_frames = 0;
    float input_peak_dbfs = -120.0f;
    float input_rms_dbfs = -120.0f;
    float output_peak_dbfs = -120.0f;
    size_t capture_ring_frames = 0;
    size_t render_ring_frames = 0;
    bool render_primed = false;
    bool render_active = false;
    int capture_buffer_frames = 0;
    int render_buffer_frames = 0;
};

// Full-duplex Windows WASAPI shared-mode audio engine (48 kHz stereo float32 with
// AUTOCONVERTPCM) supporting simultaneous lock-free audio routing to:
//   - CUDA Magenta RT3 capture/render rings
//   - Separate strict-SPSC visualizer tap rings (viz_input_ring from capture thread,
//     viz_render_ring from render thread for Band or Master Mix)
//   - O(1) RAM WAV mix recorder ring
class WasapiAudioEngine {
public:
    WasapiAudioEngine(const WasapiConfig & config,
                      SpscRingBuffer & capture_ring,
                      SpscRingBuffer & render_ring,
                      SpscRingBuffer * record_mix_ring = nullptr,
                      SpscRingBuffer * viz_input_ring = nullptr,
                      SpscRingBuffer * viz_render_ring = nullptr);
    ~WasapiAudioEngine();

    WasapiAudioEngine(const WasapiAudioEngine &) = delete;
    WasapiAudioEngine & operator=(const WasapiAudioEngine &) = delete;

    void start();
    void stop();

    [[nodiscard]] bool is_running() const noexcept;
    [[nodiscard]] std::string last_error() const;

    // Blocks the inference worker thread until capture_ring has >= kFrameSamples or timeout.
    bool wait_for_capture_frame(uint32_t timeout_ms) const noexcept;

    // Blocks the DSP analyzer worker thread until fresh visualizer tap audio arrives or timeout.
    bool wait_for_viz_audio(uint32_t timeout_ms) const noexcept;

    // Live lock-free parameter updates (safe from any thread during playback).
    void set_input_gain(float gain) noexcept;
    void set_wet_gain(float gain) noexcept;
    void set_dry_gain(float gain) noexcept;
    void set_input_channel_mode(InputChannelMode mode) noexcept;
    void set_magenta_active(bool active) noexcept;
    void set_viz_enabled(bool enabled) noexcept;
    void set_viz_tap_source(VizTapSource tap) noexcept;
    void set_mix_record_enabled(bool enabled) noexcept;
    void reset_render_prime() noexcept;

    [[nodiscard]] float input_gain() const noexcept;
    [[nodiscard]] float wet_gain() const noexcept;
    [[nodiscard]] float dry_gain() const noexcept;
    [[nodiscard]] InputChannelMode input_channel_mode() const noexcept;
    [[nodiscard]] bool magenta_active() const noexcept;
    [[nodiscard]] bool viz_enabled() const noexcept;
    [[nodiscard]] VizTapSource viz_tap_source() const noexcept;
    [[nodiscard]] bool mix_record_enabled() const noexcept;

    [[nodiscard]] AudioStats stats() const noexcept;

    [[nodiscard]] float consume_input_peak_linear() noexcept;
    [[nodiscard]] float consume_output_peak_linear() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace genjam
