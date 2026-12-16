#include "mrt3_engine.h"

#include "engine/framework/assets/tensor_source.h"
#include "engine/framework/audio/conversion.h"
#include "engine/framework/codecs/spectrostream_codec_runtime.h"
#include "engine/framework/conditioners/musiccoca_runtime.h"
#include "engine/framework/core/execution_context.h"
#include "engine/models/magenta_realtime_3/assets.h"
#include "engine/models/magenta_realtime_3/runtime.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

namespace genjam {
namespace {

void set_process_env(const char * name, const char * value) {
    _putenv_s(name, value);
    SetEnvironmentVariableA(name, value);
}

const char * resolve_spectrostream_f16_env(const std::string & mode) {
    const std::string low = to_lower_ascii(mode);
    if (low == "all" || low == "both") return "all";
    if (low == "decoder" || low == "dec" || low == "1" || low == "on" || low == "true") return "1";
    if (low == "off" || low == "none" || low == "0" || low == "false" || low == "f32") return "0";
    throw std::runtime_error("Invalid codec_f16_mode '" + mode + "' (expected all | decoder | off)");
}

double elapsed_ms(std::chrono::steady_clock::time_point t0,
                  std::chrono::steady_clock::time_point t1) noexcept {
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

}  // namespace

struct Mrt3Engine::Impl {
    explicit Impl(const EngineConfig & cfg) : config(cfg) {
        const auto load_start = std::chrono::steady_clock::now();

        set_process_env("GGML_CUDA_GRAPHS_PRE_AMPERE", "1");
        set_process_env("GGML_CUDA_FORCE_CUBLAS_COMPUTE_32F", "1");
        set_process_env("AUDIOCPP_SPECTROSTREAM_F16", resolve_spectrostream_f16_env(config.codec_f16_mode));

        if (config.model_path.empty()) {
            throw std::runtime_error("Mrt3Engine: model_path is empty");
        }
        if (!std::filesystem::exists(config.model_path)) {
            throw std::runtime_error("Mrt3Engine: model file not found: " + config.model_path.string());
        }

        const auto storage_type = engine::assets::parse_tensor_storage_type(config.weight_type);
        assets = engine::models::magenta_realtime_3::load_magenta_realtime_3_assets(config.model_path);

        engine::core::BackendConfig cpu_cfg;
        cpu_cfg.type = engine::core::BackendType::Cpu;
        cpu_cfg.device = 0;
        if (config.cpu_threads > 0) {
            cpu_cfg.threads = config.cpu_threads;
        } else {
            const unsigned int hw = std::thread::hardware_concurrency();
            cpu_cfg.threads = static_cast<int>(std::max(1u, std::min(4u, hw > 0 ? hw : 4u)));
        }
        cpu_ctx = std::make_unique<engine::core::ExecutionContext>(cpu_cfg);

        musiccoca = std::make_unique<engine::conditioners::MusicCoCaRuntime>(
            *cpu_ctx,
            assets->resources.open_tensor_source("musiccoca"),
            assets->resources.parse_json("musiccoca_config"),
            assets->resources.require_file("musiccoca_tokenizer"));

        controls = config.initial_controls;
        style_rvq_levels = std::clamp(config.style_rvq_levels, 0, 12);
        listen_input = config.listen_input;
        use_mapper = config.use_mapper;
        current_temperature = std::max(0.0f, config.temperature);
        current_top_k = std::clamp(config.top_k, 0, 1024);
        current_seed = config.seed;
        raw_style.fill(-1);

        if (!config.initial_style.empty()) {
            if (!config.use_mapper) {
                (void)encode_style_unlocked(config.initial_style, true, config.seed);
            }
            raw_style = encode_style_unlocked(config.initial_style, config.use_mapper, config.seed);
            style_text = config.initial_style;
            style_source = "text";
            style_ref_name.clear();
        } else {
            (void)encode_style_unlocked("blues rock backing band", true, config.seed);
            raw_style.fill(-1);
            style_text.clear();
            style_source = "masked";
            style_ref_name.clear();
        }

        try {
            (void)musiccoca->embed_audio(std::vector<float>(16000, 0.0f));
            audio_style_ready = true;
        } catch (const std::exception & e) {
            audio_style_ready = false;
            audio_style_init_error = e.what();
        }

        engine::core::BackendConfig gpu_cfg;
        gpu_cfg.type = engine::core::BackendType::Cuda;
        gpu_cfg.device = config.gpu_device;
        gpu_cfg.threads = std::max(1, config.gpu_threads);
        gpu_ctx = std::make_unique<engine::core::ExecutionContext>(gpu_cfg);

        decoder = std::make_unique<engine::models::magenta_realtime_3::AccompanimentRuntime>(
            *gpu_ctx, assets, storage_type);
        codec = std::make_unique<engine::codecs::SpectroStreamCodecRuntime>(
            *gpu_ctx, assets->weights);

        assets->weights->release_storage();

        const auto load_end = std::chrono::steady_clock::now();
        load_ms = elapsed_ms(load_start, load_end);

        const auto warm_start = std::chrono::steady_clock::now();
        sampling.temperature = std::max(0.0f, config.temperature);
        sampling.top_k = std::clamp(config.top_k, 0, 1024);
        sampling.seed = config.seed;

        codec->reset();
        decoder->reset(sampling);

        enc_input.assign(kFrameFloats, 0.0f);
        const auto active_style = mask_style_codes(raw_style, style_rvq_levels);
        const auto encoded_controls = encode_mrt3_controls(controls);
        std::array<int32_t, 8> fallback_masked{};
        fallback_masked.fill(-1);

        for (int cycle = 0; cycle < 3; ++cycle) {
            const auto enc_frames = codec->encode(enc_input);
            const auto & audio_codes = enc_frames.empty() ? fallback_masked : enc_frames.back();
            const auto out_codes = decoder->step(active_style, audio_codes, encoded_controls);
            (void)codec->decode({out_codes});
        }

        codec->reset();
        decoder->reset(sampling);
        encoder_primed = false;

        const auto warm_end = std::chrono::steady_clock::now();
        warmup_ms = elapsed_ms(warm_start, warm_end);
    }

    std::array<int32_t, 12> encode_style_unlocked(const std::string & text, bool mapper, uint32_t seed) {
        std::vector<float> embedding = musiccoca->embed_text(text);
        if (mapper) {
            embedding = musiccoca->map_text(embedding, seed);
        }
        float squared_norm = 0.0f;
        for (float v : embedding) {
            squared_norm += v * v;
        }
        const float norm = std::sqrt(squared_norm);
        if (norm > 0.0f) {
            for (float & v : embedding) {
                v /= norm;
            }
        }
        return musiccoca->quantize(embedding);
    }

    bool process_frame(const float * stereo_1920,
                       std::vector<float> & out_stereo,
                       FrameTiming * out_timing) {
        out_stereo.clear();

        std::array<int32_t, 12> active_style{};
        std::array<int32_t, 4> encoded_controls{};
        bool do_listen = true;
        bool do_reset = false;
        bool do_sampling_update = false;
        engine::models::magenta_realtime_3::SamplingOptions new_sampling{};
        {
            std::lock_guard<std::mutex> lock(params_mutex);
            active_style = mask_style_codes(raw_style, style_rvq_levels);
            encoded_controls = encode_mrt3_controls(controls);
            do_listen = listen_input;
            do_reset = reset_requested;
            reset_requested = false;
            do_sampling_update = sampling_update_requested;
            if (do_sampling_update) {
                new_sampling = pending_sampling;
                sampling_update_requested = false;
            }
        }

        if (do_sampling_update) {
            sampling = new_sampling;
        }

        if (do_reset) {
            codec->reset();
            decoder->reset(sampling);
            encoder_primed = false;
        } else if (do_sampling_update) {
            decoder->reset(sampling);
        }

        FrameTiming timing{};

        if (do_listen) {
            if (stereo_1920 != nullptr) {
                std::copy(stereo_1920, stereo_1920 + kFrameFloats, enc_input.begin());
            } else {
                std::fill(enc_input.begin(), enc_input.end(), 0.0f);
            }

            const auto t0 = std::chrono::steady_clock::now();
            const auto encoded_frames = codec->encode(enc_input);
            const auto t1 = std::chrono::steady_clock::now();
            timing.enc_ms = elapsed_ms(t0, t1);

            for (const auto & audio_codes : encoded_frames) {
                if (!encoder_primed) {
                    encoder_primed = true;
                    continue;
                }

                const auto t2 = std::chrono::steady_clock::now();
                const auto out_codes = decoder->step(active_style, audio_codes, encoded_controls);
                const auto t3 = std::chrono::steady_clock::now();
                auto decoded = codec->decode({out_codes});
                const auto t4 = std::chrono::steady_clock::now();

                timing.tf_ms += elapsed_ms(t2, t3);
                timing.dec_ms += elapsed_ms(t3, t4);

                for (float & v : decoded) {
                    v = soft_limit(v * 0.5f);
                }
                out_stereo.insert(out_stereo.end(), decoded.begin(), decoded.end());
            }
        } else {
            std::array<int32_t, 8> masked{};
            masked.fill(-1);

            const auto t2 = std::chrono::steady_clock::now();
            const auto out_codes = decoder->step(active_style, masked, encoded_controls);
            const auto t3 = std::chrono::steady_clock::now();
            auto decoded = codec->decode({out_codes});
            const auto t4 = std::chrono::steady_clock::now();

            timing.enc_ms = 0.0;
            timing.tf_ms = elapsed_ms(t2, t3);
            timing.dec_ms = elapsed_ms(t3, t4);

            for (float & v : decoded) {
                v = soft_limit(v * 0.5f);
            }
            out_stereo = std::move(decoded);
        }

        if (out_stereo.empty()) {
            return false;
        }

        timing.total_ms = timing.enc_ms + timing.tf_ms + timing.dec_ms;
        if (out_timing != nullptr) {
            *out_timing = timing;
        }

        {
            std::lock_guard<std::mutex> lock(stats_mutex);
            if (rolling_count < kRollingCap) {
                rolling_timings[(rolling_head + rolling_count) % kRollingCap] = timing;
                ++rolling_count;
            } else {
                rolling_timings[rolling_head] = timing;
                rolling_head = (rolling_head + 1) % kRollingCap;
            }
        }
        total_frames_count.fetch_add(1, std::memory_order_relaxed);
        return true;
    }

    EngineConfig config;
    std::shared_ptr<const engine::models::magenta_realtime_3::MagentaAssets> assets;
    std::unique_ptr<engine::core::ExecutionContext> cpu_ctx;
    std::unique_ptr<engine::core::ExecutionContext> gpu_ctx;
    std::unique_ptr<engine::conditioners::MusicCoCaRuntime> musiccoca;
    std::unique_ptr<engine::models::magenta_realtime_3::AccompanimentRuntime> decoder;
    std::unique_ptr<engine::codecs::SpectroStreamCodecRuntime> codec;

    engine::models::magenta_realtime_3::SamplingOptions sampling{};
    std::vector<float> enc_input;
    bool encoder_primed = false;
    bool audio_style_ready = false;
    std::string audio_style_init_error;

    double load_ms = 0.0;
    double warmup_ms = 0.0;

    mutable std::mutex musiccoca_mutex;
    mutable std::mutex params_mutex;
    std::string style_text;
    std::string style_source = "text";
    std::string style_ref_name;
    bool use_mapper = true;
    std::array<int32_t, 12> raw_style{};
    ControlValues controls{};
    int style_rvq_levels = 6;
    bool listen_input = true;
    bool reset_requested = false;
    bool sampling_update_requested = false;
    engine::models::magenta_realtime_3::SamplingOptions pending_sampling{};
    float current_temperature = 1.0f;
    int current_top_k = 30;
    uint32_t current_seed = 0;
    uint64_t style_generation = 0;

    static constexpr size_t kRollingCap = 250;
    mutable std::mutex stats_mutex;
    std::array<FrameTiming, kRollingCap> rolling_timings{};
    size_t rolling_head = 0;
    size_t rolling_count = 0;
    std::atomic<uint64_t> total_frames_count{0};
};

Mrt3Engine::Mrt3Engine(const EngineConfig & config)
    : impl_(std::make_unique<Impl>(config)) {}

Mrt3Engine::~Mrt3Engine() = default;

bool Mrt3Engine::process_frame(const float * stereo_1920,
                               std::vector<float> & out_stereo,
                               FrameTiming * out_timing) {
    return impl_->process_frame(stereo_1920, out_stereo, out_timing);
}

double Mrt3Engine::set_style_text(const std::string & text,
                                  std::optional<bool> use_mapper_override) {
    const auto t0 = std::chrono::steady_clock::now();
    bool effective_use_mapper = true;
    uint32_t effective_seed = 0;
    uint64_t my_gen = 0;

    {
        std::lock_guard<std::mutex> lock(impl_->params_mutex);
        if (use_mapper_override.has_value()) {
            impl_->use_mapper = *use_mapper_override;
        }
        my_gen = ++impl_->style_generation;
        if (text.empty()) {
            impl_->raw_style.fill(-1);
            impl_->style_text.clear();
            impl_->style_source = "masked";
            impl_->style_ref_name.clear();
            return 0.0;
        }
        effective_use_mapper = impl_->use_mapper;
        effective_seed = impl_->current_seed;
    }

    std::array<int32_t, 12> new_codes{};
    {
        std::lock_guard<std::mutex> mlock(impl_->musiccoca_mutex);
        new_codes = impl_->encode_style_unlocked(text, effective_use_mapper, effective_seed);
    }

    {
        std::lock_guard<std::mutex> plock(impl_->params_mutex);
        if (impl_->style_generation == my_gen) {
            impl_->raw_style = new_codes;
            impl_->style_text = text;
            impl_->style_source = "text";
            impl_->style_ref_name.clear();
        }
    }

    return elapsed_ms(t0, std::chrono::steady_clock::now());
}

double Mrt3Engine::set_style_audio_pcm(const std::vector<float> & interleaved,
                                       int sample_rate,
                                       int channels,
                                       const std::string & label) {
    if (!impl_->audio_style_ready) {
        throw std::runtime_error(
            "Audio style reference is not available for this model" +
            (impl_->audio_style_init_error.empty() ? std::string() : (": " + impl_->audio_style_init_error)));
    }
    if (interleaved.empty()) {
        throw std::runtime_error("Audio style reference PCM is empty");
    }
    if (sample_rate <= 0 || channels <= 0) {
        throw std::runtime_error("Audio style reference requires positive sample_rate and channels");
    }
    if (interleaved.size() % static_cast<size_t>(channels) != 0) {
        throw std::runtime_error("Audio style reference sample count must be divisible by channels");
    }

    const auto t0 = std::chrono::steady_clock::now();

    std::vector<float> sanitized = interleaved;
    for (float & v : sanitized) {
        if (!std::isfinite(v)) v = 0.0f;
    }

    const std::vector<float> mono_16k =
        engine::audio::convert_interleaved_audio_to_mono_torchaudio_sinc_hann_resampled(
            sanitized, sample_rate, channels, 16000);
    if (mono_16k.empty()) {
        throw std::runtime_error("Audio style reference produced zero resampled samples");
    }

    uint64_t my_gen = 0;
    {
        std::lock_guard<std::mutex> plock(impl_->params_mutex);
        my_gen = ++impl_->style_generation;
    }

    std::array<int32_t, 12> new_codes{};
    {
        std::lock_guard<std::mutex> mlock(impl_->musiccoca_mutex);
        std::vector<float> embedding = impl_->musiccoca->embed_audio(mono_16k);
        float squared_norm = 0.0f;
        for (float v : embedding) {
            squared_norm += v * v;
        }
        const float norm = std::sqrt(squared_norm);
        if (norm > 0.0f) {
            for (float & v : embedding) {
                v /= norm;
            }
        }
        new_codes = impl_->musiccoca->quantize(embedding);
    }

    {
        std::lock_guard<std::mutex> plock(impl_->params_mutex);
        if (impl_->style_generation == my_gen) {
            impl_->raw_style = new_codes;
            impl_->style_source = "audio";
            impl_->style_ref_name = label.empty() ? "reference.wav" : label;
        }
    }

    return elapsed_ms(t0, std::chrono::steady_clock::now());
}

void Mrt3Engine::set_use_mapper(bool enabled) {
    std::string text_to_reencode;
    uint32_t seed_snapshot = 0;
    uint64_t my_gen = 0;
    {
        std::lock_guard<std::mutex> lock(impl_->params_mutex);
        const bool changed = (impl_->use_mapper != enabled);
        impl_->use_mapper = enabled;
        if (changed && impl_->style_source == "text" && !impl_->style_text.empty()) {
            text_to_reencode = impl_->style_text;
            seed_snapshot = impl_->current_seed;
            my_gen = ++impl_->style_generation;
        }
    }

    if (!text_to_reencode.empty()) {
        std::array<int32_t, 12> new_codes{};
        {
            std::lock_guard<std::mutex> mlock(impl_->musiccoca_mutex);
            new_codes = impl_->encode_style_unlocked(text_to_reencode, enabled, seed_snapshot);
        }
        std::lock_guard<std::mutex> plock(impl_->params_mutex);
        if (impl_->style_generation == my_gen) {
            impl_->raw_style = new_codes;
        }
    }
}

void Mrt3Engine::set_sampling_options(float temperature, int top_k, uint32_t seed) {
    if (!std::isfinite(temperature) || temperature < 0.0f) {
        throw std::runtime_error("Sampling temperature must be finite and >= 0");
    }
    const int clamped_top_k = std::clamp(top_k, 0, 1024);

    std::lock_guard<std::mutex> lock(impl_->params_mutex);
    impl_->pending_sampling.temperature = temperature;
    impl_->pending_sampling.top_k = clamped_top_k;
    impl_->pending_sampling.seed = seed;
    impl_->current_temperature = temperature;
    impl_->current_top_k = clamped_top_k;
    impl_->current_seed = seed;
    impl_->sampling_update_requested = true;
}

void Mrt3Engine::set_target_role(int32_t role_code) {
    std::lock_guard<std::mutex> lock(impl_->params_mutex);
    impl_->controls.target_role = std::clamp(role_code, int32_t{-1}, int32_t{6});
}

void Mrt3Engine::set_guidance_scale(float value) {
    std::lock_guard<std::mutex> lock(impl_->params_mutex);
    impl_->controls.guidance_scale = std::clamp(value, -1.0f, 4.0f);
}

void Mrt3Engine::set_audio_guidance_scale(float value) {
    std::lock_guard<std::mutex> lock(impl_->params_mutex);
    impl_->controls.audio_guidance_scale = std::clamp(value, 0.0f, 2.0f);
}

void Mrt3Engine::set_role_guidance_scale(float value) {
    std::lock_guard<std::mutex> lock(impl_->params_mutex);
    impl_->controls.role_guidance_scale = std::clamp(value, -1.0f, 4.0f);
}

void Mrt3Engine::set_style_rvq_levels(int levels) {
    std::lock_guard<std::mutex> lock(impl_->params_mutex);
    impl_->style_rvq_levels = std::clamp(levels, 0, 12);
}

void Mrt3Engine::set_listen_input(bool enabled) {
    std::lock_guard<std::mutex> lock(impl_->params_mutex);
    impl_->listen_input = enabled;
}

void Mrt3Engine::request_reset() {
    std::lock_guard<std::mutex> lock(impl_->params_mutex);
    impl_->reset_requested = true;
}

LiveEngineState Mrt3Engine::live_state() const {
    std::lock_guard<std::mutex> lock(impl_->params_mutex);
    LiveEngineState s;
    s.style_text = impl_->style_text;
    s.style_source = impl_->style_source;
    s.style_ref_name = impl_->style_ref_name;
    s.use_mapper = impl_->use_mapper;
    s.controls = impl_->controls;
    s.style_rvq_levels = impl_->style_rvq_levels;
    s.listen_input = impl_->listen_input;
    s.temperature = impl_->current_temperature;
    s.top_k = impl_->current_top_k;
    s.seed = impl_->current_seed;
    s.model_path = impl_->config.model_path.string();
    s.weight_type = impl_->config.weight_type;
    s.codec_f16_mode = impl_->config.codec_f16_mode;
    s.gpu_threads = impl_->config.gpu_threads;
    s.active_style = mask_style_codes(impl_->raw_style, impl_->style_rvq_levels);
    return s;
}

uint64_t Mrt3Engine::total_frames_processed() const noexcept {
    return impl_->total_frames_count.load(std::memory_order_relaxed);
}

TimingSummary Mrt3Engine::rolling_timing_summary() const {
    std::array<double, Impl::kRollingCap> totals{};
    size_t count = 0;
    double sum_enc = 0.0;
    double sum_tf = 0.0;
    double sum_dec = 0.0;
    double sum_tot = 0.0;

    {
        std::lock_guard<std::mutex> lock(impl_->stats_mutex);
        count = impl_->rolling_count;
        for (size_t i = 0; i < count; ++i) {
            const FrameTiming & t = impl_->rolling_timings[(impl_->rolling_head + i) % Impl::kRollingCap];
            sum_enc += t.enc_ms;
            sum_tf += t.tf_ms;
            sum_dec += t.dec_ms;
            sum_tot += t.total_ms;
            totals[i] = t.total_ms;
        }
    }

    TimingSummary s;
    s.total_frames = count;
    if (count == 0) {
        return s;
    }

    std::sort(totals.begin(), totals.begin() + static_cast<std::ptrdiff_t>(count));
    const double inv_n = 1.0 / static_cast<double>(count);
    s.enc_avg_ms = sum_enc * inv_n;
    s.tf_avg_ms = sum_tf * inv_n;
    s.dec_avg_ms = sum_dec * inv_n;
    s.total_avg_ms = sum_tot * inv_n;
    s.total_p50_ms = totals[count / 2];
    const size_t p95_idx = std::min(
        count - 1,
        static_cast<size_t>(std::ceil(0.95 * static_cast<double>(count))) - 1);
    s.total_p95_ms = totals[p95_idx];
    s.total_max_ms = totals[count - 1];
    s.rtf = s.total_avg_ms / kFrameDurationMs;
    return s;
}

VramInfo Mrt3Engine::vram_info() const {
    VramInfo info;
    if (impl_->gpu_ctx) {
        const auto snap = impl_->gpu_ctx->memory_snapshot();
        info.available = snap.available;
        if (snap.available) {
            constexpr double kMiB = 1024.0 * 1024.0;
            info.used_mb = static_cast<double>(snap.used_bytes) / kMiB;
            info.total_mb = static_cast<double>(snap.total_bytes) / kMiB;
            info.free_mb = static_cast<double>(snap.free_bytes) / kMiB;
        }
    }
    return info;
}

double Mrt3Engine::load_time_ms() const noexcept { return impl_->load_ms; }
double Mrt3Engine::warmup_time_ms() const noexcept { return impl_->warmup_ms; }

}  // namespace genjam
