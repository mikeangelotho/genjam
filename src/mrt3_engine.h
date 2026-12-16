#pragma once

#include "genjam_types.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace genjam {

struct EngineConfig {
    std::filesystem::path model_path;
    std::string weight_type = "native";
    std::string codec_f16_mode = "decoder";
    int gpu_device = 0;
    int gpu_threads = 6;
    int cpu_threads = 0;

    std::string initial_style = "blues rock backing band";
    bool use_mapper = true;
    ControlValues initial_controls{};
    int style_rvq_levels = 6;
    bool listen_input = true;

    float temperature = 1.0f;
    int top_k = 30;
    uint32_t seed = 0;
};

struct FrameTiming {
    double enc_ms = 0.0;
    double tf_ms = 0.0;
    double dec_ms = 0.0;
    double total_ms = 0.0;
};

struct TimingSummary {
    uint64_t total_frames = 0;
    double enc_avg_ms = 0.0;
    double tf_avg_ms = 0.0;
    double dec_avg_ms = 0.0;
    double total_avg_ms = 0.0;
    double total_p50_ms = 0.0;
    double total_p95_ms = 0.0;
    double total_max_ms = 0.0;
    double rtf = 0.0;
};

struct VramInfo {
    bool available = false;
    double used_mb = 0.0;
    double total_mb = 0.0;
    double free_mb = 0.0;
};

struct LiveEngineState {
    std::string style_text;
    std::string style_source = "text";  // "text", "audio", or "masked"
    std::string style_ref_name;
    bool use_mapper = true;
    ControlValues controls{};
    int style_rvq_levels = 6;
    bool listen_input = true;
    float temperature = 1.0f;
    int top_k = 30;
    uint32_t seed = 0;
    std::string model_path;
    std::string weight_type;
    std::string codec_f16_mode;
    int gpu_threads = 6;
    std::array<int32_t, 12> active_style{};
};

class Mrt3Engine {
public:
    explicit Mrt3Engine(const EngineConfig & config);
    ~Mrt3Engine();

    Mrt3Engine(const Mrt3Engine &) = delete;
    Mrt3Engine & operator=(const Mrt3Engine &) = delete;

    bool process_frame(const float * stereo_1920,
                       std::vector<float> & out_stereo,
                       FrameTiming * out_timing = nullptr);

    double set_style_text(const std::string & text,
                          std::optional<bool> use_mapper_override = std::nullopt);

    double set_style_audio_pcm(const std::vector<float> & interleaved,
                               int sample_rate,
                               int channels,
                               const std::string & label);

    void set_use_mapper(bool enabled);
    void set_sampling_options(float temperature, int top_k, uint32_t seed);

    void set_target_role(int32_t role_code);
    void set_guidance_scale(float value);
    void set_audio_guidance_scale(float value);
    void set_role_guidance_scale(float value);
    void set_style_rvq_levels(int levels);
    void set_listen_input(bool enabled);
    void request_reset();

    [[nodiscard]] LiveEngineState live_state() const;
    [[nodiscard]] TimingSummary rolling_timing_summary() const;
    [[nodiscard]] uint64_t total_frames_processed() const noexcept;
    [[nodiscard]] VramInfo vram_info() const;
    [[nodiscard]] double load_time_ms() const noexcept;
    [[nodiscard]] double warmup_time_ms() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace genjam
