#include "genjam_controller.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <cJSON.h>
#include <windows.h>
#include <shellapi.h>

#include "demo_synth.h"
#include "spsc_ring_buffer.h"
#include "wav_io.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace genjam {
namespace {

constexpr size_t kMaxWavUploadBytes = 64ULL * 1024ULL * 1024ULL;

std::filesystem::path get_executable_dir() {
    wchar_t buf[MAX_PATH] = {};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return std::filesystem::current_path();
    }
    return std::filesystem::path(buf).parent_path();
}

std::string sanitize_filename_label(const std::string & raw) {
    std::string decoded;
    decoded.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == '%' && i + 2 < raw.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
                if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
                return -1;
            };
            const int hi = hex(raw[i + 1]);
            const int lo = hex(raw[i + 2]);
            if (hi >= 0 && lo >= 0) {
                decoded.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        decoded.push_back(raw[i]);
    }

    const size_t slash = decoded.find_last_of("/\\");
    std::string base = (slash != std::string::npos) ? decoded.substr(slash + 1) : decoded;
    std::string clean;
    clean.reserve(base.size());
    for (unsigned char c : base) {
        if (c >= 32 && c != 127) {
            clean.push_back(static_cast<char>(c));
        }
    }
    return clean.empty() ? std::string("reference.wav") : clean;
}

double safe_json_number(double v, double fallback = 0.0) noexcept {
    return std::isfinite(v) ? v : fallback;
}

double round_decimals(double v, double scale) noexcept {
    if (!std::isfinite(v)) return 0.0;
    return std::round(v * scale) / scale;
}

std::string format_timestamp_now() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_local{};
    localtime_s(&tm_local, &tt);
    std::ostringstream oss;
    oss << std::put_time(&tm_local, "%Y%m%d_%H%M%S");
    return oss.str();
}

std::filesystem::path make_unique_wav_path(const std::filesystem::path & dir,
                                           const std::string & prefix,
                                           const std::string & timestamp) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::filesystem::path candidate = dir / (prefix + "_" + timestamp + ".wav");
    int suffix = 1;
    while (std::filesystem::exists(candidate, ec) && suffix < 1000) {
        candidate = dir / (prefix + "_" + timestamp + "_" + std::to_string(suffix++) + ".wav");
    }
    return candidate;
}

std::string normalize_codec_f16_mode(const std::string & mode) {
    const std::string low = to_lower_ascii(mode);
    if (low == "all" || low == "both") return "all";
    if (low == "decoder" || low == "dec" || low == "1" || low == "on" || low == "true") return "decoder";
    if (low == "off" || low == "none" || low == "0" || low == "false" || low == "f32") return "off";
    throw std::runtime_error("Invalid codec_f16_mode '" + mode + "' (expected decoder | all | off)");
}

std::string normalize_weight_type(const std::string & wt) {
    const std::string low = to_lower_ascii(wt);
    if (low == "native" || low == "q8_0" || low == "q4_k" || low == "q4_0" || low == "f16") {
        return low;
    }
    throw std::runtime_error("Invalid weight_type '" + wt + "' (expected native | q8_0 | q4_k | q4_0 | f16)");
}

struct JsonDeleter {
    void operator()(cJSON * p) const noexcept {
        if (p) cJSON_Delete(p);
    }
};
using JsonPtr = std::unique_ptr<cJSON, JsonDeleter>;

std::string dump_json(const cJSON * obj) {
    if (!obj) return "{}";
    char * raw = cJSON_PrintUnformatted(obj);
    if (!raw) return "{}";
    std::string out(raw);
    cJSON_free(raw);
    return out;
}

void add_audio_state_object(cJSON * parent, const char * key, const AudioEndpointState & a) {
    cJSON * obj = cJSON_AddObjectToObject(parent, key);
    cJSON_AddNumberToObject(obj, "input_index", a.input_index);
    cJSON_AddStringToObject(obj, "input_name", a.input_name.c_str());
    cJSON_AddBoolToObject(obj, "input_is_mustang", a.input_is_mustang ? 1 : 0);
    cJSON_AddNumberToObject(obj, "input_native_rate", a.input_native_rate);
    cJSON_AddNumberToObject(obj, "output_index", a.output_index);
    cJSON_AddStringToObject(obj, "output_name", a.output_name.c_str());
    cJSON_AddNumberToObject(obj, "output_native_rate", a.output_native_rate);
}

void add_recording_state_object(cJSON * parent, const char * key, const RecordingState & r) {
    cJSON * obj = cJSON_AddObjectToObject(parent, key);
    cJSON_AddBoolToObject(obj, "wet_active", r.wet_active ? 1 : 0);
    cJSON_AddStringToObject(obj, "wet_path", r.wet_path.c_str());
    cJSON_AddNumberToObject(obj, "wet_seconds", round_decimals(r.wet_seconds, 100.0));
    cJSON_AddBoolToObject(obj, "mix_active", r.mix_active ? 1 : 0);
    cJSON_AddStringToObject(obj, "mix_path", r.mix_path.c_str());
    cJSON_AddNumberToObject(obj, "mix_seconds", round_decimals(r.mix_seconds, 100.0));
}

struct CachedAudioRef {
    std::vector<float> samples;
    int sample_rate = 0;
    int channels = 0;
    std::string label;
};

void atomic_max_store(std::atomic<float> & target, float value) noexcept {
    float cur = target.load(std::memory_order_relaxed);
    while (value > cur && !target.compare_exchange_weak(cur, value, std::memory_order_relaxed)) {
    }
}

AudioDeviceList make_demo_device_list() {
    AudioDeviceList list;
    list.capture = {
        {"demo-mustang-lt25", "Fender Mustang LT25 (USB Audio)", true, true, 48000, 2, true},
        {"demo-scarlett-cap", "Focusrite Scarlett 2i2 (USB)", true, false, 48000, 2, false},
    };
    list.render = {
        {"demo-scarlett-2i2", "Focusrite Scarlett 2i2 (USB)", false, true, 48000, 2, false},
        {"demo-studio-monitors", "Studio Monitors (WASAPI)", false, false, 48000, 2, false},
    };
    return list;
}

VramInfo make_demo_vram(bool loaded) noexcept {
    if (!loaded) {
        return VramInfo{};
    }
    VramInfo v;
    v.available = true;
    v.used_mb = 2940.0;
    v.total_mb = 8192.0;
    v.free_mb = 5252.0;
    return v;
}

TimingSummary make_demo_timing(uint64_t frame_num, bool listen_input) noexcept {
    const double n = static_cast<double>(frame_num);
    const double enc = listen_input
        ? (2.10 + 0.14 * std::sin(n * 0.23) + 0.08 * std::cos(n * 0.61))
        : 0.0;
    const double tf = 11.80 + 0.42 * std::sin(n * 0.17) + 0.24 * std::cos(n * 0.43);
    const double dec = 2.60 + 0.16 * std::sin(n * 0.29) + 0.09 * std::cos(n * 0.53);
    const double avg = enc + tf + dec;

    TimingSummary s;
    s.total_frames = frame_num;
    s.enc_avg_ms = enc;
    s.tf_avg_ms = tf;
    s.dec_avg_ms = dec;
    s.total_avg_ms = avg;
    s.total_p50_ms = std::max(0.0, avg - 0.18);
    s.total_p95_ms = avg + 2.30;
    s.total_max_ms = avg + 3.90;
    s.rtf = avg / kFrameDurationMs;
    return s;
}

}  // namespace

const std::vector<JamPreset> & builtin_presets() {
    static const std::vector<JamPreset> kPresets = {
        {"lofi",      "Lo-fi hip hop beat + bass (great for guitar chords)",        3, "lo-fi hip hop beat",                               1.6f, 0.35f, 3.6f, 6},
        {"lofi-keys", "Lo-fi hip hop beat + Rhodes keys + bass (great for leads)",  6, "lo-fi hip hop",                                    1.4f, 0.40f, 3.6f, 6},
        {"blues",     "Blues rock bass + drums",                                    3, "blues rock backing band",                          1.4f, 0.60f, 3.6f, 6},
        {"funk",      "Tight funk bass + drums groove",                             3, "funk groove bass and drums",                       1.6f, 0.50f, 3.6f, 6},
        {"jazz",      "Warm jazz trio (piano + bass + brushed drums)",              6, "warm jazz trio piano bass brushed drums",          1.5f, 0.50f, 3.6f, 6},
        {"piano",     "Solo acoustic grand piano accompaniment",                    2, "warm acoustic grand piano",                        1.8f, 0.50f, 3.8f, 6},
        {"rhodes",    "Neo-soul Fender Rhodes + drums",                             5, "neo-soul Fender Rhodes electric piano and drums",  1.6f, 0.45f, 3.6f, 6},
        {"synth",     "Warm analog synth pads + synth bass",                        4, "warm analog synthwave pads and synth bass",        1.8f, 0.45f, 3.6f, 6},
        {"rock",      "Classic rock drums + electric bass",                         3, "classic rock drums and electric bass",             1.5f, 0.60f, 3.6f, 6},
        {"drums",     "Drums only (tight acoustic drum groove)",                    1, "tight acoustic drum groove",                       1.5f, 0.50f, 3.8f, 6},
    };
    return kPresets;
}

const JamPreset * find_preset(std::string_view name) {
    const std::string low = to_lower_ascii(name);
    for (const auto & p : builtin_presets()) {
        if (low == p.name) {
            return &p;
        }
    }
    return nullptr;
}

std::filesystem::path find_project_root() {
    const auto exe_dir = get_executable_dir();
    const auto cwd = std::filesystem::current_path();
    const std::vector<std::filesystem::path> candidates = {
        cwd,
        cwd.parent_path(),
        cwd.parent_path().parent_path(),
        exe_dir,
        exe_dir.parent_path(),
        exe_dir.parent_path().parent_path(),
        exe_dir.parent_path().parent_path().parent_path(),
    };
    for (const auto & base : candidates) {
        if (base.empty()) continue;
        std::error_code ec;
        if (std::filesystem::is_regular_file(base / "ui" / "index.html", ec)) {
            return std::filesystem::weakly_canonical(base, ec);
        }
    }
    return cwd;
}

std::vector<std::filesystem::path> search_model_directories(const std::filesystem::path & project_root) {
    std::vector<std::filesystem::path> dirs;
    std::vector<std::filesystem::path> candidates;
    if (const char * env_dir = std::getenv("GENJAM_MODELS_DIR"); env_dir != nullptr && env_dir[0] != '\0') {
        candidates.emplace_back(env_dir);
    }
    candidates.push_back(project_root / "models");
    candidates.push_back(project_root.parent_path() / "models");
    candidates.push_back(project_root.parent_path() / "magenta-rt3-guitar" / "models");

    std::error_code ec;
    for (const auto & c : candidates) {
        if (c.empty() || !std::filesystem::is_directory(c, ec)) continue;
        const auto canon = std::filesystem::weakly_canonical(c, ec);
        const auto & final_p = canon.empty() ? c : canon;
        bool dup = false;
        for (const auto & existing : dirs) {
            if (to_lower_ascii(existing.string()) == to_lower_ascii(final_p.string())) {
                dup = true;
                break;
            }
        }
        if (!dup) {
            dirs.push_back(final_p);
        }
    }
    return dirs;
}

std::filesystem::path auto_find_model_path(const std::filesystem::path & project_root) {
    const auto dirs = search_model_directories(project_root);
    const std::vector<std::string> names = {
        "magenta-rt3-base-q4_k.gguf",
        "magenta-rt3-base-q4_0.gguf",
        "magenta-rt3-base-q8_0.gguf",
    };
    std::error_code ec;
    for (const auto & name : names) {
        for (const auto & dir : dirs) {
            const auto candidate = dir / name;
            if (std::filesystem::is_regular_file(candidate, ec)) {
                return std::filesystem::weakly_canonical(candidate, ec);
            }
        }
    }
    // Fallback: any .gguf in search dirs
    for (const auto & dir : dirs) {
        for (const auto & de : std::filesystem::directory_iterator(dir, ec)) {
            if (de.is_regular_file(ec) && to_lower_ascii(de.path().extension().string()) == ".gguf") {
                return std::filesystem::weakly_canonical(de.path(), ec);
            }
        }
    }
    return {};
}

void open_url_in_browser(const std::string & url) {
    const char * edge_candidates[] = {
        "C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe",
        "C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe",
    };
    for (const char * edge_path : edge_candidates) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(edge_path, ec)) {
            const std::string args = "--app=" + url;
            const HINSTANCE res = ShellExecuteA(nullptr, "open", edge_path, args.c_str(), nullptr, SW_SHOWNORMAL);
            if (reinterpret_cast<intptr_t>(res) > 32) {
                return;
            }
        }
    }
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

// ===========================================================================
// GenJamController::Impl
// ===========================================================================
struct GenJamController::Impl {
    explicit Impl(const GenJamConfig & cfg)
        : config(cfg),
          active_mode(static_cast<int>(cfg.initial_mode)),
          active_viz_tap(static_cast<int>(cfg.initial_viz_tap)),
          capture_ring(32768),
          render_ring(32768),
          record_wet_ring(262144),
          record_mix_ring(262144),
          viz_input_ring(32768),
          viz_render_ring(32768),
          dsp_analyzer(kSampleRate) {
        if (config.project_root.empty()) {
            config.project_root = find_project_root();
        }
        if (!config.demo_mode && config.engine_config.model_path.empty()) {
            config.engine_config.model_path = auto_find_model_path(config.project_root);
        }
        if (cfg.initial_mode == OperatingMode::VisualizerOnly && cfg.initial_viz_tap == VizTapSource::Band) {
            active_viz_tap.store(static_cast<int>(VizTapSource::Input), std::memory_order_relaxed);
        }

        active_preset_name = config.active_preset;
        cached_live_state.style_text = config.engine_config.initial_style;
        cached_live_state.style_source = config.engine_config.initial_style.empty() ? "masked" : "text";
        cached_live_state.use_mapper = config.engine_config.use_mapper;
        cached_live_state.controls = config.engine_config.initial_controls;
        cached_live_state.style_rvq_levels = config.engine_config.style_rvq_levels;
        cached_live_state.listen_input = config.engine_config.listen_input;
        cached_live_state.temperature = config.engine_config.temperature;
        cached_live_state.top_k = config.engine_config.top_k;
        cached_live_state.seed = config.engine_config.seed;
        cached_live_state.model_path = config.engine_config.model_path.string();
        cached_live_state.weight_type = config.engine_config.weight_type;
        cached_live_state.codec_f16_mode = config.engine_config.codec_f16_mode;
        cached_live_state.gpu_threads = config.engine_config.gpu_threads;

        if (config.demo_mode) {
            if (cached_live_state.model_path.empty()) {
                cached_live_state.model_path = "models/magenta-rt3-base-q4_k.gguf";
            }
            if (active_preset_name.empty() && cached_live_state.style_text == "blues rock backing band") {
                if (const JamPreset * p = find_preset("funk")) {
                    active_preset_name = p->name;
                    cached_live_state.controls = {p->role, p->guidance, p->audio_guidance, p->role_guidance};
                    cached_live_state.style_rvq_levels = p->rvq;
                    cached_live_state.style_text = p->style;
                    cached_live_state.style_source = "text";
                }
            }
            cached_load_ms = 1420.0;
            cached_warmup_ms = 310.0;
        }

        cached_wet_gain = config.wet_gain;
        cached_dry_gain = config.dry_gain;
        cached_input_gain = config.input_gain;
        cached_input_channel = config.input_channel;
        cached_buffer_frames = config.buffer_frames;
        last_meter_time = std::chrono::steady_clock::now();
    }

    ~Impl() {
        stop();
    }

    OperatingMode current_mode() const noexcept {
        return static_cast<OperatingMode>(active_mode.load(std::memory_order_acquire));
    }

    VizTapSource current_viz_tap() const noexcept {
        return static_cast<VizTapSource>(active_viz_tap.load(std::memory_order_acquire));
    }

    void set_error(const std::string & msg) {
        std::lock_guard<std::mutex> lock(error_mutex);
        last_error = msg;
    }

    void clear_error() {
        std::lock_guard<std::mutex> lock(error_mutex);
        last_error.clear();
    }

    std::string get_error() const {
        std::lock_guard<std::mutex> lock(error_mutex);
        return last_error;
    }

    std::shared_ptr<Mrt3Engine> get_engine_snapshot() const {
        std::lock_guard<std::mutex> plock(ptr_mutex);
        return engine;
    }

    std::shared_ptr<WasapiAudioEngine> get_audio_snapshot() const {
        std::lock_guard<std::mutex> plock(ptr_mutex);
        return audio_engine;
    }

    AudioDeviceList list_devices_impl() const {
        if (config.demo_mode) {
            return make_demo_device_list();
        }
        return list_audio_devices();
    }

    AudioEndpointState resolve_initial_devices_unlocked() {
        const auto devices = list_devices_impl();
        const int cap_idx = select_audio_device_index(devices.capture, config.input_query, true);
        const int ren_idx = select_audio_device_index(devices.render, config.output_query, false);

        if (cap_idx < 0) {
            throw std::runtime_error("Could not resolve WASAPI capture device for --input '" + config.input_query + "'");
        }

        const auto & cap_dev = devices.capture[static_cast<size_t>(cap_idx)];

        float eff_in_gain = config.input_gain;
        bool mustang_auto = false;
        if (!config.demo_mode && !config.input_gain_explicit && cap_dev.is_mustang_lt) {
            eff_in_gain = 3.0f;  // Mustang LT USB output sits ~12-15 dB below line level
            mustang_auto = true;
        }

        AudioEndpointState st;
        st.input_index = cap_idx;
        st.input_id = cap_dev.id;
        st.input_name = cap_dev.name;
        st.input_is_mustang = cap_dev.is_mustang_lt;
        st.input_native_rate = cap_dev.native_sample_rate;
        if (ren_idx >= 0) {
            const auto & ren_dev = devices.render[static_cast<size_t>(ren_idx)];
            st.output_index = ren_idx;
            st.output_id = ren_dev.id;
            st.output_name = ren_dev.name;
            st.output_native_rate = ren_dev.native_sample_rate;
        } else if (mode_uses_magenta(current_mode())) {
            throw std::runtime_error("Could not resolve WASAPI render device for --output '" + config.output_query + "'");
        }
        st.buffer_frames = config.buffer_frames;
        st.mustang_auto_gain = mustang_auto;
        st.effective_input_gain = eff_in_gain;

        {
            std::lock_guard<std::mutex> mlock(meta_mutex);
            audio_ep_state = st;
            cached_input_gain = eff_in_gain;
            cached_buffer_frames = config.buffer_frames;
        }
        devices_resolved = true;
        return st;
    }

    // Must be called with loader_mutex held and lifecycle_mutex NOT held.
    void cancel_and_join_loader_locked() {
        boot_generation.fetch_add(1, std::memory_order_acq_rel);
        if (loader_thread.joinable()) {
            loader_thread.join();
        }
    }

    // Must be called with loader_mutex held and lifecycle_mutex NOT held.
    void reap_finished_loader_locked() {
        if (!booting_engine.load(std::memory_order_acquire) && loader_thread.joinable()) {
            loader_thread.join();
        }
    }

    void start_dsp_worker_unlocked() {
        if (dsp_thread.joinable()) {
            return;
        }
        dsp_stop.store(false, std::memory_order_release);
        dsp_thread = std::thread([this]() {
            std::vector<float> buf(2048 * 2, 0.0f);
            while (!dsp_stop.load(std::memory_order_acquire)) {
                if (drain_viz_flag.exchange(false, std::memory_order_acq_rel)) {
                    viz_input_ring.discard(viz_input_ring.available_read());
                    viz_render_ring.discard(viz_render_ring.available_read());
                }

                const bool viz_on = mode_uses_visualizer(current_mode());
                dsp_analyzer.set_active(viz_on);

                if (!viz_on) {
                    viz_input_ring.discard(viz_input_ring.available_read());
                    viz_render_ring.discard(viz_render_ring.available_read());
                    std::this_thread::sleep_for(std::chrono::milliseconds(40));
                    continue;
                }

                const auto aud = get_audio_snapshot();
                const auto tap = current_viz_tap();
                const bool use_render = (tap == VizTapSource::Band || tap == VizTapSource::Mix) &&
                                        aud && aud->stats().render_active;

                SpscRingBuffer & active_ring = use_render ? viz_render_ring : viz_input_ring;
                SpscRingBuffer & idle_ring = use_render ? viz_input_ring : viz_render_ring;

                // Drain idle tap ring continuously so switching taps never plays stale history.
                const size_t stale = idle_ring.available_read();
                if (stale > 0) {
                    idle_ring.discard(stale);
                }

                // Keep DSP latency strictly bounded (<85 ms).
                const size_t avail = active_ring.available_read();
                if (avail > 4096) {
                    active_ring.discard(avail - 1024);
                }

                const size_t got = active_ring.pop(buf.data(), 1024);
                if (got > 0) {
                    const VizTapSource effective_tap = use_render ? tap : VizTapSource::Input;
                    dsp_analyzer.push_stereo(buf.data(), got, effective_tap);
                } else {
                    if (aud && aud->is_running()) {
                        (void)aud->wait_for_viz_audio(20);
                    } else {
                        std::this_thread::sleep_for(std::chrono::milliseconds(15));
                    }
                }
            }
        });
    }

    void stop_dsp_worker_unlocked() {
        dsp_stop.store(true, std::memory_order_release);
        if (dsp_thread.joinable()) {
            dsp_thread.join();
        }
    }

    void start_recorder_thread_unlocked() {
        if (recorder_thread.joinable()) {
            return;
        }
        recorder_stop.store(false, std::memory_order_release);
        recorder_thread = std::thread([this]() {
            std::vector<float> tmp(4096 * 2, 0.0f);
            auto last_flush = std::chrono::steady_clock::now();
            while (!recorder_stop.load(std::memory_order_acquire)) {
                bool did_work = false;
                {
                    std::lock_guard<std::mutex> lock(recorder_mutex);
                    if (rec_wet_writer.is_open()) {
                        while (const size_t n = record_wet_ring.pop(tmp.data(), 4096)) {
                            try {
                                rec_wet_writer.write_frames(tmp.data(), n);
                                wet_rec_frames.store(rec_wet_writer.frames_written(), std::memory_order_relaxed);
                            } catch (const std::exception & e) {
                                set_error(std::string("Wet recording write error: ") + e.what());
                                wet_rec_active.store(false, std::memory_order_release);
                                rec_wet_writer.close();
                                break;
                            }
                            did_work = true;
                        }
                    } else {
                        const size_t stale = record_wet_ring.available_read();
                        if (stale > 0) record_wet_ring.discard(stale);
                    }

                    if (rec_mix_writer.is_open()) {
                        while (const size_t n = record_mix_ring.pop(tmp.data(), 4096)) {
                            try {
                                rec_mix_writer.write_frames(tmp.data(), n);
                                mix_rec_frames.store(rec_mix_writer.frames_written(), std::memory_order_relaxed);
                            } catch (const std::exception & e) {
                                set_error(std::string("Mix recording write error: ") + e.what());
                                mix_rec_active.store(false, std::memory_order_release);
                                if (auto aud = get_audio_snapshot()) {
                                    aud->set_mix_record_enabled(false);
                                }
                                rec_mix_writer.close();
                                break;
                            }
                            did_work = true;
                        }
                    } else {
                        const size_t stale = record_mix_ring.available_read();
                        if (stale > 0) record_mix_ring.discard(stale);
                    }

                    const auto now = std::chrono::steady_clock::now();
                    if (now - last_flush >= std::chrono::seconds(2)) {
                        try {
                            if (rec_wet_writer.is_open()) rec_wet_writer.flush_header();
                            if (rec_mix_writer.is_open()) rec_mix_writer.flush_header();
                        } catch (...) {
                        }
                        last_flush = now;
                    }
                }
                if (!did_work) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
            }

            std::lock_guard<std::mutex> lock(recorder_mutex);
            if (rec_wet_writer.is_open()) {
                while (const size_t n = record_wet_ring.pop(tmp.data(), 4096)) {
                    try {
                        rec_wet_writer.write_frames(tmp.data(), n);
                        wet_rec_frames.store(rec_wet_writer.frames_written(), std::memory_order_relaxed);
                    } catch (...) { break; }
                }
                rec_wet_writer.close();
            }
            wet_rec_active.store(false, std::memory_order_release);

            if (rec_mix_writer.is_open()) {
                while (const size_t n = record_mix_ring.pop(tmp.data(), 4096)) {
                    try {
                        rec_mix_writer.write_frames(tmp.data(), n);
                        mix_rec_frames.store(rec_mix_writer.frames_written(), std::memory_order_relaxed);
                    } catch (...) { break; }
                }
                rec_mix_writer.close();
            }
            mix_rec_active.store(false, std::memory_order_release);
        });
    }

    void stop_recorder_thread_unlocked() {
        recorder_stop.store(true, std::memory_order_release);
        if (recorder_thread.joinable()) {
            recorder_thread.join();
        }
    }

    void start_inference_worker_unlocked(std::shared_ptr<Mrt3Engine> eng,
                                         std::shared_ptr<WasapiAudioEngine> aud) {
        stop_inference_worker_unlocked();
        if (!eng || !aud) return;

        worker_stop.store(false, std::memory_order_release);
        inference_thread = std::thread([this, eng = std::move(eng), aud = std::move(aud)]() {
            try {
                std::vector<float> in_block(kFrameFloats, 0.0f);
                std::vector<float> out_block;
                out_block.reserve(kFrameFloats);

                while (!worker_stop.load(std::memory_order_acquire)) {
                    if (drain_capture_flag.exchange(false, std::memory_order_acq_rel)) {
                        capture_ring.discard(capture_ring.available_read());
                    }

                    if (capture_ring.available_read() < kFrameSamples) {
                        aud->wait_for_capture_frame(20);
                        continue;
                    }

                    const size_t queued = capture_ring.available_read();
                    if (queued > 6 * kFrameSamples) {
                        capture_ring.discard(queued - 2 * kFrameSamples);
                    }

                    const size_t got = capture_ring.pop(in_block.data(), kFrameSamples);
                    if (got < kFrameSamples) {
                        continue;
                    }

                    if (eng->process_frame(in_block.data(), out_block)) {
                        const size_t frames = out_block.size() / 2;
                        (void)render_ring.push(out_block.data(), frames);

                        if (wet_rec_active.load(std::memory_order_acquire)) {
                            (void)record_wet_ring.push(out_block.data(), frames);
                        }
                    }
                }
            } catch (const std::exception & e) {
                set_error(std::string("CUDA inference error: ") + e.what());
                fatal_error.store(true, std::memory_order_release);
            }
        });
    }

    void stop_inference_worker_unlocked() {
        worker_stop.store(true, std::memory_order_release);
        if (inference_thread.joinable()) {
            inference_thread.join();
        }
    }

    void start_demo_worker_unlocked() {
        if (demo_thread.joinable()) {
            return;
        }
        demo_stop.store(false, std::memory_order_release);
        demo_synth.reset();
        demo_thread = std::thread([this]() {
            constexpr size_t kBlockFrames = 960;  // 20 ms @ 48 kHz
            std::vector<float> guitar_buf(kBlockFrames * 2, 0.0f);
            std::vector<float> band_buf(kBlockFrames * 2, 0.0f);
            std::vector<float> mix_buf(kBlockFrames * 2, 0.0f);

            auto run_block = [&](bool record_and_count, uint64_t & block_idx) {
                if (demo_reset_flag.exchange(false, std::memory_order_acq_rel)) {
                    demo_synth.reset();
                }

                float in_gain = 1.0f;
                float w_gain = 1.4f;
                float d_gain = 0.0f;
                int32_t role = 3;
                bool listen = true;
                {
                    std::lock_guard<std::mutex> mlock(meta_mutex);
                    in_gain = cached_input_gain;
                    w_gain = cached_wet_gain;
                    d_gain = cached_dry_gain;
                    role = cached_live_state.controls.target_role;
                    listen = cached_live_state.listen_input;
                }

                const OperatingMode cur_mode = current_mode();
                const VizTapSource tap = current_viz_tap();
                const bool viz_on = mode_uses_visualizer(cur_mode);
                const bool mag_on = mode_uses_magenta(cur_mode) && demo_engine_loaded.load(std::memory_order_acquire);

                demo_synth.generate_block(kBlockFrames, guitar_buf.data(), band_buf.data(), role);

                // Scale guitar stem by input_gain and measure live input RMS/peak meters.
                float in_peak = 0.0f;
                double in_sum_sq = 0.0;
                for (size_t i = 0; i < kBlockFrames * 2; ++i) {
                    const float s = soft_limit(guitar_buf[i] * in_gain);
                    guitar_buf[i] = s;
                    const float a = std::abs(s);
                    if (a > in_peak) in_peak = a;
                    in_sum_sq += static_cast<double>(s) * s;
                }
                const float in_rms = static_cast<float>(std::sqrt(in_sum_sq / static_cast<double>(kBlockFrames * 2)));
                demo_in_peak_dbfs.store(linear_to_dbfs(in_peak), std::memory_order_relaxed);
                demo_in_rms_dbfs.store(linear_to_dbfs(in_rms), std::memory_order_relaxed);
                atomic_max_store(demo_in_peak_latched, in_peak);

                // Scale band stem by wet_gain and update simulated MRT-3 telemetry at 25 fps (40 ms).
                float out_peak = 0.0f;
                if (mag_on) {
                    for (size_t i = 0; i < kBlockFrames * 2; ++i) {
                        const float s = soft_limit(band_buf[i] * w_gain);
                        band_buf[i] = s;
                        const float a = std::abs(s);
                        if (a > out_peak) out_peak = a;
                    }
                    demo_out_peak_dbfs.store(linear_to_dbfs(out_peak), std::memory_order_relaxed);
                    atomic_max_store(demo_out_peak_latched, out_peak);
                    demo_render_primed.store(true, std::memory_order_relaxed);

                    if (record_and_count && wet_rec_active.load(std::memory_order_acquire)) {
                        (void)record_wet_ring.push(band_buf.data(), kBlockFrames);
                    }
                    if (record_and_count && (block_idx % 2 == 1)) {
                        const uint64_t fnum = demo_total_frames.fetch_add(1, std::memory_order_relaxed) + 1;
                        const TimingSummary ts = make_demo_timing(fnum, listen);
                        std::lock_guard<std::mutex> tlock(demo_timing_mutex);
                        demo_timing = ts;
                    }
                } else {
                    std::fill(band_buf.begin(), band_buf.end(), 0.0f);
                    demo_out_peak_dbfs.store(-120.0f, std::memory_order_relaxed);
                    demo_render_primed.store(false, std::memory_order_relaxed);
                }

                // Master mix stem (balanced guitar + band)
                const float mix_dry_gain = (d_gain > 0.0f) ? d_gain : 1.0f;
                for (size_t i = 0; i < kBlockFrames * 2; ++i) {
                    mix_buf[i] = soft_limit(guitar_buf[i] * mix_dry_gain + band_buf[i]);
                }
                if (record_and_count && mix_rec_active.load(std::memory_order_acquire)) {
                    (void)record_mix_ring.push(mix_buf.data(), kBlockFrames);
                }

                // Feed DspAnalyzer directly when visualizer is enabled.
                dsp_analyzer.set_active(viz_on);
                if (viz_on) {
                    if (tap == VizTapSource::Band && mag_on) {
                        dsp_analyzer.push_stereo(band_buf.data(), kBlockFrames, VizTapSource::Band);
                    } else if (tap == VizTapSource::Mix) {
                        dsp_analyzer.push_stereo(mix_buf.data(), kBlockFrames, VizTapSource::Mix);
                    } else {
                        dsp_analyzer.push_stereo(guitar_buf.data(), kBlockFrames, VizTapSource::Input);
                    }
                }
                ++block_idx;
            };

            // Pre-roll 10 blocks (~200 ms) so DSP telemetry is immediately warm on startup.
            uint64_t block_idx = 0;
            for (int pre = 0; pre < 10 && !demo_stop.load(std::memory_order_acquire); ++pre) {
                run_block(false, block_idx);
            }
            if (demo_engine_loaded.load(std::memory_order_acquire) && mode_uses_magenta(current_mode())) {
                const uint64_t fnum = demo_total_frames.fetch_add(1, std::memory_order_relaxed) + 1;
                const TimingSummary ts = make_demo_timing(fnum, true);
                std::lock_guard<std::mutex> tlock(demo_timing_mutex);
                demo_timing = ts;
            }

            auto next_tick = std::chrono::steady_clock::now() + std::chrono::milliseconds(20);
            while (!demo_stop.load(std::memory_order_acquire)) {
                std::this_thread::sleep_until(next_tick);
                if (demo_stop.load(std::memory_order_acquire)) {
                    break;
                }
                run_block(true, block_idx);
                next_tick += std::chrono::milliseconds(20);
                const auto now = std::chrono::steady_clock::now();
                if (now > next_tick + std::chrono::milliseconds(100)) {
                    next_tick = now + std::chrono::milliseconds(20);
                }
            }
        });
    }

    void stop_demo_worker_unlocked() {
        demo_stop.store(true, std::memory_order_release);
        if (demo_thread.joinable()) {
            demo_thread.join();
        }
    }

    void refresh_vram_cache(const std::shared_ptr<Mrt3Engine> & eng, bool force) {
        if (!eng) {
            std::lock_guard<std::mutex> lock(vram_mutex);
            cached_vram = VramInfo{};
            vram_cached_valid = false;
            return;
        }
        const auto now = std::chrono::steady_clock::now();
        {
            std::lock_guard<std::mutex> lock(vram_mutex);
            if (!force && vram_cached_valid && (now - last_vram_poll) < std::chrono::seconds(2)) {
                return;
            }
        }
        const VramInfo snap = eng->vram_info();
        std::lock_guard<std::mutex> lock(vram_mutex);
        cached_vram = snap;
        vram_cached_valid = true;
        last_vram_poll = now;
    }

    EngineConfig build_current_engine_config_unlocked() const {
        std::lock_guard<std::mutex> mlock(meta_mutex);
        EngineConfig cfg = config.engine_config;
        cfg.model_path = cached_live_state.model_path.empty()
                             ? config.engine_config.model_path
                             : std::filesystem::path(cached_live_state.model_path);
        cfg.weight_type = cached_live_state.weight_type.empty() ? "native" : cached_live_state.weight_type;
        cfg.codec_f16_mode = cached_live_state.codec_f16_mode.empty() ? "decoder" : cached_live_state.codec_f16_mode;
        cfg.gpu_threads = cached_live_state.gpu_threads > 0 ? cached_live_state.gpu_threads : 6;
        cfg.initial_style = (cached_live_state.style_source == "text") ? cached_live_state.style_text : std::string();
        cfg.use_mapper = cached_live_state.use_mapper;
        cfg.initial_controls = cached_live_state.controls;
        cfg.style_rvq_levels = cached_live_state.style_rvq_levels;
        cfg.listen_input = cached_live_state.listen_input;
        cfg.temperature = cached_live_state.temperature;
        cfg.top_k = cached_live_state.top_k;
        cfg.seed = cached_live_state.seed;
        return cfg;
    }

    // Must be called with BOTH loader_mutex and lifecycle_mutex held.
    void launch_async_engine_boot_locked() {
        if (booting_engine.load(std::memory_order_acquire) || get_engine_snapshot() != nullptr) {
            return;
        }
        // booting_engine is false, so any previous loader_thread has exited its try/catch
        // and released lifecycle_mutex before BootGuard cleared the flag; join is instant.
        if (loader_thread.joinable()) {
            loader_thread.join();
        }
        booting_engine.store(true, std::memory_order_release);

        const uint64_t my_boot_gen = boot_generation.fetch_add(1, std::memory_order_acq_rel) + 1;
        EngineConfig cfg = build_current_engine_config_unlocked();
        if (cfg.model_path.empty()) {
            cfg.model_path = auto_find_model_path(config.project_root);
        }

        loader_thread = std::thread([this, cfg, my_boot_gen]() {
            struct BootGuard {
                std::atomic<bool> & flag;
                ~BootGuard() { flag.store(false, std::memory_order_release); }
            } guard{booting_engine};

            try {
                auto new_engine = std::make_shared<Mrt3Engine>(cfg);

                // Restore any pending audio reference if set before boot
                std::optional<CachedAudioRef> audio_ref;
                {
                    std::lock_guard<std::mutex> mlock(meta_mutex);
                    if (cached_live_state.style_source == "audio") {
                        audio_ref = last_audio_ref;
                    }
                }
                if (audio_ref.has_value()) {
                    try {
                        (void)new_engine->set_style_audio_pcm(
                            audio_ref->samples, audio_ref->sample_rate, audio_ref->channels, audio_ref->label);
                    } catch (...) {
                    }
                }

                std::lock_guard<std::mutex> lock(lifecycle_mutex);
                if (shutting_down.load(std::memory_order_acquire) ||
                    boot_generation.load(std::memory_order_acquire) != my_boot_gen) {
                    // Cancelled while loading — destroy cleanly
                    return;
                }

                {
                    std::lock_guard<std::mutex> plock(ptr_mutex);
                    engine = new_engine;
                }
                {
                    std::lock_guard<std::mutex> mlock(meta_mutex);
                    cached_live_state = new_engine->live_state();
                    cached_load_ms = new_engine->load_time_ms();
                    cached_warmup_ms = new_engine->warmup_time_ms();
                }
                refresh_vram_cache(new_engine, true);
                clear_error();
                fatal_error.store(false, std::memory_order_release);

                // Engage inference only if user is still in a Magenta-enabled mode!
                if (running.load(std::memory_order_acquire) && mode_uses_magenta(current_mode())) {
                    if (auto aud = get_audio_snapshot()) {
                        drain_capture_flag.store(true, std::memory_order_release);
                        aud->reset_render_prime();
                        aud->set_magenta_active(true);
                        start_inference_worker_unlocked(new_engine, aud);
                    }
                }
            } catch (const std::exception & e) {
                set_error(std::string("Magenta CUDA boot failed: ") + e.what());
                // Gracefully fall back to VisualizerOnly if user wanted Both so UI stays usable
                if (current_mode() == OperatingMode::Both) {
                    active_mode.store(static_cast<int>(OperatingMode::VisualizerOnly), std::memory_order_release);
                    dsp_analyzer.set_active(true);
                    if (auto aud = get_audio_snapshot()) {
                        aud->set_magenta_active(false);
                        aud->set_viz_enabled(true);
                    }
                }
            }
        });
    }

    void destroy_engine_unlocked() {
        stop_inference_worker_unlocked();
        if (auto aud = get_audio_snapshot()) {
            aud->set_magenta_active(false);
            aud->reset_render_prime();
        }
        drain_capture_flag.store(true, std::memory_order_release);
        std::shared_ptr<Mrt3Engine> old_engine;
        {
            std::lock_guard<std::mutex> plock(ptr_mutex);
            old_engine = std::move(engine);
        }
        while (old_engine && old_engine.use_count() > 1) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        old_engine.reset();
        refresh_vram_cache(nullptr, true);
    }

    void open_recording_file_locked(bool is_wet, const std::filesystem::path & path) {
        if (is_wet) {
            if (rec_wet_writer.is_open()) return;
            wet_rec_active.store(false, std::memory_order_release);
            record_wet_ring.discard(record_wet_ring.available_read());
            rec_wet_writer.open(path, kSampleRate, kChannels);
            wet_rec_path = path.string();
            wet_rec_frames.store(0, std::memory_order_relaxed);
            wet_rec_active.store(true, std::memory_order_release);
        } else {
            if (rec_mix_writer.is_open()) return;
            mix_rec_active.store(false, std::memory_order_release);
            if (auto aud = get_audio_snapshot()) {
                aud->set_mix_record_enabled(false);
            }
            record_mix_ring.discard(record_mix_ring.available_read());
            rec_mix_writer.open(path, kSampleRate, kChannels);
            mix_rec_path = path.string();
            mix_rec_frames.store(0, std::memory_order_relaxed);
            mix_rec_active.store(true, std::memory_order_release);
            if (auto aud = get_audio_snapshot()) {
                aud->set_mix_record_enabled(true);
            }
        }
    }

    void close_recording_file_locked(bool is_wet) {
        std::vector<float> tmp(4096 * 2, 0.0f);
        if (is_wet) {
            wet_rec_active.store(false, std::memory_order_release);
            if (rec_wet_writer.is_open()) {
                while (const size_t n = record_wet_ring.pop(tmp.data(), 4096)) {
                    rec_wet_writer.write_frames(tmp.data(), n);
                    wet_rec_frames.store(rec_wet_writer.frames_written(), std::memory_order_relaxed);
                }
                rec_wet_writer.close();
            }
        } else {
            mix_rec_active.store(false, std::memory_order_release);
            if (auto aud = get_audio_snapshot()) {
                aud->set_mix_record_enabled(false);
            }
            if (rec_mix_writer.is_open()) {
                while (const size_t n = record_mix_ring.pop(tmp.data(), 4096)) {
                    rec_mix_writer.write_frames(tmp.data(), n);
                    mix_rec_frames.store(rec_mix_writer.frames_written(), std::memory_order_relaxed);
                }
                rec_mix_writer.close();
            }
        }
    }

    RecordingState snapshot_recording_state() const {
        std::lock_guard<std::mutex> lock(recorder_mutex);
        RecordingState r;
        r.wet_active = wet_rec_active.load(std::memory_order_acquire) && rec_wet_writer.is_open();
        r.wet_path = wet_rec_path;
        r.wet_seconds = static_cast<double>(wet_rec_frames.load(std::memory_order_relaxed)) / static_cast<double>(kSampleRate);
        r.mix_active = mix_rec_active.load(std::memory_order_acquire) && rec_mix_writer.is_open();
        r.mix_path = mix_rec_path;
        r.mix_seconds = static_cast<double>(mix_rec_frames.load(std::memory_order_relaxed)) / static_cast<double>(kSampleRate);
        return r;
    }

    void start(bool async_engine_boot) {
        std::lock_guard<std::mutex> llock(loader_mutex);
        reap_finished_loader_locked();

        std::lock_guard<std::mutex> lock(lifecycle_mutex);
        if (running.load(std::memory_order_acquire)) {
            return;
        }
        shutting_down.store(false, std::memory_order_release);
        clear_error();
        fatal_error.store(false, std::memory_order_release);

        if (!devices_resolved) {
            (void)resolve_initial_devices_unlocked();
        }

        const OperatingMode mode = current_mode();
        const bool want_mag = mode_uses_magenta(mode);
        const bool want_viz = mode_uses_visualizer(mode);

        if (config.demo_mode) {
            start_recorder_thread_unlocked();
            if (!config.initial_record_wet_path.empty() || !config.initial_record_mix_path.empty()) {
                std::lock_guard<std::mutex> rlock(recorder_mutex);
                if (!config.initial_record_wet_path.empty()) {
                    open_recording_file_locked(true, config.initial_record_wet_path);
                }
                if (!config.initial_record_mix_path.empty()) {
                    open_recording_file_locked(false, config.initial_record_mix_path);
                }
            }

            demo_engine_loaded.store(want_mag, std::memory_order_release);
            {
                std::lock_guard<std::mutex> vlock(vram_mutex);
                cached_vram = make_demo_vram(want_mag);
                vram_cached_valid = true;
            }
            demo_total_frames.store(0, std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> tlock(demo_timing_mutex);
                demo_timing = TimingSummary{};
            }

            dsp_analyzer.reset(kSampleRate);
            dsp_analyzer.set_active(want_viz);
            running.store(true, std::memory_order_release);
            start_demo_worker_unlocked();
            return;
        }

        // If synchronous boot requested and Magenta mode is active, load engine before WASAPI.
        std::shared_ptr<Mrt3Engine> sync_engine;
        if (want_mag && !async_engine_boot) {
            EngineConfig cfg = build_current_engine_config_unlocked();
            sync_engine = std::make_shared<Mrt3Engine>(cfg);
            {
                std::lock_guard<std::mutex> plock(ptr_mutex);
                engine = sync_engine;
            }
            {
                std::lock_guard<std::mutex> mlock(meta_mutex);
                cached_live_state = sync_engine->live_state();
                cached_load_ms = sync_engine->load_time_ms();
                cached_warmup_ms = sync_engine->warmup_time_ms();
            }
            refresh_vram_cache(sync_engine, true);
        }

        start_recorder_thread_unlocked();
        if (!config.initial_record_wet_path.empty() || !config.initial_record_mix_path.empty()) {
            std::lock_guard<std::mutex> rlock(recorder_mutex);
            if (!config.initial_record_wet_path.empty()) {
                open_recording_file_locked(true, config.initial_record_wet_path);
            }
            if (!config.initial_record_mix_path.empty()) {
                open_recording_file_locked(false, config.initial_record_mix_path);
            }
        }

        AudioEndpointState ep;
        {
            std::lock_guard<std::mutex> mlock(meta_mutex);
            ep = audio_ep_state;
        }

        WasapiConfig wcfg;
        wcfg.capture_device_id = ep.input_id;
        wcfg.render_device_id = ep.output_id;
        wcfg.sample_rate = kSampleRate;
        wcfg.channels = kChannels;
        wcfg.buffer_frames = ep.buffer_frames;
        wcfg.input_channel = cached_input_channel;
        wcfg.input_gain = ep.effective_input_gain;
        wcfg.wet_gain = cached_wet_gain;
        wcfg.dry_gain = cached_dry_gain;
        wcfg.magenta_active = (want_mag && sync_engine != nullptr);
        wcfg.viz_enabled = want_viz;
        wcfg.mix_record_enabled = mix_rec_active.load(std::memory_order_acquire);
        wcfg.viz_tap = current_viz_tap();

        // Safe: neither WASAPI nor DSP/inference threads are running yet.
        capture_ring.clear();
        render_ring.clear();
        viz_input_ring.clear();
        viz_render_ring.clear();
        drain_capture_flag.store(false, std::memory_order_release);
        drain_viz_flag.store(false, std::memory_order_release);

        auto new_audio = std::make_shared<WasapiAudioEngine>(
            wcfg, capture_ring, render_ring, &record_mix_ring, &viz_input_ring, &viz_render_ring);
        new_audio->start();

        {
            std::lock_guard<std::mutex> plock(ptr_mutex);
            audio_engine = new_audio;
        }
        current_wasapi_cfg = wcfg;

        dsp_analyzer.reset(kSampleRate);
        dsp_analyzer.set_active(want_viz);
        start_dsp_worker_unlocked();

        running.store(true, std::memory_order_release);

        if (sync_engine) {
            start_inference_worker_unlocked(sync_engine, new_audio);
        } else if (want_mag && async_engine_boot) {
            launch_async_engine_boot_locked();
        }
    }

    void stop() {
        shutting_down.store(true, std::memory_order_release);

        // Wait for any background loader thread first (under loader_mutex, outside lifecycle_mutex).
        std::lock_guard<std::mutex> llock(loader_mutex);
        cancel_and_join_loader_locked();

        std::lock_guard<std::mutex> lock(lifecycle_mutex);
        running.store(false, std::memory_order_release);

        if (config.demo_mode) {
            stop_demo_worker_unlocked();
            stop_recorder_thread_unlocked();
            return;
        }

        std::shared_ptr<WasapiAudioEngine> aud;
        {
            std::lock_guard<std::mutex> plock(ptr_mutex);
            aud = audio_engine;
        }
        worker_stop.store(true, std::memory_order_release);
        dsp_stop.store(true, std::memory_order_release);
        if (aud) {
            aud->stop();
        }
        stop_inference_worker_unlocked();
        stop_dsp_worker_unlocked();
        stop_recorder_thread_unlocked();
    }

    MeterSnapshot sample_meters() {
        const auto now = std::chrono::steady_clock::now();

        std::lock_guard<std::mutex> lock(meter_mutex);
        const float dt_sec = std::clamp(
            std::chrono::duration<float>(now - last_meter_time).count(),
            0.0f, 0.25f);
        last_meter_time = now;

        float cur_in_db = -120.0f;
        float cur_in_rms_db = -120.0f;
        float cur_out_db = -120.0f;
        bool is_primed = false;
        bool source_active = false;

        if (config.demo_mode) {
            if (running.load(std::memory_order_acquire)) {
                source_active = true;
                const float raw_in = demo_in_peak_latched.exchange(0.0f, std::memory_order_relaxed);
                const float raw_out = demo_out_peak_latched.exchange(0.0f, std::memory_order_relaxed);
                const float fall_in = demo_in_peak_dbfs.load(std::memory_order_relaxed);
                const float fall_out = demo_out_peak_dbfs.load(std::memory_order_relaxed);
                cur_in_db = (raw_in > 0.0f) ? linear_to_dbfs(raw_in) : fall_in;
                cur_in_rms_db = demo_in_rms_dbfs.load(std::memory_order_relaxed);
                cur_out_db = (raw_out > 0.0f) ? linear_to_dbfs(raw_out) : fall_out;
                is_primed = demo_render_primed.load(std::memory_order_relaxed);
            }
        } else {
            const auto aud = get_audio_snapshot();
            if (aud && aud->is_running()) {
                source_active = true;
                const AudioStats au = aud->stats();
                const float raw_in = aud->consume_input_peak_linear();
                const float raw_out = aud->consume_output_peak_linear();
                cur_in_db = (raw_in > 0.0f) ? linear_to_dbfs(raw_in) : au.input_peak_dbfs;
                cur_in_rms_db = au.input_rms_dbfs;
                cur_out_db = (raw_out > 0.0f) ? linear_to_dbfs(raw_out) : au.output_peak_dbfs;
                is_primed = au.render_primed;
            }
        }

        MeterSnapshot out;
        if (!source_active) {
            in_smooth_db = std::max(-120.0f, in_smooth_db - 40.0f * dt_sec);
            out_smooth_db = std::max(-120.0f, out_smooth_db - 40.0f * dt_sec);
            in_hold_db = std::max(-120.0f, in_hold_db - 24.0f * dt_sec);
            out_hold_db = std::max(-120.0f, out_hold_db - 24.0f * dt_sec);
            out.in_peak_db = -120.0f;
            out.in_rms_db = -120.0f;
            out.in_smooth_db = in_smooth_db;
            out.in_hold_db = in_hold_db;
            out.in_status = "silent";
            out.out_peak_db = -120.0f;
            out.out_smooth_db = out_smooth_db;
            out.out_hold_db = out_hold_db;
            out.render_primed = false;
            return out;
        }

        in_smooth_db = std::max(cur_in_db, std::max(-120.0f, in_smooth_db - 37.0f * dt_sec));
        if (cur_in_db >= in_hold_db) {
            in_hold_db = cur_in_db;
            in_hold_until = now + std::chrono::milliseconds(650);
        } else if (now >= in_hold_until) {
            in_hold_db = std::max(-120.0f, in_hold_db - 22.0f * dt_sec);
        }

        out_smooth_db = std::max(cur_out_db, std::max(-120.0f, out_smooth_db - 37.0f * dt_sec));
        if (cur_out_db >= out_hold_db) {
            out_hold_db = cur_out_db;
            out_hold_until = now + std::chrono::milliseconds(650);
        } else if (now >= out_hold_until) {
            out_hold_db = std::max(-120.0f, out_hold_db - 22.0f * dt_sec);
        }

        out.in_peak_db = cur_in_db;
        out.in_rms_db = cur_in_rms_db;
        out.in_smooth_db = in_smooth_db;
        out.in_hold_db = in_hold_db;
        if (in_hold_db >= -2.5f) out.in_status = "clip";
        else if (in_hold_db >= -26.0f) out.in_status = "ok";
        else if (in_hold_db >= -50.0f) out.in_status = "low";
        else out.in_status = "silent";

        out.out_peak_db = cur_out_db;
        out.out_smooth_db = out_smooth_db;
        out.out_hold_db = out_hold_db;
        out.render_primed = is_primed;
        return out;
    }

    GenJamConfig config;
    bool devices_resolved = false;

    std::atomic<int> active_mode{static_cast<int>(OperatingMode::Both)};
    std::atomic<int> active_viz_tap{static_cast<int>(VizTapSource::Input)};

    SpscRingBuffer capture_ring;
    SpscRingBuffer render_ring;
    SpscRingBuffer record_wet_ring;
    SpscRingBuffer record_mix_ring;
    SpscRingBuffer viz_input_ring;
    SpscRingBuffer viz_render_ring;
    std::atomic<bool> drain_capture_flag{false};
    std::atomic<bool> drain_viz_flag{false};

    DspAnalyzer dsp_analyzer;

    // Strict lock ordering: loader_mutex -> lifecycle_mutex -> (ptr_mutex / meta_mutex / vram_mutex / recorder_mutex)
    mutable std::mutex loader_mutex;
    mutable std::mutex lifecycle_mutex;
    mutable std::mutex ptr_mutex;
    std::shared_ptr<Mrt3Engine> engine;
    std::shared_ptr<WasapiAudioEngine> audio_engine;
    WasapiConfig current_wasapi_cfg{};

    std::thread inference_thread;
    std::atomic<bool> worker_stop{false};

    std::thread dsp_thread;
    std::atomic<bool> dsp_stop{false};

    std::thread loader_thread;
    std::atomic<bool> booting_engine{false};
    std::atomic<uint64_t> boot_generation{0};
    std::atomic<bool> shutting_down{false};

    // --demo mode synthetic musical generator & simulated MRT-3 telemetry
    DemoSynth demo_synth;
    std::thread demo_thread;
    std::atomic<bool> demo_stop{false};
    std::atomic<bool> demo_reset_flag{false};
    std::atomic<bool> demo_engine_loaded{false};
    std::atomic<uint64_t> demo_total_frames{0};
    std::atomic<float> demo_in_peak_dbfs{-120.0f};
    std::atomic<float> demo_in_rms_dbfs{-120.0f};
    std::atomic<float> demo_out_peak_dbfs{-120.0f};
    std::atomic<float> demo_in_peak_latched{0.0f};
    std::atomic<float> demo_out_peak_latched{0.0f};
    std::atomic<bool> demo_render_primed{false};
    mutable std::mutex demo_timing_mutex;
    TimingSummary demo_timing{};

    mutable std::mutex recorder_mutex;
    std::thread recorder_thread;
    std::atomic<bool> recorder_stop{false};
    StreamingWavWriter rec_wet_writer;
    StreamingWavWriter rec_mix_writer;
    std::atomic<bool> wet_rec_active{false};
    std::atomic<bool> mix_rec_active{false};
    std::atomic<uint64_t> wet_rec_frames{0};
    std::atomic<uint64_t> mix_rec_frames{0};
    std::string wet_rec_path;
    std::string mix_rec_path;

    std::atomic<bool> running{false};
    std::atomic<bool> reloading{false};
    std::atomic<bool> fatal_error{false};
    mutable std::mutex error_mutex;
    std::string last_error;

    mutable std::mutex meta_mutex;
    AudioEndpointState audio_ep_state{};
    std::string active_preset_name;
    LiveEngineState cached_live_state{};
    double cached_load_ms = 0.0;
    double cached_warmup_ms = 0.0;
    float cached_wet_gain = 1.4f;
    float cached_dry_gain = 0.0f;
    float cached_input_gain = 1.0f;
    InputChannelMode cached_input_channel = InputChannelMode::Stereo;
    int cached_buffer_frames = 2;
    std::optional<CachedAudioRef> last_audio_ref;

    mutable std::mutex vram_mutex;
    VramInfo cached_vram{};
    bool vram_cached_valid = false;
    std::chrono::steady_clock::time_point last_vram_poll{};

    std::mutex meter_mutex;
    std::chrono::steady_clock::time_point last_meter_time{};
    std::chrono::steady_clock::time_point in_hold_until{};
    std::chrono::steady_clock::time_point out_hold_until{};
    float in_smooth_db = -120.0f;
    float in_hold_db = -120.0f;
    float out_smooth_db = -120.0f;
    float out_hold_db = -120.0f;
};

// ===========================================================================
// GenJamController Public API
// ===========================================================================
GenJamController::GenJamController(const GenJamConfig & config)
    : impl_(std::make_unique<Impl>(config)) {}

GenJamController::~GenJamController() = default;

AudioEndpointState GenJamController::resolve_initial_devices() {
    std::lock_guard<std::mutex> lock(impl_->lifecycle_mutex);
    return impl_->resolve_initial_devices_unlocked();
}

void GenJamController::start(bool async_engine_boot) {
    impl_->start(async_engine_boot);
}

void GenJamController::stop() {
    impl_->stop();
}

ModeSwitchResult GenJamController::set_mode(OperatingMode mode, bool unload_gpu) {
    std::lock_guard<std::mutex> llock(impl_->loader_mutex);
    if (unload_gpu) {
        impl_->cancel_and_join_loader_locked();
    } else if (mode_uses_magenta(mode)) {
        impl_->reap_finished_loader_locked();
    }

    std::lock_guard<std::mutex> lock(impl_->lifecycle_mutex);
    impl_->active_mode.store(static_cast<int>(mode), std::memory_order_release);

    const bool want_viz = mode_uses_visualizer(mode);
    const bool want_mag = mode_uses_magenta(mode);

    impl_->dsp_analyzer.set_active(want_viz);

    if (impl_->config.demo_mode) {
        if (!want_mag) {
            if (impl_->current_viz_tap() == VizTapSource::Band) {
                impl_->active_viz_tap.store(static_cast<int>(VizTapSource::Input), std::memory_order_release);
            }
            if (unload_gpu) {
                impl_->demo_engine_loaded.store(false, std::memory_order_release);
                std::lock_guard<std::mutex> vlock(impl_->vram_mutex);
                impl_->cached_vram = make_demo_vram(false);
            }
        } else {
            impl_->demo_engine_loaded.store(true, std::memory_order_release);
            std::lock_guard<std::mutex> vlock(impl_->vram_mutex);
            impl_->cached_vram = make_demo_vram(true);
        }

        ModeSwitchResult res;
        res.mode = impl_->current_mode();
        res.viz_tap = impl_->current_viz_tap();
        res.engine_loaded = impl_->demo_engine_loaded.load(std::memory_order_acquire);
        res.booting_engine = false;
        return res;
    }

    auto aud = impl_->get_audio_snapshot();
    if (aud) {
        aud->set_viz_enabled(want_viz);
    }

    if (!want_mag) {
        // Leaving Magenta mode: stop CUDA inference immediately (0% GPU compute!)
        impl_->stop_inference_worker_unlocked();
        if (aud) {
            aud->set_magenta_active(false);
            aud->reset_render_prime();
        }
        impl_->drain_capture_flag.store(true, std::memory_order_release);

        // If user was tapping Band Out while turning Magenta off, switch tap to Guitar In!
        if (impl_->current_viz_tap() == VizTapSource::Band) {
            impl_->active_viz_tap.store(static_cast<int>(VizTapSource::Input), std::memory_order_release);
            impl_->drain_viz_flag.store(true, std::memory_order_release);
            if (aud) aud->set_viz_tap_source(VizTapSource::Input);
        }

        if (unload_gpu) {
            impl_->destroy_engine_unlocked();
        }
    } else {
        // Entering Both or MagentaOnly: engage engine or kick off async CUDA boot
        auto eng = impl_->get_engine_snapshot();
        if (eng) {
            if (aud) {
                impl_->drain_capture_flag.store(true, std::memory_order_release);
                aud->reset_render_prime();
                aud->set_magenta_active(true);
                impl_->start_inference_worker_unlocked(eng, aud);
            }
        } else {
            impl_->launch_async_engine_boot_locked();
        }
    }

    ModeSwitchResult res;
    res.mode = impl_->current_mode();
    res.viz_tap = impl_->current_viz_tap();
    res.engine_loaded = (impl_->get_engine_snapshot() != nullptr);
    res.booting_engine = impl_->booting_engine.load(std::memory_order_acquire);
    return res;
}

ModeSwitchResult GenJamController::unload_engine() {
    std::lock_guard<std::mutex> llock(impl_->loader_mutex);
    impl_->cancel_and_join_loader_locked();

    std::lock_guard<std::mutex> lock(impl_->lifecycle_mutex);
    if (impl_->config.demo_mode) {
        impl_->demo_engine_loaded.store(false, std::memory_order_release);
        {
            std::lock_guard<std::mutex> vlock(impl_->vram_mutex);
            impl_->cached_vram = make_demo_vram(false);
        }
        impl_->active_mode.store(static_cast<int>(OperatingMode::VisualizerOnly), std::memory_order_release);
        impl_->dsp_analyzer.set_active(true);
        if (impl_->current_viz_tap() == VizTapSource::Band) {
            impl_->active_viz_tap.store(static_cast<int>(VizTapSource::Input), std::memory_order_release);
        }
        ModeSwitchResult res;
        res.mode = impl_->current_mode();
        res.viz_tap = impl_->current_viz_tap();
        res.engine_loaded = false;
        res.booting_engine = false;
        return res;
    }

    impl_->destroy_engine_unlocked();

    // Ensure user lands cleanly in VisualizerOnly mode so the app remains active and useful.
    impl_->active_mode.store(static_cast<int>(OperatingMode::VisualizerOnly), std::memory_order_release);
    impl_->dsp_analyzer.set_active(true);
    if (auto aud = impl_->get_audio_snapshot()) {
        aud->set_magenta_active(false);
        aud->set_viz_enabled(true);
        if (impl_->current_viz_tap() == VizTapSource::Band) {
            impl_->active_viz_tap.store(static_cast<int>(VizTapSource::Input), std::memory_order_release);
            impl_->drain_viz_flag.store(true, std::memory_order_release);
            aud->set_viz_tap_source(VizTapSource::Input);
        }
    }

    ModeSwitchResult res;
    res.mode = impl_->current_mode();
    res.viz_tap = impl_->current_viz_tap();
    res.engine_loaded = false;
    res.booting_engine = false;
    return res;
}

VizTapSource GenJamController::set_viz_tap(VizTapSource source) {
    impl_->active_viz_tap.store(static_cast<int>(source), std::memory_order_release);
    impl_->drain_viz_flag.store(true, std::memory_order_release);
    if (auto aud = impl_->get_audio_snapshot()) {
        aud->set_viz_tap_source(source);
    }
    return source;
}

OperatingMode GenJamController::mode() const noexcept { return impl_->current_mode(); }
VizTapSource GenJamController::viz_tap() const noexcept { return impl_->current_viz_tap(); }
bool GenJamController::is_demo_mode() const noexcept { return impl_->config.demo_mode; }
bool GenJamController::is_running() const noexcept { return impl_->running.load(std::memory_order_acquire); }
bool GenJamController::is_reloading() const noexcept { return impl_->reloading.load(std::memory_order_acquire); }
bool GenJamController::is_booting_engine() const noexcept { return impl_->booting_engine.load(std::memory_order_acquire); }
bool GenJamController::is_engine_loaded() const noexcept {
    if (impl_->config.demo_mode) {
        return impl_->demo_engine_loaded.load(std::memory_order_acquire);
    }
    return impl_->get_engine_snapshot() != nullptr;
}
bool GenJamController::has_fatal_error() const noexcept { return impl_->fatal_error.load(std::memory_order_acquire); }

std::string GenJamController::last_error() const {
    const std::string err = impl_->get_error();
    if (!err.empty()) return err;
    if (auto aud = impl_->get_audio_snapshot()) {
        return aud->last_error();
    }
    return {};
}

AudioDeviceList GenJamController::list_devices() const {
    return impl_->list_devices_impl();
}

AudioEndpointState GenJamController::audio_state() const {
    std::lock_guard<std::mutex> lock(impl_->meta_mutex);
    return impl_->audio_ep_state;
}

RecordingState GenJamController::recording_state() const {
    return impl_->snapshot_recording_state();
}

std::string GenJamController::active_preset() const {
    std::lock_guard<std::mutex> lock(impl_->meta_mutex);
    return impl_->active_preset_name;
}

MeterSnapshot GenJamController::sample_meters() {
    return impl_->sample_meters();
}

VizTelemetry GenJamController::viz_snapshot() const {
    return impl_->dsp_analyzer.snapshot();
}

VizBinaryPacket GenJamController::viz_binary_snapshot() const {
    return impl_->dsp_analyzer.binary_snapshot();
}

std::shared_ptr<Mrt3Engine> GenJamController::engine_snapshot() const {
    return impl_->get_engine_snapshot();
}

std::shared_ptr<WasapiAudioEngine> GenJamController::audio_snapshot() const {
    return impl_->get_audio_snapshot();
}

double GenJamController::set_style_text(const std::string & text,
                                        std::optional<bool> use_mapper_override) {
    auto eng = impl_->get_engine_snapshot();
    if (!eng) {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        if (use_mapper_override.has_value()) impl_->cached_live_state.use_mapper = *use_mapper_override;
        impl_->cached_live_state.style_text = text;
        impl_->cached_live_state.style_source = text.empty() ? "masked" : "text";
        impl_->cached_live_state.style_ref_name.clear();
        impl_->active_preset_name.clear();
        return (impl_->config.demo_mode && !text.empty()) ? 18.4 : 0.0;
    }
    const double ms = eng->set_style_text(text, use_mapper_override);
    {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name.clear();
        impl_->cached_live_state = eng->live_state();
    }
    return ms;
}

double GenJamController::set_style_audio_pcm(const std::vector<float> & interleaved,
                                             int sample_rate,
                                             int channels,
                                             const std::string & label) {
    const std::string clean_label = sanitize_filename_label(label);
    auto eng = impl_->get_engine_snapshot();
    if (!eng) {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name.clear();
        impl_->cached_live_state.style_source = "audio";
        impl_->cached_live_state.style_ref_name = clean_label;
        impl_->last_audio_ref = CachedAudioRef{interleaved, sample_rate, channels, clean_label};
        return impl_->config.demo_mode ? 42.0 : 0.0;
    }
    const double ms = eng->set_style_audio_pcm(interleaved, sample_rate, channels, clean_label);
    {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name.clear();
        impl_->cached_live_state = eng->live_state();
        impl_->last_audio_ref = CachedAudioRef{interleaved, sample_rate, channels, clean_label};
    }
    return ms;
}

double GenJamController::set_style_audio_file(const std::filesystem::path & wav_path,
                                              std::string & out_label) {
    if (wav_path.empty()) throw std::runtime_error("WAV file path is empty");
    const WavData wav = read_wav(wav_path);
    if (wav.samples.empty()) throw std::runtime_error("WAV file contains zero audio frames: " + wav_path.string());
    out_label = sanitize_filename_label(wav_path.filename().string());
    return set_style_audio_pcm(wav.samples, wav.sample_rate, wav.channels, out_label);
}

double GenJamController::set_style_audio_bytes(const std::string & wav_bytes,
                                               const std::string & filename_hint,
                                               std::string & out_label) {
    if (wav_bytes.size() < 44) throw std::runtime_error("Uploaded WAV payload is too small or empty");
    if (wav_bytes.size() > kMaxWavUploadBytes) throw std::runtime_error("Uploaded WAV payload exceeds 64 MB limit");

    out_label = sanitize_filename_label(filename_hint);
    const WavData wav = read_wav_from_memory(
        reinterpret_cast<const uint8_t *>(wav_bytes.data()), wav_bytes.size(), out_label);
    if (wav.samples.empty()) throw std::runtime_error("Uploaded WAV file contains zero audio frames");
    return set_style_audio_pcm(wav.samples, wav.sample_rate, wav.channels, out_label);
}

double GenJamController::apply_preset(const std::string & preset_name) {
    const JamPreset * p = find_preset(preset_name);
    if (!p) throw std::runtime_error("Unknown preset '" + preset_name + "'");

    auto eng = impl_->get_engine_snapshot();
    if (!eng) {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_live_state.controls = {p->role, p->guidance, p->audio_guidance, p->role_guidance};
        impl_->cached_live_state.style_rvq_levels = p->rvq;
        impl_->cached_live_state.style_text = p->style;
        impl_->cached_live_state.style_source = "text";
        impl_->cached_live_state.style_ref_name.clear();
        impl_->active_preset_name = p->name;
        return impl_->config.demo_mode ? 18.4 : 0.0;
    }

    eng->set_target_role(p->role);
    eng->set_guidance_scale(p->guidance);
    eng->set_audio_guidance_scale(p->audio_guidance);
    eng->set_role_guidance_scale(p->role_guidance);
    eng->set_style_rvq_levels(p->rvq);
    const double ms = eng->set_style_text(p->style);
    {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name = p->name;
        impl_->cached_live_state = eng->live_state();
    }
    return ms;
}

void GenJamController::set_target_role(int32_t role_code) {
    if (auto eng = impl_->get_engine_snapshot()) {
        eng->set_target_role(role_code);
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name.clear();
        impl_->cached_live_state = eng->live_state();
    } else {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name.clear();
        impl_->cached_live_state.controls.target_role = std::clamp(role_code, int32_t{-1}, int32_t{6});
    }
}

void GenJamController::set_guidance_scale(float value) {
    if (auto eng = impl_->get_engine_snapshot()) {
        eng->set_guidance_scale(value);
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name.clear();
        impl_->cached_live_state = eng->live_state();
    } else {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name.clear();
        impl_->cached_live_state.controls.guidance_scale = std::clamp(value, -1.0f, 4.0f);
    }
}

void GenJamController::set_audio_guidance_scale(float value) {
    if (auto eng = impl_->get_engine_snapshot()) {
        eng->set_audio_guidance_scale(value);
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name.clear();
        impl_->cached_live_state = eng->live_state();
    } else {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name.clear();
        impl_->cached_live_state.controls.audio_guidance_scale = std::clamp(value, 0.0f, 2.0f);
    }
}

void GenJamController::set_role_guidance_scale(float value) {
    if (auto eng = impl_->get_engine_snapshot()) {
        eng->set_role_guidance_scale(value);
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name.clear();
        impl_->cached_live_state = eng->live_state();
    } else {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name.clear();
        impl_->cached_live_state.controls.role_guidance_scale = std::clamp(value, -1.0f, 4.0f);
    }
}

void GenJamController::set_style_rvq_levels(int levels) {
    if (auto eng = impl_->get_engine_snapshot()) {
        eng->set_style_rvq_levels(levels);
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name.clear();
        impl_->cached_live_state = eng->live_state();
    } else {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->active_preset_name.clear();
        impl_->cached_live_state.style_rvq_levels = std::clamp(levels, 0, 12);
    }
}

void GenJamController::set_use_mapper(bool enabled) {
    if (auto eng = impl_->get_engine_snapshot()) {
        eng->set_use_mapper(enabled);
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_live_state = eng->live_state();
    } else {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_live_state.use_mapper = enabled;
    }
}

void GenJamController::set_listen_input(bool enabled) {
    if (auto eng = impl_->get_engine_snapshot()) {
        eng->set_listen_input(enabled);
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_live_state = eng->live_state();
    } else {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_live_state.listen_input = enabled;
    }
}

void GenJamController::set_wet_gain(float gain) {
    if (auto aud = impl_->get_audio_snapshot()) {
        aud->set_wet_gain(gain);
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_wet_gain = aud->wet_gain();
    } else {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_wet_gain = std::clamp(gain, 0.0f, 8.0f);
    }
}

void GenJamController::set_dry_gain(float gain) {
    if (auto aud = impl_->get_audio_snapshot()) {
        aud->set_dry_gain(gain);
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_dry_gain = aud->dry_gain();
    } else {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_dry_gain = std::clamp(gain, 0.0f, 8.0f);
    }
}

void GenJamController::set_input_gain(float gain) {
    if (auto aud = impl_->get_audio_snapshot()) {
        aud->set_input_gain(gain);
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_input_gain = aud->input_gain();
    } else {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_input_gain = std::clamp(gain, 0.0f, 16.0f);
    }
}

void GenJamController::set_input_channel_mode(InputChannelMode mode) {
    if (auto aud = impl_->get_audio_snapshot()) {
        aud->set_input_channel_mode(mode);
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_input_channel = aud->input_channel_mode();
    } else {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_input_channel = mode;
    }
}

void GenJamController::set_sampling_options(std::optional<float> temperature,
                                            std::optional<int> top_k,
                                            std::optional<uint32_t> seed) {
    if (auto eng = impl_->get_engine_snapshot()) {
        const auto cur = eng->live_state();
        eng->set_sampling_options(
            temperature.value_or(cur.temperature),
            top_k.value_or(cur.top_k),
            seed.value_or(cur.seed));
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        impl_->cached_live_state = eng->live_state();
    } else {
        std::lock_guard<std::mutex> lock(impl_->meta_mutex);
        if (temperature.has_value()) impl_->cached_live_state.temperature = std::max(0.0f, *temperature);
        if (top_k.has_value()) impl_->cached_live_state.top_k = std::clamp(*top_k, 0, 1024);
        if (seed.has_value()) impl_->cached_live_state.seed = *seed;
    }
}

void GenJamController::request_reset() {
    if (impl_->config.demo_mode) {
        impl_->demo_reset_flag.store(true, std::memory_order_release);
        return;
    }
    if (auto eng = impl_->get_engine_snapshot()) {
        eng->request_reset();
    }
    if (auto aud = impl_->get_audio_snapshot()) {
        aud->reset_render_prime();
    }
}

AudioEndpointState GenJamController::switch_audio(std::optional<std::string> input_query,
                                                  std::optional<std::string> output_query,
                                                  std::optional<int> buffer_frames,
                                                  std::optional<InputChannelMode> input_channel) {
    if (buffer_frames.has_value() && (*buffer_frames < 1 || *buffer_frames > 25)) {
        throw std::runtime_error("buffer_frames must be in [1, 25]");
    }

    std::lock_guard<std::mutex> lock(impl_->lifecycle_mutex);

    const bool only_channel_change =
        !input_query.has_value() && !output_query.has_value() && !buffer_frames.has_value();

    if (only_channel_change) {
        if (input_channel.has_value()) {
            set_input_channel_mode(*input_channel);
        }
        return audio_state();
    }

    const auto devices = impl_->list_devices_impl();
    AudioEndpointState prev_ep;
    float cur_wet = 1.4f;
    float cur_dry = 0.0f;
    float cur_in = 1.0f;
    InputChannelMode cur_chan = InputChannelMode::Stereo;
    {
        std::lock_guard<std::mutex> mlock(impl_->meta_mutex);
        prev_ep = impl_->audio_ep_state;
        cur_wet = impl_->cached_wet_gain;
        cur_dry = impl_->cached_dry_gain;
        cur_in = impl_->cached_input_gain;
        cur_chan = impl_->cached_input_channel;
    }
    if (auto aud = impl_->get_audio_snapshot()) {
        cur_wet = aud->wet_gain();
        cur_dry = aud->dry_gain();
        cur_in = aud->input_gain();
        cur_chan = aud->input_channel_mode();
    }
    if (input_channel.has_value()) {
        cur_chan = *input_channel;
    }

    AudioEndpointState next_ep = prev_ep;
    if (input_query.has_value()) {
        const int cap_idx = select_audio_device_index(devices.capture, *input_query, true);
        if (cap_idx < 0) throw std::runtime_error("Capture device not found for query '" + *input_query + "'");
        const auto & d = devices.capture[static_cast<size_t>(cap_idx)];
        next_ep.input_index = cap_idx;
        next_ep.input_id = d.id;
        next_ep.input_name = d.name;
        next_ep.input_is_mustang = d.is_mustang_lt;
        next_ep.input_native_rate = d.native_sample_rate;
    } else {
        for (size_t i = 0; i < devices.capture.size(); ++i) {
            if (devices.capture[i].id == next_ep.input_id) {
                next_ep.input_index = static_cast<int>(i);
                break;
            }
        }
    }

    if (output_query.has_value()) {
        const int ren_idx = select_audio_device_index(devices.render, *output_query, false);
        if (ren_idx < 0) throw std::runtime_error("Render device not found for query '" + *output_query + "'");
        const auto & d = devices.render[static_cast<size_t>(ren_idx)];
        next_ep.output_index = ren_idx;
        next_ep.output_id = d.id;
        next_ep.output_name = d.name;
        next_ep.output_native_rate = d.native_sample_rate;
    } else {
        for (size_t i = 0; i < devices.render.size(); ++i) {
            if (devices.render[i].id == next_ep.output_id) {
                next_ep.output_index = static_cast<int>(i);
                break;
            }
        }
    }

    if (buffer_frames.has_value()) {
        next_ep.buffer_frames = *buffer_frames;
    }
    next_ep.effective_input_gain = cur_in;

    if (impl_->config.demo_mode) {
        std::lock_guard<std::mutex> mlock(impl_->meta_mutex);
        impl_->audio_ep_state = next_ep;
        impl_->cached_buffer_frames = next_ep.buffer_frames;
        impl_->cached_input_channel = cur_chan;
        return next_ep;
    }

    const WasapiConfig prev_wcfg = impl_->current_wasapi_cfg;
    auto old_audio = impl_->get_audio_snapshot();
    auto eng = impl_->get_engine_snapshot();
    const bool mag_active = mode_uses_magenta(impl_->current_mode()) && (eng != nullptr);
    const bool viz_active = mode_uses_visualizer(impl_->current_mode());

    impl_->worker_stop.store(true, std::memory_order_release);
    impl_->dsp_stop.store(true, std::memory_order_release);
    if (old_audio) {
        old_audio->stop();
    }
    impl_->stop_inference_worker_unlocked();
    impl_->stop_dsp_worker_unlocked();

    // Safe: WASAPI capture/render, inference, and DSP threads are all joined.
    impl_->capture_ring.clear();
    impl_->render_ring.clear();
    impl_->viz_input_ring.clear();
    impl_->viz_render_ring.clear();
    impl_->drain_capture_flag.store(false, std::memory_order_release);
    impl_->drain_viz_flag.store(false, std::memory_order_release);

    WasapiConfig new_wcfg;
    new_wcfg.capture_device_id = next_ep.input_id;
    new_wcfg.render_device_id = next_ep.output_id;
    new_wcfg.sample_rate = kSampleRate;
    new_wcfg.channels = kChannels;
    new_wcfg.buffer_frames = next_ep.buffer_frames;
    new_wcfg.input_channel = cur_chan;
    new_wcfg.input_gain = cur_in;
    new_wcfg.wet_gain = cur_wet;
    new_wcfg.dry_gain = cur_dry;
    new_wcfg.magenta_active = mag_active;
    new_wcfg.viz_enabled = viz_active;
    new_wcfg.mix_record_enabled = impl_->mix_rec_active.load(std::memory_order_acquire);
    new_wcfg.viz_tap = impl_->current_viz_tap();

    try {
        auto new_audio = std::make_shared<WasapiAudioEngine>(
            new_wcfg, impl_->capture_ring, impl_->render_ring,
            &impl_->record_mix_ring, &impl_->viz_input_ring, &impl_->viz_render_ring);
        new_audio->start();

        {
            std::lock_guard<std::mutex> plock(impl_->ptr_mutex);
            impl_->audio_engine = new_audio;
        }
        impl_->current_wasapi_cfg = new_wcfg;
        {
            std::lock_guard<std::mutex> mlock(impl_->meta_mutex);
            impl_->audio_ep_state = next_ep;
            impl_->cached_buffer_frames = next_ep.buffer_frames;
            impl_->cached_input_channel = cur_chan;
            impl_->cached_wet_gain = cur_wet;
            impl_->cached_dry_gain = cur_dry;
            impl_->cached_input_gain = cur_in;
        }

        impl_->clear_error();
        impl_->start_dsp_worker_unlocked();
        if (mag_active) {
            impl_->start_inference_worker_unlocked(eng, new_audio);
        }
        impl_->running.store(true, std::memory_order_release);
        return next_ep;
    } catch (const std::exception & e) {
        try {
            WasapiConfig restore_cfg = prev_wcfg;
            restore_cfg.mix_record_enabled = impl_->mix_rec_active.load(std::memory_order_acquire);
            auto fallback = std::make_shared<WasapiAudioEngine>(
                restore_cfg, impl_->capture_ring, impl_->render_ring,
                &impl_->record_mix_ring, &impl_->viz_input_ring, &impl_->viz_render_ring);
            fallback->start();
            {
                std::lock_guard<std::mutex> plock(impl_->ptr_mutex);
                impl_->audio_engine = fallback;
            }
            impl_->start_dsp_worker_unlocked();
            if (mag_active) {
                impl_->start_inference_worker_unlocked(eng, fallback);
            }
            impl_->running.store(true, std::memory_order_release);
        } catch (...) {
            impl_->running.store(false, std::memory_order_release);
            impl_->set_error(std::string("Audio switch failed: ") + e.what());
        }
        throw;
    }
}

RecordingState GenJamController::set_recording(const std::string & target, const std::string & action) {
    const std::string tgt = to_lower_ascii(target);
    const std::string act = to_lower_ascii(action);

    const bool do_wet = (tgt == "wet" || tgt == "both");
    const bool do_mix = (tgt == "mix" || tgt == "both");
    if (!do_wet && !do_mix) {
        throw std::runtime_error("Invalid recording target '" + target + "' (expected wet | mix | both)");
    }
    if (act != "start" && act != "stop") {
        throw std::runtime_error("Invalid recording action '" + action + "' (expected start | stop)");
    }

    const std::filesystem::path rec_dir = recordings_dir();
    const std::string ts = format_timestamp_now();

    {
        std::lock_guard<std::mutex> lock(impl_->recorder_mutex);
        if (act == "start") {
            if (do_wet && !impl_->rec_wet_writer.is_open()) {
                impl_->open_recording_file_locked(true, make_unique_wav_path(rec_dir, "genjam_wet", ts));
            }
            if (do_mix && !impl_->rec_mix_writer.is_open()) {
                impl_->open_recording_file_locked(false, make_unique_wav_path(rec_dir, "genjam_mix", ts));
            }
        } else {
            if (do_wet) impl_->close_recording_file_locked(true);
            if (do_mix) impl_->close_recording_file_locked(false);
        }
    }

    return impl_->snapshot_recording_state();
}

ReloadResult GenJamController::reload_engine(std::optional<std::filesystem::path> model_path,
                                             std::optional<std::string> weight_type,
                                             std::optional<std::string> codec_f16_mode,
                                             std::optional<int> gpu_threads) {
    std::filesystem::path resolved_model;
    std::string resolved_weight;
    std::string resolved_codec;
    int resolved_threads = 6;

    {
        std::lock_guard<std::mutex> mlock(impl_->meta_mutex);
        resolved_model = model_path.has_value() ? *model_path : std::filesystem::path(impl_->cached_live_state.model_path);
        resolved_weight = weight_type.has_value() ? *weight_type : impl_->cached_live_state.weight_type;
        resolved_codec = codec_f16_mode.has_value() ? *codec_f16_mode : impl_->cached_live_state.codec_f16_mode;
        resolved_threads = gpu_threads.has_value() ? *gpu_threads : impl_->cached_live_state.gpu_threads;
    }

    resolved_weight = normalize_weight_type(resolved_weight.empty() ? "native" : resolved_weight);
    resolved_codec = normalize_codec_f16_mode(resolved_codec.empty() ? "decoder" : resolved_codec);
    if (resolved_threads < 1 || resolved_threads > 64) {
        throw std::runtime_error("gpu_threads must be in [1, 64]");
    }

    if (impl_->config.demo_mode) {
        std::lock_guard<std::mutex> lock(impl_->lifecycle_mutex);
        {
            std::lock_guard<std::mutex> mlock(impl_->meta_mutex);
            if (!resolved_model.empty()) {
                impl_->cached_live_state.model_path = resolved_model.string();
            }
            impl_->cached_live_state.weight_type = resolved_weight;
            impl_->cached_live_state.codec_f16_mode = resolved_codec;
            impl_->cached_live_state.gpu_threads = resolved_threads;
            impl_->cached_load_ms = 1420.0;
            impl_->cached_warmup_ms = 310.0;
        }
        impl_->demo_engine_loaded.store(true, std::memory_order_release);
        {
            std::lock_guard<std::mutex> vlock(impl_->vram_mutex);
            impl_->cached_vram = make_demo_vram(true);
        }
        impl_->clear_error();
        return ReloadResult{1420.0, 310.0};
    }

    if (resolved_model.empty()) {
        resolved_model = auto_find_model_path(impl_->config.project_root);
    }
    if (resolved_model.empty()) {
        throw std::runtime_error("model_path is empty and no GGUF model found");
    }

    {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(resolved_model, ec)) {
            bool found = false;
            for (const auto & dir : model_search_dirs()) {
                const auto candidate = dir / resolved_model;
                if (std::filesystem::is_regular_file(candidate, ec)) {
                    resolved_model = std::filesystem::weakly_canonical(candidate, ec);
                    found = true;
                    break;
                }
            }
            if (!found) {
                throw std::runtime_error("Model file not found: " + resolved_model.string());
            }
        } else {
            resolved_model = std::filesystem::weakly_canonical(resolved_model, ec);
        }
    }

    // Cancel/wait for any in-flight async boot first (under loader_mutex, outside lifecycle_mutex).
    std::lock_guard<std::mutex> llock(impl_->loader_mutex);
    impl_->cancel_and_join_loader_locked();

    std::lock_guard<std::mutex> lock(impl_->lifecycle_mutex);

    struct ReloadFlagGuard {
        std::atomic<bool> & flag;
        ~ReloadFlagGuard() { flag.store(false, std::memory_order_release); }
    };
    impl_->reloading.store(true, std::memory_order_release);
    ReloadFlagGuard reload_guard{impl_->reloading};

    LiveEngineState prev_state;
    std::optional<CachedAudioRef> prev_audio_ref;
    if (auto cur_eng = impl_->get_engine_snapshot()) {
        prev_state = cur_eng->live_state();
    } else {
        std::lock_guard<std::mutex> mlock(impl_->meta_mutex);
        prev_state = impl_->cached_live_state;
    }
    {
        std::lock_guard<std::mutex> mlock(impl_->meta_mutex);
        prev_audio_ref = impl_->last_audio_ref;
    }

    // Pause inference (WASAPI capture & visualizer keep running seamlessly during model reload!)
    impl_->destroy_engine_unlocked();

    EngineConfig new_cfg = impl_->config.engine_config;
    new_cfg.model_path = resolved_model;
    new_cfg.weight_type = resolved_weight;
    new_cfg.codec_f16_mode = resolved_codec;
    new_cfg.gpu_threads = resolved_threads;
    new_cfg.initial_style = (prev_state.style_source == "text") ? prev_state.style_text : std::string();
    new_cfg.use_mapper = prev_state.use_mapper;
    new_cfg.initial_controls = prev_state.controls;
    new_cfg.style_rvq_levels = prev_state.style_rvq_levels;
    new_cfg.listen_input = prev_state.listen_input;
    new_cfg.temperature = prev_state.temperature;
    new_cfg.top_k = prev_state.top_k;
    new_cfg.seed = prev_state.seed;

    try {
        auto new_engine = std::make_shared<Mrt3Engine>(new_cfg);

        if (prev_state.style_source == "audio" && prev_audio_ref.has_value()) {
            try {
                (void)new_engine->set_style_audio_pcm(
                    prev_audio_ref->samples, prev_audio_ref->sample_rate,
                    prev_audio_ref->channels, prev_audio_ref->label);
            } catch (...) {
            }
        }

        impl_->config.engine_config = new_cfg;
        {
            std::lock_guard<std::mutex> plock(impl_->ptr_mutex);
            impl_->engine = new_engine;
        }
        {
            std::lock_guard<std::mutex> mlock(impl_->meta_mutex);
            impl_->cached_live_state = new_engine->live_state();
            impl_->cached_load_ms = new_engine->load_time_ms();
            impl_->cached_warmup_ms = new_engine->warmup_time_ms();
        }
        impl_->refresh_vram_cache(new_engine, true);

        if (auto aud = impl_->get_audio_snapshot()) {
            if (mode_uses_magenta(impl_->current_mode())) {
                impl_->drain_capture_flag.store(true, std::memory_order_release);
                aud->reset_render_prime();
                aud->set_magenta_active(true);
                impl_->start_inference_worker_unlocked(new_engine, aud);
            }
        }
        impl_->clear_error();
        impl_->fatal_error.store(false, std::memory_order_release);
        return ReloadResult{new_engine->load_time_ms(), new_engine->warmup_time_ms()};
    } catch (const std::exception & e) {
        impl_->set_error(std::string("Engine reload failed: ") + e.what());
        throw;
    }
}

std::filesystem::path GenJamController::project_root() const { return impl_->config.project_root; }
std::filesystem::path GenJamController::recordings_dir() const { return impl_->config.project_root / "recordings"; }
std::vector<std::filesystem::path> GenJamController::model_search_dirs() const {
    return search_model_directories(impl_->config.project_root);
}

std::string GenJamController::build_state_json() {
    const auto eng = impl_->get_engine_snapshot();
    const auto aud = impl_->get_audio_snapshot();
    const MeterSnapshot meters = impl_->sample_meters();
    const RecordingState rec = impl_->snapshot_recording_state();
    const OperatingMode cur_mode = impl_->current_mode();
    const VizTapSource cur_tap = impl_->current_viz_tap();
    const bool demo = impl_->config.demo_mode;
    const bool engine_loaded = demo ? impl_->demo_engine_loaded.load(std::memory_order_acquire) : (eng != nullptr);

    if (!demo && eng) {
        impl_->refresh_vram_cache(eng, false);
    }

    LiveEngineState live{};
    TimingSummary timing{};
    uint64_t total_frames = 0;
    double load_ms = 0.0;
    double warmup_ms = 0.0;
    if (demo) {
        {
            std::lock_guard<std::mutex> mlock(impl_->meta_mutex);
            live = impl_->cached_live_state;
            load_ms = impl_->cached_load_ms;
            warmup_ms = impl_->cached_warmup_ms;
        }
        if (engine_loaded) {
            {
                std::lock_guard<std::mutex> tlock(impl_->demo_timing_mutex);
                timing = impl_->demo_timing;
            }
            total_frames = impl_->demo_total_frames.load(std::memory_order_relaxed);
        }
    } else if (eng) {
        live = eng->live_state();
        timing = eng->rolling_timing_summary();
        total_frames = eng->total_frames_processed();
        load_ms = eng->load_time_ms();
        warmup_ms = eng->warmup_time_ms();
    } else {
        std::lock_guard<std::mutex> mlock(impl_->meta_mutex);
        live = impl_->cached_live_state;
        load_ms = impl_->cached_load_ms;
        warmup_ms = impl_->cached_warmup_ms;
    }

    AudioStats au_stats{};
    float wet_gain = 1.4f;
    float dry_gain = 0.0f;
    float input_gain = 1.0f;
    InputChannelMode input_chan = InputChannelMode::Stereo;
    if (aud) {
        au_stats = aud->stats();
        wet_gain = aud->wet_gain();
        dry_gain = aud->dry_gain();
        input_gain = aud->input_gain();
        input_chan = aud->input_channel_mode();
    } else {
        std::lock_guard<std::mutex> mlock(impl_->meta_mutex);
        wet_gain = impl_->cached_wet_gain;
        dry_gain = impl_->cached_dry_gain;
        input_gain = impl_->cached_input_gain;
        input_chan = impl_->cached_input_channel;
        if (demo && engine_loaded && mode_uses_magenta(cur_mode)) {
            au_stats.render_ring_frames = static_cast<size_t>(std::max(1, impl_->cached_buffer_frames)) * kFrameSamples;
        }
    }

    AudioEndpointState ep;
    std::string preset_name;
    int buf_frames = 2;
    {
        std::lock_guard<std::mutex> mlock(impl_->meta_mutex);
        ep = impl_->audio_ep_state;
        preset_name = impl_->active_preset_name;
        buf_frames = impl_->cached_buffer_frames;
    }

    VramInfo vram{};
    {
        std::lock_guard<std::mutex> vlock(impl_->vram_mutex);
        vram = impl_->cached_vram;
    }

    const std::string err = last_error();
    const std::string model_name = std::filesystem::path(live.model_path).filename().string();

    JsonPtr root(cJSON_CreateObject());
    cJSON_AddBoolToObject(root.get(), "ok", 1);
    cJSON_AddBoolToObject(root.get(), "demo_mode", demo ? 1 : 0);
    cJSON_AddStringToObject(root.get(), "mode", operating_mode_name(cur_mode));
    cJSON_AddBoolToObject(root.get(), "running", impl_->running.load(std::memory_order_acquire) ? 1 : 0);
    cJSON_AddBoolToObject(root.get(), "reloading", impl_->reloading.load(std::memory_order_acquire) ? 1 : 0);
    cJSON_AddBoolToObject(root.get(), "booting_engine", impl_->booting_engine.load(std::memory_order_acquire) ? 1 : 0);
    cJSON_AddBoolToObject(root.get(), "engine_loaded", engine_loaded ? 1 : 0);
    cJSON_AddBoolToObject(root.get(), "viz_active", mode_uses_visualizer(cur_mode) ? 1 : 0);
    cJSON_AddStringToObject(root.get(), "viz_tap", viz_tap_source_name(cur_tap));
    cJSON_AddStringToObject(root.get(), "error", err.c_str());

    cJSON * j_meters = cJSON_AddObjectToObject(root.get(), "meters");
    cJSON_AddNumberToObject(j_meters, "in_peak_db", round_decimals(safe_json_number(meters.in_peak_db, -120.0), 10.0));
    cJSON_AddNumberToObject(j_meters, "in_rms_db", round_decimals(safe_json_number(meters.in_rms_db, -120.0), 10.0));
    cJSON_AddNumberToObject(j_meters, "in_smooth_db", round_decimals(safe_json_number(meters.in_smooth_db, -120.0), 10.0));
    cJSON_AddNumberToObject(j_meters, "in_hold_db", round_decimals(safe_json_number(meters.in_hold_db, -120.0), 10.0));
    cJSON_AddStringToObject(j_meters, "in_status", meters.in_status.c_str());
    cJSON_AddNumberToObject(j_meters, "out_peak_db", round_decimals(safe_json_number(meters.out_peak_db, -120.0), 10.0));
    cJSON_AddNumberToObject(j_meters, "out_smooth_db", round_decimals(safe_json_number(meters.out_smooth_db, -120.0), 10.0));
    cJSON_AddNumberToObject(j_meters, "out_hold_db", round_decimals(safe_json_number(meters.out_hold_db, -120.0), 10.0));
    cJSON_AddBoolToObject(j_meters, "render_primed", meters.render_primed ? 1 : 0);

    cJSON * j_timing = cJSON_AddObjectToObject(root.get(), "timing");
    cJSON_AddNumberToObject(j_timing, "avg_ms", round_decimals(timing.total_avg_ms, 100.0));
    cJSON_AddNumberToObject(j_timing, "enc_ms", round_decimals(timing.enc_avg_ms, 100.0));
    cJSON_AddNumberToObject(j_timing, "tf_ms", round_decimals(timing.tf_avg_ms, 100.0));
    cJSON_AddNumberToObject(j_timing, "dec_ms", round_decimals(timing.dec_avg_ms, 100.0));
    cJSON_AddNumberToObject(j_timing, "p50_ms", round_decimals(timing.total_p50_ms, 100.0));
    cJSON_AddNumberToObject(j_timing, "p95_ms", round_decimals(timing.total_p95_ms, 100.0));
    cJSON_AddNumberToObject(j_timing, "max_ms", round_decimals(timing.total_max_ms, 100.0));
    cJSON_AddNumberToObject(j_timing, "rtf", round_decimals(timing.rtf, 1000.0));
    cJSON_AddNumberToObject(j_timing, "total_frames", static_cast<double>(total_frames));
    cJSON_AddNumberToObject(j_timing, "load_ms", round_decimals(load_ms, 10.0));
    cJSON_AddNumberToObject(j_timing, "warmup_ms", round_decimals(warmup_ms, 10.0));

    cJSON * j_vram = cJSON_AddObjectToObject(root.get(), "vram");
    cJSON_AddBoolToObject(j_vram, "available", vram.available ? 1 : 0);
    cJSON_AddNumberToObject(j_vram, "used_mb", round_decimals(vram.used_mb, 10.0));
    cJSON_AddNumberToObject(j_vram, "total_mb", round_decimals(vram.total_mb, 10.0));
    cJSON_AddNumberToObject(j_vram, "free_mb", round_decimals(vram.free_mb, 10.0));

    cJSON * j_rings = cJSON_AddObjectToObject(root.get(), "rings");
    cJSON_AddNumberToObject(j_rings, "capture_frames", static_cast<double>(au_stats.capture_ring_frames));
    cJSON_AddNumberToObject(j_rings, "render_frames", static_cast<double>(au_stats.render_ring_frames));
    cJSON_AddNumberToObject(j_rings, "overruns", static_cast<double>(au_stats.capture_overruns));
    cJSON_AddNumberToObject(j_rings, "underruns", static_cast<double>(au_stats.render_underruns));

    cJSON * j_params = cJSON_AddObjectToObject(root.get(), "params");
    cJSON_AddStringToObject(j_params, "role", target_role_name(live.controls.target_role));
    cJSON_AddStringToObject(j_params, "style", live.style_text.c_str());
    cJSON_AddStringToObject(j_params, "style_source", live.style_source.c_str());
    cJSON_AddStringToObject(j_params, "style_ref_name", live.style_ref_name.c_str());
    cJSON_AddBoolToObject(j_params, "use_mapper", live.use_mapper ? 1 : 0);
    cJSON_AddNumberToObject(j_params, "guidance", round_decimals(live.controls.guidance_scale, 100.0));
    cJSON_AddNumberToObject(j_params, "audio_guidance", round_decimals(live.controls.audio_guidance_scale, 100.0));
    cJSON_AddNumberToObject(j_params, "role_guidance", round_decimals(live.controls.role_guidance_scale, 100.0));
    cJSON_AddNumberToObject(j_params, "rvq", live.style_rvq_levels);
    cJSON_AddBoolToObject(j_params, "listen", live.listen_input ? 1 : 0);
    cJSON_AddNumberToObject(j_params, "wet_gain", round_decimals(wet_gain, 100.0));
    cJSON_AddNumberToObject(j_params, "dry_gain", round_decimals(dry_gain, 100.0));
    cJSON_AddNumberToObject(j_params, "input_gain", round_decimals(input_gain, 100.0));
    cJSON_AddStringToObject(j_params, "input_channel", input_channel_mode_name(input_chan));
    cJSON_AddNumberToObject(j_params, "buffer_frames", buf_frames);
    cJSON_AddNumberToObject(j_params, "temperature", round_decimals(live.temperature, 1000.0));
    cJSON_AddNumberToObject(j_params, "top_k", live.top_k);
    cJSON_AddNumberToObject(j_params, "seed", static_cast<double>(live.seed));
    cJSON_AddStringToObject(j_params, "active_preset", preset_name.c_str());

    add_audio_state_object(root.get(), "audio", ep);

    cJSON * j_engine = cJSON_AddObjectToObject(root.get(), "engine");
    cJSON_AddStringToObject(j_engine, "model_path", live.model_path.c_str());
    cJSON_AddStringToObject(j_engine, "model_name", model_name.c_str());
    cJSON_AddStringToObject(j_engine, "weight_type", live.weight_type.c_str());
    cJSON_AddStringToObject(j_engine, "codec_f16_mode", live.codec_f16_mode.c_str());
    cJSON_AddNumberToObject(j_engine, "gpu_threads", live.gpu_threads);

    add_recording_state_object(root.get(), "recording", rec);

    return dump_json(root.get());
}

std::string GenJamController::build_viz_json() const {
    const VizTelemetry v = impl_->dsp_analyzer.snapshot();
    JsonPtr root(cJSON_CreateObject());
    cJSON_AddBoolToObject(root.get(), "ok", 1);
    cJSON_AddNumberToObject(root.get(), "seq", static_cast<double>(v.seq));
    cJSON_AddNumberToObject(root.get(), "sample_rate", static_cast<double>(v.sample_rate));
    cJSON_AddStringToObject(root.get(), "tap_source", viz_tap_source_name(v.tap_source));
    cJSON_AddBoolToObject(root.get(), "active", v.active ? 1 : 0);
    cJSON_AddNumberToObject(root.get(), "db", round_decimals(safe_json_number(v.db, -120.0), 10.0));
    cJSON_AddNumberToObject(root.get(), "peak", round_decimals(safe_json_number(v.peak, 0.0), 1000.0));
    cJSON_AddNumberToObject(root.get(), "flux", round_decimals(safe_json_number(v.flux, 0.0), 100.0));
    cJSON_AddNumberToObject(root.get(), "pitch_hz", round_decimals(safe_json_number(v.pitch_hz, 0.0), 10.0));
    cJSON_AddNumberToObject(root.get(), "pitch_norm", round_decimals(safe_json_number(v.pitch_norm, 0.35), 1000.0));
    cJSON_AddNumberToObject(root.get(), "centroid", round_decimals(safe_json_number(v.centroid, 0.3), 1000.0));
    cJSON_AddNumberToObject(root.get(), "grit", round_decimals(safe_json_number(v.grit, 0.0), 1000.0));
    cJSON_AddNumberToObject(root.get(), "polyphony", round_decimals(safe_json_number(v.polyphony, 0.0), 1000.0));
    cJSON_AddNumberToObject(root.get(), "valence", round_decimals(safe_json_number(v.valence, 0.0), 1000.0));
    cJSON_AddNumberToObject(root.get(), "crest_factor", round_decimals(safe_json_number(v.crest_factor, 0.0), 1000.0));
    cJSON_AddNumberToObject(root.get(), "beat_phase", round_decimals(safe_json_number(v.beat_phase, 0.0), 1000.0));
    cJSON_AddNumberToObject(root.get(), "bpm", round_decimals(safe_json_number(v.bpm, 0.0), 10.0));
    cJSON_AddBoolToObject(root.get(), "bpm_locked", v.bpm_locked ? 1 : 0);
    const std::string ch = chord_or_key_name(v.chord_code);
    const std::string ky = chord_or_key_name(v.key_code);
    cJSON_AddStringToObject(root.get(), "chord", ch.c_str());
    cJSON_AddStringToObject(root.get(), "key", ky.c_str());
    cJSON_AddNumberToObject(root.get(), "key_score", round_decimals(safe_json_number(v.key_score, 0.0), 100.0));

    auto add_arr = [&](const char * name, const float * ptr, size_t len) {
        cJSON * arr = cJSON_AddArrayToObject(root.get(), name);
        for (size_t i = 0; i < len; ++i) {
            cJSON_AddItemToArray(arr, cJSON_CreateNumber(round_decimals(safe_json_number(ptr[i], 0.0), 10000.0)));
        }
    };
    add_arr("bands", v.bands.data(), v.bands.size());
    add_arr("spectrum", v.spectrum.data(), v.spectrum.size());
    add_arr("fast_chroma", v.fast_chroma.data(), v.fast_chroma.size());
    add_arr("slow_chroma", v.slow_chroma.data(), v.slow_chroma.size());
    add_arr("raw_head", v.raw_head.data(), v.raw_head.size());
    return dump_json(root.get());
}

}  // namespace genjam
