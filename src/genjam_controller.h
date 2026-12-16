#pragma once

#include "dsp_analyzer.h"
#include "genjam_types.h"
#include "mrt3_engine.h"
#include "wasapi_audio.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace genjam {

struct JamPreset {
    const char * name;
    const char * description;
    int32_t role;
    const char * style;
    float guidance;
    float audio_guidance;
    float role_guidance;
    int rvq;
};

const std::vector<JamPreset> & builtin_presets();
const JamPreset * find_preset(std::string_view name);

// Locates the GenJam project root (directory containing ui/ or CMakeLists.txt).
std::filesystem::path find_project_root();

// Locates all GGUF models in GenJam/models and sibling ../magenta-rt3-guitar/models.
std::vector<std::filesystem::path> search_model_directories(const std::filesystem::path & project_root);
std::filesystem::path auto_find_model_path(const std::filesystem::path & project_root);

// Opens URL in Microsoft Edge app window (--app=<url>) if installed, falling back to default browser.
void open_url_in_browser(const std::string & url);

struct GenJamConfig {
    bool demo_mode = false;
    OperatingMode initial_mode = OperatingMode::Both;
    VizTapSource initial_viz_tap = VizTapSource::Input;

    EngineConfig engine_config;

    std::string input_query;
    std::string output_query;
    InputChannelMode input_channel = InputChannelMode::Stereo;
    float wet_gain = 1.4f;
    float dry_gain = 0.0f;
    float input_gain = 1.0f;
    bool input_gain_explicit = false;
    int buffer_frames = 2;

    std::string active_preset;
    std::filesystem::path initial_record_wet_path;
    std::filesystem::path initial_record_mix_path;
    std::filesystem::path project_root;
};

struct MeterSnapshot {
    float in_peak_db = -120.0f;
    float in_rms_db = -120.0f;
    float in_smooth_db = -120.0f;
    float in_hold_db = -120.0f;
    std::string in_status = "silent";
    float out_peak_db = -120.0f;
    float out_smooth_db = -120.0f;
    float out_hold_db = -120.0f;
    bool render_primed = false;
};

struct AudioEndpointState {
    int input_index = -1;
    std::string input_id;
    std::string input_name;
    bool input_is_mustang = false;
    int input_native_rate = 48000;

    int output_index = -1;
    std::string output_id;
    std::string output_name;
    int output_native_rate = 48000;

    int buffer_frames = 2;
    bool mustang_auto_gain = false;
    float effective_input_gain = 1.0f;
};

struct RecordingState {
    bool wet_active = false;
    std::string wet_path;
    double wet_seconds = 0.0;

    bool mix_active = false;
    std::string mix_path;
    double mix_seconds = 0.0;
};

struct ReloadResult {
    double load_ms = 0.0;
    double warmup_ms = 0.0;
};

struct ModeSwitchResult {
    OperatingMode mode = OperatingMode::Both;
    VizTapSource viz_tap = VizTapSource::Input;
    bool engine_loaded = false;
    bool booting_engine = false;
};

// Unified GenJam lifecycle & mode controller:
// - Shares one WASAPI audio stream cleanly between the GenJam DSP analyzer and CUDA MRT3 engine
// - Supports VisualizerOnly (0 MB VRAM, 0 GPU compute), MagentaOnly (0 DSP FFT CPU), and Both
// - Supports instant async boot so the Reason rack UI opens in <0.5s while CUDA warms up
class GenJamController {
public:
    explicit GenJamController(const GenJamConfig & config);
    ~GenJamController();

    GenJamController(const GenJamController &) = delete;
    GenJamController & operator=(const GenJamController &) = delete;

    AudioEndpointState resolve_initial_devices();

    // Starts WASAPI audio, DSP worker (if mode uses visualizer), WAV recorder, and
    // loads CUDA MRT3 engine (if mode uses magenta; async by default so UI opens immediately).
    void start(bool async_engine_boot = true);

    void stop();

    // Runtime mode switching (VisualizerOnly | MagentaOnly | Both).
    ModeSwitchResult set_mode(OperatingMode mode, bool unload_gpu = false);

    // Explicitly frees CUDA VRAM (transitions to VisualizerOnly if Magenta was active).
    ModeSwitchResult unload_engine();

    // Switches visualizer audio tap (Input | Band | Mix) cleanly at runtime.
    VizTapSource set_viz_tap(VizTapSource source);

    [[nodiscard]] OperatingMode mode() const noexcept;
    [[nodiscard]] VizTapSource viz_tap() const noexcept;
    [[nodiscard]] bool is_demo_mode() const noexcept;
    [[nodiscard]] bool is_running() const noexcept;
    [[nodiscard]] bool is_reloading() const noexcept;
    [[nodiscard]] bool is_booting_engine() const noexcept;
    [[nodiscard]] bool is_engine_loaded() const noexcept;
    [[nodiscard]] std::string last_error() const;
    [[nodiscard]] bool has_fatal_error() const noexcept;

    [[nodiscard]] AudioDeviceList list_devices() const;
    [[nodiscard]] AudioEndpointState audio_state() const;
    [[nodiscard]] RecordingState recording_state() const;
    [[nodiscard]] std::string active_preset() const;
    [[nodiscard]] MeterSnapshot sample_meters();

    [[nodiscard]] VizTelemetry viz_snapshot() const;
    [[nodiscard]] VizBinaryPacket viz_binary_snapshot() const;

    [[nodiscard]] std::shared_ptr<Mrt3Engine> engine_snapshot() const;
    [[nodiscard]] std::shared_ptr<WasapiAudioEngine> audio_snapshot() const;

    // Live style updates (CPU MusicCoCa; zero GPU stall).
    double set_style_text(const std::string & text,
                          std::optional<bool> use_mapper_override = std::nullopt);
    double set_style_audio_pcm(const std::vector<float> & interleaved,
                               int sample_rate,
                               int channels,
                               const std::string & label);
    double set_style_audio_file(const std::filesystem::path & wav_path, std::string & out_label);
    double set_style_audio_bytes(const std::string & wav_bytes,
                                 const std::string & filename_hint,
                                 std::string & out_label);
    double apply_preset(const std::string & preset_name);

    // Live musical & mixer controls.
    void set_target_role(int32_t role_code);
    void set_guidance_scale(float value);
    void set_audio_guidance_scale(float value);
    void set_role_guidance_scale(float value);
    void set_style_rvq_levels(int levels);
    void set_use_mapper(bool enabled);
    void set_listen_input(bool enabled);
    void set_wet_gain(float gain);
    void set_dry_gain(float gain);
    void set_input_gain(float gain);
    void set_input_channel_mode(InputChannelMode mode);

    void set_sampling_options(std::optional<float> temperature,
                              std::optional<int> top_k,
                              std::optional<uint32_t> seed);
    void request_reset();

    AudioEndpointState switch_audio(std::optional<std::string> input_query,
                                    std::optional<std::string> output_query,
                                    std::optional<int> buffer_frames,
                                    std::optional<InputChannelMode> input_channel);

    RecordingState set_recording(const std::string & target, const std::string & action);

    ReloadResult reload_engine(std::optional<std::filesystem::path> model_path,
                               std::optional<std::string> weight_type,
                               std::optional<std::string> codec_f16_mode,
                               std::optional<int> gpu_threads);

    [[nodiscard]] std::filesystem::path project_root() const;
    [[nodiscard]] std::filesystem::path recordings_dir() const;
    [[nodiscard]] std::vector<std::filesystem::path> model_search_dirs() const;

    [[nodiscard]] std::string build_state_json();
    [[nodiscard]] std::string build_viz_json() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace genjam
