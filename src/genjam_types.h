#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace genjam {

constexpr int kSampleRate = 48000;
constexpr int kChannels = 2;
constexpr size_t kFrameSamples = 1920;                  // 40 ms @ 48 kHz
constexpr size_t kFrameFloats = kFrameSamples * 2;      // interleaved stereo floats per 40 ms frame
constexpr double kFrameDurationMs = 40.0;

// GenJam operating modes:
// - VisualizerOnly: WASAPI capture + jam-ear DSP analyzer only (0% GPU inference, 0 MB VRAM if unloaded)
// - MagentaOnly:    WASAPI full-duplex + CUDA Magenta RT3 only (DSP analyzer paused to save CPU)
// - Both:           Full GenJam rig — shared WASAPI stream feeds both CUDA MRT3 and jam-ear DSP
enum class OperatingMode : int {
    VisualizerOnly = 0,
    MagentaOnly = 1,
    Both = 2,
};

// Audio source tapped into the jam-ear DSP visualizer pipeline:
// - Input: Guitar / Mustang LT capture signal
// - Band:  Magenta RT3 generated backing band (wet)
// - Mix:   Blended Guitar + Band master mix
enum class VizTapSource : int {
    Input = 0,
    Band = 1,
    Mix = 2,
};

enum class InputChannelMode {
    Stereo = 0,
    Left = 1,
    Right = 2,
    Mix = 3,
};

inline std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

inline std::optional<OperatingMode> parse_operating_mode(std::string_view text) {
    const std::string low = to_lower_ascii(text);
    if (low == "visualizer" || low == "viz" || low == "visualizer-only" || low == "viz-only") {
        return OperatingMode::VisualizerOnly;
    }
    if (low == "magenta" || low == "mrt3" || low == "magenta-only" || low == "band") {
        return OperatingMode::MagentaOnly;
    }
    if (low == "both" || low == "full" || low == "all" || low == "rig") {
        return OperatingMode::Both;
    }
    return std::nullopt;
}

inline const char * operating_mode_name(OperatingMode mode) noexcept {
    switch (mode) {
        case OperatingMode::VisualizerOnly: return "visualizer";
        case OperatingMode::MagentaOnly:    return "magenta";
        case OperatingMode::Both:           return "both";
    }
    return "both";
}

inline bool mode_uses_visualizer(OperatingMode mode) noexcept {
    return mode == OperatingMode::VisualizerOnly || mode == OperatingMode::Both;
}

inline bool mode_uses_magenta(OperatingMode mode) noexcept {
    return mode == OperatingMode::MagentaOnly || mode == OperatingMode::Both;
}

inline std::optional<VizTapSource> parse_viz_tap_source(std::string_view text) {
    const std::string low = to_lower_ascii(text);
    if (low == "input" || low == "guitar" || low == "in" || low == "dry") {
        return VizTapSource::Input;
    }
    if (low == "band" || low == "wet" || low == "magenta" || low == "out") {
        return VizTapSource::Band;
    }
    if (low == "mix" || low == "master" || low == "both") {
        return VizTapSource::Mix;
    }
    return std::nullopt;
}

inline const char * viz_tap_source_name(VizTapSource src) noexcept {
    switch (src) {
        case VizTapSource::Input: return "input";
        case VizTapSource::Band:  return "band";
        case VizTapSource::Mix:   return "mix";
    }
    return "input";
}

inline std::optional<InputChannelMode> parse_input_channel_mode(std::string_view text) {
    const std::string low = to_lower_ascii(text);
    if (low == "stereo" || low == "lr") return InputChannelMode::Stereo;
    if (low == "left" || low == "l" || low == "ch1") return InputChannelMode::Left;
    if (low == "right" || low == "r" || low == "ch2") return InputChannelMode::Right;
    if (low == "mix" || low == "mono" || low == "sum") return InputChannelMode::Mix;
    return std::nullopt;
}

inline const char * input_channel_mode_name(InputChannelMode mode) noexcept {
    switch (mode) {
        case InputChannelMode::Stereo: return "stereo";
        case InputChannelMode::Left:   return "left";
        case InputChannelMode::Right:  return "right";
        case InputChannelMode::Mix:    return "mix";
    }
    return "stereo";
}

// Target role IDs matching audio.cpp's magenta_realtime_3/session.cpp:
//   masked=-1, bass=0, drums=1, other=2, bass+drums=3,
//   bass+other=4, drums+other=5, bass+drums+other=6
inline std::optional<int32_t> parse_target_role(std::string_view role_str) {
    static constexpr std::array<std::string_view, 8> kRoles = {
        "masked",
        "bass",
        "drums",
        "other",
        "bass+drums",
        "bass+other",
        "drums+other",
        "bass+drums+other",
    };
    const std::string low = to_lower_ascii(role_str);
    for (size_t i = 0; i < kRoles.size(); ++i) {
        if (low == kRoles[i]) {
            return static_cast<int32_t>(i) - 1;
        }
    }
    return std::nullopt;
}

inline const char * target_role_name(int32_t role_code) noexcept {
    static constexpr std::array<const char *, 8> kRoles = {
        "masked",
        "bass",
        "drums",
        "other",
        "bass+drums",
        "bass+other",
        "drums+other",
        "bass+drums+other",
    };
    const int idx = role_code + 1;
    if (idx < 0 || idx >= static_cast<int>(kRoles.size())) {
        return "unknown";
    }
    return kRoles[static_cast<size_t>(idx)];
}

struct ControlValues {
    int32_t target_role = 3;           // default: bass+drums
    float guidance_scale = 1.4f;       // valid [-1.0, 4.0]
    float audio_guidance_scale = 0.6f; // valid [0.0, 2.0]
    float role_guidance_scale = 3.6f;  // valid [-1.0, 4.0]
};

inline bool validate_guidance_scales(float guidance_scale,
                                     float audio_guidance_scale,
                                     float role_guidance_scale) noexcept {
    if (!std::isfinite(guidance_scale) || !std::isfinite(audio_guidance_scale) || !std::isfinite(role_guidance_scale)) {
        return false;
    }
    return guidance_scale >= -1.0f && guidance_scale <= 4.0f &&
           audio_guidance_scale >= 0.0f && audio_guidance_scale <= 2.0f &&
           role_guidance_scale >= -1.0f && role_guidance_scale <= 4.0f;
}

inline std::array<int32_t, 4> encode_mrt3_controls(const ControlValues & v) noexcept {
    const int32_t role = std::clamp(v.target_role, int32_t{-1}, int32_t{6});
    const double g_style = std::clamp(static_cast<double>(v.guidance_scale), -1.0, 4.0);
    const double g_audio = std::clamp(static_cast<double>(v.audio_guidance_scale), 0.0, 2.0);
    const double g_role  = std::clamp(static_cast<double>(v.role_guidance_scale), -1.0, 4.0);

    return {
        role,
        static_cast<int32_t>(std::nearbyint((g_style + 1.0) / 0.2)),
        static_cast<int32_t>(std::nearbyint(g_audio / 0.1)),
        static_cast<int32_t>(std::nearbyint((g_role + 1.0) / 0.2)),
    };
}

inline std::array<int32_t, 12> mask_style_codes(const std::array<int32_t, 12> & raw_style,
                                                int rvq_levels) noexcept {
    std::array<int32_t, 12> out = raw_style;
    const int clamped = std::clamp(rvq_levels, 0, 12);
    for (int i = clamped; i < 12; ++i) {
        out[static_cast<size_t>(i)] = -1;
    }
    return out;
}

// Transparent C1-continuous soft limiter:
// - Linear passthrough for |x| <= 0.95 (zero distortion on normal audio).
// - Smooth tanh saturation into (-1.0, +1.0) above 0.95.
// - Sanitizes NaN / Inf to 0.0f.
inline float soft_limit(float x) noexcept {
    if (!std::isfinite(x)) {
        return 0.0f;
    }
    constexpr float kKnee = 0.95f;
    constexpr float kHeadroom = 1.0f - kKnee;  // 0.05f
    if (x > kKnee) {
        return std::min(1.0f, kKnee + kHeadroom * std::tanh((x - kKnee) / kHeadroom));
    }
    if (x < -kKnee) {
        return std::max(-1.0f, -kKnee - kHeadroom * std::tanh((-x - kKnee) / kHeadroom));
    }
    return x;
}

inline void route_input_frame(float in_l, float in_r,
                              InputChannelMode mode, float input_gain,
                              float & out_l, float & out_r) noexcept {
    if (!std::isfinite(in_l)) in_l = 0.0f;
    if (!std::isfinite(in_r)) in_r = 0.0f;
    switch (mode) {
        case InputChannelMode::Stereo:
            out_l = in_l * input_gain;
            out_r = in_r * input_gain;
            break;
        case InputChannelMode::Left:
            out_l = in_l * input_gain;
            out_r = in_l * input_gain;
            break;
        case InputChannelMode::Right:
            out_l = in_r * input_gain;
            out_r = in_r * input_gain;
            break;
        case InputChannelMode::Mix: {
            const float m = 0.5f * (in_l + in_r) * input_gain;
            out_l = m;
            out_r = m;
            break;
        }
    }
}

inline float linear_to_dbfs(float amp) noexcept {
    if (!std::isfinite(amp) || amp <= 1e-6f) {
        return -120.0f;
    }
    return 20.0f * std::log10(amp);
}

}  // namespace genjam
