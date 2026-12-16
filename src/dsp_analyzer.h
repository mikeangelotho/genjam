#pragma once

#include "genjam_types.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace genjam {

constexpr size_t kDspNOnset = 1024;       // ~21 ms @ 48 kHz (crisp pick attacks)
constexpr size_t kDspNChroma = 8192;      // ~170 ms @ 48 kHz (5.86 Hz/bin -> low guitar strings)
constexpr size_t kDspHop = 512;           // ~10.7 ms step (~93.75 fps @ 48 kHz)
constexpr size_t kDspScopeLen = 512;      // ~10.7 ms triggered oscilloscope window
constexpr size_t kDspFluxTraceLen = 240;  // ~2.5 s scrolling onset trace
constexpr uint32_t kVizPacketMagic = 0x474A5631u;  // "GJV1"
constexpr uint32_t kVizPacketVersion = 1u;

// Musical chord/key code convention:
//   -1      -> "---"
//    0..11  -> C..B major ("C maj", "C# maj", ..., "B maj")
//   12..23  -> C..B minor ("C min", "C# min", ..., "B min")
inline const char * note_name(int pc) noexcept {
    static constexpr std::array<const char *, 12> kNotes = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
    };
    if (pc < 0 || pc >= 12) return "---";
    return kNotes[static_cast<size_t>(pc)];
}

inline std::string chord_or_key_name(int32_t code) {
    if (code < 0 || code >= 24) return "---";
    const int pc = code % 12;
    const bool is_minor = (code >= 12);
    return std::string(note_name(pc)) + (is_minor ? " min" : " maj");
}

struct VizTelemetry {
    uint32_t seq = 0;
    uint32_t sample_rate = kSampleRate;
    VizTapSource tap_source = VizTapSource::Input;
    bool active = false;

    float db = -120.0f;
    float peak = 0.0f;
    float flux = 0.0f;
    float pitch_hz = 0.0f;
    float pitch_norm = 0.35f;
    float centroid = 0.3f;
    float grit = 0.0f;
    float polyphony = 0.0f;
    float valence = 0.0f;
    float crest_factor = 0.0f;
    float beat_phase = 0.0f;

    float bpm = 0.0f;
    bool bpm_locked = false;
    int32_t chord_code = -1;
    float chord_score = 0.0f;
    int32_t key_code = -1;
    float key_score = 0.0f;

    std::array<float, kDspScopeLen> pcm_scope{};
    std::array<float, kDspFluxTraceLen> flux_trace{};
    std::array<float, 32> spectrum{};
    std::array<float, 8> bands{};
    std::array<float, 12> fast_chroma{};
    std::array<float, 12> slow_chroma{};
    std::array<float, 8> raw_head{};
};

// Fixed-size packed little-endian binary packet for GET /api/viz (3,392 bytes).
// Matches Float32Array / DataView layout expected by ui/js/api.js.
#pragma pack(push, 1)
struct VizBinaryPacket {
    uint32_t magic;
    uint32_t version;
    uint32_t seq;
    uint32_t sample_rate;
    int32_t tap_source;
    uint32_t flags;        // bit 0: bpm_locked, bit 1: active
    int32_t chord_code;
    int32_t key_code;

    float db;
    float peak;
    float flux;
    float pitch_hz;
    float pitch_norm;
    float centroid;
    float grit;
    float polyphony;
    float valence;
    float crest_factor;
    float beat_phase;
    float bpm;
    float key_score;
    float chord_score;
    float reserved0;
    float reserved1;

    float pcm_scope[kDspScopeLen];
    float flux_trace[kDspFluxTraceLen];
    float spectrum[32];
    float bands[8];
    float fast_chroma[12];
    float slow_chroma[12];
    float raw_head[8];
};
#pragma pack(pop)

static_assert(sizeof(VizBinaryPacket) == 3392, "VizBinaryPacket must be exactly 3392 bytes");

VizBinaryPacket pack_viz_packet(const VizTelemetry & t) noexcept;

// Full jam-ear real-time DSP analyzer ported to zero-allocation C++17:
// - Precomputed radix-2 Cooley-Tukey FFT plans (1024-pt onset + 8192-pt high-res spectral)
// - SuperFlux onset detection, spectral flatness, ZCR, crest factor, grit
// - Phase-locked beat clock + autocorrelation BPM estimator (60..180 BPM) with median filter
// - Parabolic peak-picked 12-note chroma (fast/slow), HSS fundamental pitch (E2..E5),
//   32 log spectrum bins, 8 musical bands, log-frequency centroid, Shannon entropy polyphony
// - Major/Minor triad chord & key estimation with hysteresis + valence (-1..+1)
// - 2-pole 320 Hz LPF Schmitt-triggered 512-sample oscilloscope window
class DspAnalyzer {
public:
    explicit DspAnalyzer(uint32_t sample_rate = kSampleRate);
    ~DspAnalyzer();

    DspAnalyzer(const DspAnalyzer &) = delete;
    DspAnalyzer & operator=(const DspAnalyzer &) = delete;

    // Resets all internal ring buffers, FFT history, BPM/key locks, and telemetry cleanly.
    void reset(uint32_t sample_rate = kSampleRate);

    // Pushes interleaved stereo float32 frames (downmixed cleanly to mono (L+R)*0.5).
    // Thread-safe with snapshot() / binary_snapshot().
    void push_stereo(const float * stereo_interleaved, size_t num_frames, VizTapSource tap_source);

    // Pushes mono float32 samples directly (useful for unit tests and mono feeds).
    void push_mono(const float * mono_samples, size_t num_samples, VizTapSource tap_source = VizTapSource::Input);

    // Marks the analyzer active/inactive (e.g. when switching into MagentaOnly mode).
    void set_active(bool active) noexcept;

    [[nodiscard]] VizTelemetry snapshot() const;
    [[nodiscard]] VizBinaryPacket binary_snapshot() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace genjam
