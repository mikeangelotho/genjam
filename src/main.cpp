#include "genjam_controller.h"
#include "genjam_types.h"
#include "web_server.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

std::atomic<bool> g_stop_requested{false};

BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    switch (ctrl_type) {
        case CTRL_C_EVENT:
        case CTRL_BREAK_EVENT:
        case CTRL_CLOSE_EVENT:
        case CTRL_SHUTDOWN_EVENT:
            g_stop_requested.store(true, std::memory_order_release);
            CancelIoEx(GetStdHandle(STD_INPUT_HANDLE), nullptr);
            return TRUE;
        default:
            return FALSE;
    }
}

struct CliOptions {
    bool show_help = false;
    bool list_devices = false;
    bool demo_mode = false;

    genjam::OperatingMode mode = genjam::OperatingMode::Both;
    genjam::VizTapSource viz_tap = genjam::VizTapSource::Input;

    std::filesystem::path model_path;
    std::string weight_type = "native";
    std::string codec_f16_mode = "decoder";
    int gpu_device = 0;
    int gpu_threads = 6;
    int cpu_threads = 0;

    std::string input_query;
    std::string output_query;
    genjam::InputChannelMode input_channel = genjam::InputChannelMode::Stereo;

    std::string preset_name;
    int32_t target_role = 3;  // bass+drums
    std::string style = "blues rock backing band";
    bool style_explicit = false;
    bool use_mapper = true;
    float guidance_scale = 1.4f;
    float audio_guidance_scale = 0.6f;
    float role_guidance_scale = 3.6f;
    int style_rvq_levels = 6;
    bool listen_input = true;

    float temperature = 1.0f;
    int top_k = 30;
    uint32_t seed = 0;

    float wet_gain = 1.4f;
    float dry_gain = 0.0f;
    float input_gain = 1.0f;
    bool input_gain_explicit = false;
    int buffer_frames = 2;

    std::filesystem::path record_path;
    std::filesystem::path record_mix_path;

    bool enable_ui = true;
    std::string ui_host = "127.0.0.1";
    int ui_port = 8765;
    bool no_browser = false;
    bool sync_boot = false;
};

void print_usage() {
    std::cout <<
R"(GenJam - Unified Live Guitar Visualizer (jam-ear) + Real-Time Magenta RT3 Accompaniment Rig

Usage:
  genjam [options]

Mode & Visualizer Options:
  --mode <mode>                  both | visualizer | magenta (default: both)
  --tap <source>                 Visualizer audio tap: input | band | mix (default: input)
  --demo                         Silent synthetic 118 BPM demo mode (no audio hardware or CUDA GPU required)

Device Options:
  --list-devices                 List active Windows WASAPI capture/render devices and exit
  --input <index|substring>      Capture device (default: auto-select Fender Mustang LT, else default)
  --output <index|substring>     Playback device (default: system default playback device)
  --input-channel <mode>         stereo | left | right | mix (default: stereo)
  --buffer-frames <int>          Render jitter buffer in 40 ms frames (default: 2 = 80 ms)

Model & GPU Options:
  --model <path>                 Path to MRT3 GGUF (auto-searches GenJam/models and ../magenta-rt3-guitar/models)
  --weight-type <type>           native | q8_0 | q4_k | q4_0 | f16 (default: native)
  --codec-f16-mode <mode>        decoder | all | off (default: decoder)
  --device <int>                 CUDA GPU device index (default: 0)
  --gpu-threads <int>            Host threads on CUDA context (default: 6)
  --threads <int>                CPU threads for MusicCoCa text encoder (default: auto)
  --sync-boot                    Wait for CUDA warmup before serving HTTP UI

Musical & Mixing Controls:
  --preset <name>                Apply preset (lofi|lofi-keys|blues|funk|jazz|piano|rhodes|synth|rock|drums)
  --role <name>                  bass+drums | drums | bass | other | bass+other |
                                 drums+other | bass+drums+other | masked (default: bass+drums)
  --style "<text>"               Style prompt (default: "blues rock backing band")
  --no-mapper                    Disable MusicCoCa text-to-music mapper
  --guidance <float>             Style guidance scale [-1.0..4.0] (default: 1.4)
  --audio-guidance <float>       Audio/guitar guidance scale [0.0..2.0] (default: 0.6)
  --role-guidance <float>        Role guidance scale [-1.0..4.0] (default: 3.6)
  --rvq <0..12>                  Style RVQ depth (default: 6)
  --temp <float>                 Sampling temperature (default: 1.0)
  --top-k <int>                  Sampling top-k [0..1024] (default: 30)
  --seed <uint32>                PRNG seed (default: 0)
  --wet-gain <float>             Accompaniment output gain (default: 1.4)
  --dry-gain <float>             Direct guitar monitor gain (default: 0.0 for Mustang LT)
  --input-gain <float>           Capture input gain (default: 3.0 for Mustang LT, 1.0 otherwise)
  --no-listen                    Start with guitar listening disabled (free-run backing band)

Recording & Rack UI Options:
  --record <path.wav>            Stream-record wet accompaniment (48 kHz 16-bit stereo WAV)
  --record-mix <path.wav>        Stream-record guitar + accompaniment mix (48 kHz 16-bit stereo WAV)
  --ui / --no-ui                 Enable or disable embedded Web Rack UI (default: --ui enabled)
  --ui-host <addr>               Web UI bind host (default: 127.0.0.1)
  --ui-port <int>                Web UI HTTP port (default: 8765)
  --no-browser                   Do not auto-open Edge/browser window on startup
)";
}

std::string require_arg(int argc, char ** argv, int & i, const char * flag) {
    if (i + 1 >= argc) {
        throw std::runtime_error(std::string("Missing value after ") + flag);
    }
    return argv[++i];
}

CliOptions parse_cli(int argc, char ** argv) {
    CliOptions opt;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            opt.show_help = true;
        } else if (arg == "--list-devices") {
            opt.list_devices = true;
        } else if (arg == "--demo") {
            opt.demo_mode = true;
        } else if (arg == "--mode") {
            const auto val = require_arg(argc, argv, i, "--mode");
            const auto parsed = genjam::parse_operating_mode(val);
            if (!parsed) throw std::runtime_error("Invalid --mode '" + val + "' (expected both|visualizer|magenta)");
            opt.mode = *parsed;
        } else if (arg == "--tap") {
            const auto val = require_arg(argc, argv, i, "--tap");
            const auto parsed = genjam::parse_viz_tap_source(val);
            if (!parsed) throw std::runtime_error("Invalid --tap '" + val + "' (expected input|band|mix)");
            opt.viz_tap = *parsed;
        } else if (arg == "--model") {
            opt.model_path = require_arg(argc, argv, i, "--model");
        } else if (arg == "--weight-type") {
            opt.weight_type = require_arg(argc, argv, i, "--weight-type");
        } else if (arg == "--codec-f16") {
            opt.codec_f16_mode = "decoder";
        } else if (arg == "--no-codec-f16") {
            opt.codec_f16_mode = "off";
        } else if (arg == "--codec-f16-mode") {
            const auto val = genjam::to_lower_ascii(require_arg(argc, argv, i, "--codec-f16-mode"));
            if (val != "all" && val != "decoder" && val != "off") {
                throw std::runtime_error("Invalid --codec-f16-mode: " + val);
            }
            opt.codec_f16_mode = val;
        } else if (arg == "--device") {
            opt.gpu_device = std::stoi(require_arg(argc, argv, i, "--device"));
        } else if (arg == "--gpu-threads") {
            opt.gpu_threads = std::stoi(require_arg(argc, argv, i, "--gpu-threads"));
        } else if (arg == "--threads") {
            opt.cpu_threads = std::stoi(require_arg(argc, argv, i, "--threads"));
        } else if (arg == "--input") {
            opt.input_query = require_arg(argc, argv, i, "--input");
        } else if (arg == "--output") {
            opt.output_query = require_arg(argc, argv, i, "--output");
        } else if (arg == "--input-channel") {
            const auto val = require_arg(argc, argv, i, "--input-channel");
            const auto parsed = genjam::parse_input_channel_mode(val);
            if (!parsed) throw std::runtime_error("Invalid --input-channel: " + val);
            opt.input_channel = *parsed;
        } else if (arg == "--preset") {
            const auto val = require_arg(argc, argv, i, "--preset");
            const auto * preset = genjam::find_preset(val);
            if (!preset) throw std::runtime_error("Unknown --preset '" + val + "'");
            opt.preset_name = preset->name;
            opt.target_role = preset->role;
            opt.style = preset->style;
            opt.style_explicit = true;
            opt.guidance_scale = preset->guidance;
            opt.audio_guidance_scale = preset->audio_guidance;
            opt.role_guidance_scale = preset->role_guidance;
            opt.style_rvq_levels = preset->rvq;
        } else if (arg == "--role") {
            const auto val = require_arg(argc, argv, i, "--role");
            const auto parsed = genjam::parse_target_role(val);
            if (!parsed) throw std::runtime_error("Invalid --role: " + val);
            opt.target_role = *parsed;
        } else if (arg == "--style") {
            opt.style = require_arg(argc, argv, i, "--style");
            opt.style_explicit = true;
        } else if (arg == "--no-mapper") {
            opt.use_mapper = false;
        } else if (arg == "--guidance") {
            opt.guidance_scale = std::stof(require_arg(argc, argv, i, "--guidance"));
        } else if (arg == "--audio-guidance") {
            opt.audio_guidance_scale = std::stof(require_arg(argc, argv, i, "--audio-guidance"));
        } else if (arg == "--role-guidance") {
            opt.role_guidance_scale = std::stof(require_arg(argc, argv, i, "--role-guidance"));
        } else if (arg == "--rvq") {
            opt.style_rvq_levels = std::stoi(require_arg(argc, argv, i, "--rvq"));
        } else if (arg == "--temp") {
            opt.temperature = std::stof(require_arg(argc, argv, i, "--temp"));
        } else if (arg == "--top-k") {
            opt.top_k = std::stoi(require_arg(argc, argv, i, "--top-k"));
        } else if (arg == "--seed") {
            opt.seed = static_cast<uint32_t>(std::stoul(require_arg(argc, argv, i, "--seed")));
        } else if (arg == "--wet-gain") {
            opt.wet_gain = std::stof(require_arg(argc, argv, i, "--wet-gain"));
        } else if (arg == "--dry-gain") {
            opt.dry_gain = std::stof(require_arg(argc, argv, i, "--dry-gain"));
        } else if (arg == "--input-gain") {
            opt.input_gain = std::stof(require_arg(argc, argv, i, "--input-gain"));
            opt.input_gain_explicit = true;
        } else if (arg == "--buffer-frames") {
            opt.buffer_frames = std::stoi(require_arg(argc, argv, i, "--buffer-frames"));
        } else if (arg == "--no-listen") {
            opt.listen_input = false;
        } else if (arg == "--record") {
            opt.record_path = require_arg(argc, argv, i, "--record");
        } else if (arg == "--record-mix") {
            opt.record_mix_path = require_arg(argc, argv, i, "--record-mix");
        } else if (arg == "--ui") {
            opt.enable_ui = true;
        } else if (arg == "--no-ui") {
            opt.enable_ui = false;
        } else if (arg == "--ui-host") {
            opt.ui_host = require_arg(argc, argv, i, "--ui-host");
        } else if (arg == "--ui-port") {
            opt.ui_port = std::stoi(require_arg(argc, argv, i, "--ui-port"));
        } else if (arg == "--no-browser") {
            opt.no_browser = true;
        } else if (arg == "--sync-boot") {
            opt.sync_boot = true;
        } else {
            throw std::runtime_error("Unknown option: " + arg + " (use --help)");
        }
    }

    if (!genjam::validate_guidance_scales(opt.guidance_scale, opt.audio_guidance_scale, opt.role_guidance_scale)) {
        throw std::runtime_error("Guidance scale out of range");
    }
    if (opt.style_rvq_levels < 0 || opt.style_rvq_levels > 12) {
        throw std::runtime_error("--rvq must be in [0, 12]");
    }
    if (opt.temperature < 0.0f || opt.top_k < 0 || opt.top_k > 1024) {
        throw std::runtime_error("--temp must be >= 0 and --top-k in [0, 1024]");
    }
    if (opt.buffer_frames < 1 || opt.buffer_frames > 25) {
        throw std::runtime_error("--buffer-frames must be in [1, 25]");
    }
    if (opt.ui_port < 1 || opt.ui_port > 65535) {
        throw std::runtime_error("--ui-port must be in [1, 65535]");
    }
    return opt;
}

void print_device_list(const genjam::AudioDeviceList & list) {
    std::cout << "\n=== WASAPI Capture Devices (Input) ===\n";
    for (size_t i = 0; i < list.capture.size(); ++i) {
        const auto & d = list.capture[i];
        std::cout << "  [" << i << "] " << d.name
                  << " (" << d.native_sample_rate << " Hz, " << d.native_channels << " ch)";
        if (d.is_mustang_lt) std::cout << "  <-- [FENDER MUSTANG LT AUTO-DETECTED]";
        if (d.is_default) std::cout << "  [DEFAULT]";
        std::cout << "\n";
    }
    std::cout << "\n=== WASAPI Render Devices (Output) ===\n";
    for (size_t i = 0; i < list.render.size(); ++i) {
        const auto & d = list.render[i];
        std::cout << "  [" << i << "] " << d.name
                  << " (" << d.native_sample_rate << " Hz, " << d.native_channels << " ch)";
        if (d.is_mustang_lt) std::cout << "  [FENDER MUSTANG LT]";
        if (d.is_default) std::cout << "  [DEFAULT]";
        std::cout << "\n";
    }
    std::cout << std::endl;
}

std::string trim_copy(std::string_view s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return std::string(s.substr(start, end - start));
}

void print_console_help() {
    std::cout <<
R"(GenJam Console Commands:
  mode <both|visualizer|magenta>  Switch operating mode live
  tap <input|band|mix>            Switch visualizer signal tap
  unload                          Eject CUDA model and free VRAM (switches to visualizer)
  preset [name]                   Apply or list presets
  style <text|clear>              Update accompaniment style prompt
  role <name>                     Change role (bass+drums|drums|bass|other|...|masked)
  listen on|off                   Toggle listening to guitar input
  wet <f> | dry <f> | in <f>      Adjust mixer channel gains
  reset                           Reset MRT3 groove state
  status                          Print live audio, DSP, and GPU telemetry
  quit                            Stop and exit cleanly
)";
}

}  // namespace

int main(int argc, char ** argv) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);

    try {
        CliOptions opt = parse_cli(argc, argv);
        if (opt.show_help) {
            print_usage();
            return 0;
        }
        if (opt.list_devices) {
            print_device_list(genjam::list_audio_devices());
            return 0;
        }

        const auto project_root = genjam::find_project_root();
        if (opt.demo_mode) {
            if (!opt.style_explicit) {
                if (const auto * preset = genjam::find_preset("funk")) {
                    opt.preset_name = preset->name;
                    opt.target_role = preset->role;
                    opt.style = preset->style;
                    opt.guidance_scale = preset->guidance;
                    opt.audio_guidance_scale = preset->audio_guidance;
                    opt.role_guidance_scale = preset->role_guidance;
                    opt.style_rvq_levels = preset->rvq;
                }
            }
            if (opt.model_path.empty()) {
                opt.model_path = "models/magenta-rt3-base-q4_k.gguf";
            }
        } else if (opt.model_path.empty()) {
            opt.model_path = genjam::auto_find_model_path(project_root);
        }

        genjam::GenJamConfig cfg;
        cfg.demo_mode = opt.demo_mode;
        cfg.initial_mode = opt.mode;
        cfg.initial_viz_tap = opt.viz_tap;
        cfg.project_root = project_root;
        cfg.input_query = opt.input_query;
        cfg.output_query = opt.output_query;
        cfg.input_channel = opt.input_channel;
        cfg.wet_gain = opt.wet_gain;
        cfg.dry_gain = opt.dry_gain;
        cfg.input_gain = opt.input_gain;
        cfg.input_gain_explicit = opt.input_gain_explicit;
        cfg.buffer_frames = opt.buffer_frames;
        cfg.active_preset = opt.preset_name;
        cfg.initial_record_wet_path = opt.record_path;
        cfg.initial_record_mix_path = opt.record_mix_path;

        cfg.engine_config.model_path = opt.model_path;
        cfg.engine_config.weight_type = opt.weight_type;
        cfg.engine_config.codec_f16_mode = opt.codec_f16_mode;
        cfg.engine_config.gpu_device = opt.gpu_device;
        cfg.engine_config.gpu_threads = opt.gpu_threads;
        cfg.engine_config.cpu_threads = opt.cpu_threads;
        cfg.engine_config.initial_style = opt.style;
        cfg.engine_config.use_mapper = opt.use_mapper;
        cfg.engine_config.initial_controls = {
            opt.target_role,
            opt.guidance_scale,
            opt.audio_guidance_scale,
            opt.role_guidance_scale,
        };
        cfg.engine_config.style_rvq_levels = opt.style_rvq_levels;
        cfg.engine_config.listen_input = opt.listen_input;
        cfg.engine_config.temperature = opt.temperature;
        cfg.engine_config.top_k = opt.top_k;
        cfg.engine_config.seed = opt.seed;

        genjam::GenJamController controller(cfg);
        genjam::AudioEndpointState ep;
        try {
            ep = controller.resolve_initial_devices();
        } catch (const std::exception &) {
            print_device_list(genjam::list_audio_devices());
            throw;
        }

        std::cout << "\n==================== GenJam Studio Rig ====================\n";
        if (opt.demo_mode) {
            std::cout << "  Runtime          : DEMO MODE (synthetic 118 BPM stems + simulated MRT-3, silent)\n";
        }
        std::cout << "  Operating Mode   : " << genjam::operating_mode_name(opt.mode)
                  << "  | Viz Tap: " << genjam::viz_tap_source_name(opt.viz_tap) << "\n";
        std::cout << "  Input  (Capture) : [" << ep.input_index << "] " << ep.input_name
                  << " (" << ep.input_native_rate << " Hz)"
                  << (ep.input_is_mustang ? " [MUSTANG LT]" : "") << "\n";
        if (ep.output_index >= 0) {
            std::cout << "  Output (Render)  : [" << ep.output_index << "] " << ep.output_name
                      << " (" << ep.output_native_rate << " Hz)\n";
        }
        std::cout << "  Input Gain       : " << ep.effective_input_gain << "x"
                  << (ep.mustang_auto_gain ? " (Mustang +9.5 dB auto)" : "")
                  << " | wet=" << opt.wet_gain << "x  dry=" << opt.dry_gain << "x\n";
        std::cout << "  MRT3 Model       : "
                  << (opt.model_path.empty() ? "(none found - visualizer-only available)" : opt.model_path.string())
                  << "\n";
        if (opt.enable_ui) {
            std::cout << "  Rack UI Server   : http://" << opt.ui_host << ":" << opt.ui_port << "\n";
        }
        std::cout << "===========================================================\n" << std::flush;

        // Start audio + DSP immediately; CUDA MRT3 boots asynchronously when enabled so Rack UI opens in <0.5s!
        controller.start(!opt.sync_boot);

        std::unique_ptr<genjam::WebServer> web;
        if (opt.enable_ui) {
            web = std::make_unique<genjam::WebServer>(controller, opt.ui_host, opt.ui_port);
            web->start();
            std::cout << "[GenJam] Rack UI live at " << web->url()
                      << " (ui=" << web->resolved_ui_dir().string() << ")\n" << std::flush;
            if (!opt.no_browser) {
                genjam::open_url_in_browser(web->url());
            }
        }

        std::cout << "[GenJam] Ready! Type 'help' for commands or 'quit' / Ctrl+C to exit.\n" << std::flush;

        std::string line;
        bool stdin_eof = false;
        while (!g_stop_requested.load(std::memory_order_acquire)) {
            std::cout << "genjam> " << std::flush;
            if (!std::getline(std::cin, line)) {
                stdin_eof = true;
                break;
            }
            if (g_stop_requested.load(std::memory_order_acquire)) break;

            const std::string trimmed = trim_copy(line);
            if (trimmed.empty()) continue;

            std::istringstream iss(trimmed);
            std::string cmd;
            iss >> cmd;
            cmd = genjam::to_lower_ascii(cmd);

            try {
                if (cmd == "quit" || cmd == "exit" || cmd == "q") {
                    break;
                } else if (cmd == "help" || cmd == "?") {
                    print_console_help();
                } else if (cmd == "mode") {
                    std::string m;
                    iss >> m;
                    if (auto parsed = genjam::parse_operating_mode(m)) {
                        const auto r = controller.set_mode(*parsed, false);
                        std::cout << "  Mode -> " << genjam::operating_mode_name(r.mode)
                                  << (r.booting_engine ? " (warming CUDA...)" : "") << "\n";
                    } else {
                        std::cout << "  Usage: mode both|visualizer|magenta\n";
                    }
                } else if (cmd == "tap") {
                    std::string s;
                    iss >> s;
                    if (auto parsed = genjam::parse_viz_tap_source(s)) {
                        controller.set_viz_tap(*parsed);
                        std::cout << "  Viz tap -> " << genjam::viz_tap_source_name(*parsed) << "\n";
                    } else {
                        std::cout << "  Usage: tap input|band|mix\n";
                    }
                } else if (cmd == "unload") {
                    controller.unload_engine();
                    std::cout << "  CUDA model ejected (VRAM freed). Mode -> visualizer.\n";
                } else if (cmd == "preset") {
                    std::string name;
                    iss >> name;
                    if (name.empty()) {
                        for (const auto & p : genjam::builtin_presets()) {
                            std::cout << "  " << std::left << std::setw(11) << p.name << " - " << p.description << "\n";
                        }
                        std::cout << std::right;
                    } else {
                        const double ms = controller.apply_preset(name);
                        std::cout << "  Preset -> " << name << " (" << std::fixed << std::setprecision(1) << ms << " ms)\n";
                    }
                } else if (cmd == "style") {
                    std::string rest;
                    std::getline(iss, rest);
                    rest = trim_copy(rest);
                    if (genjam::to_lower_ascii(rest) == "clear") {
                        controller.set_style_text("");
                        std::cout << "  Style cleared.\n";
                    } else if (!rest.empty()) {
                        const double ms = controller.set_style_text(rest);
                        std::cout << "  Style -> \"" << rest << "\" (" << std::fixed << std::setprecision(1) << ms << " ms)\n";
                    }
                } else if (cmd == "role") {
                    std::string r;
                    iss >> r;
                    if (auto parsed = genjam::parse_target_role(r)) {
                        controller.set_target_role(*parsed);
                        std::cout << "  Role -> " << genjam::target_role_name(*parsed) << "\n";
                    } else {
                        std::cout << "  Invalid role.\n";
                    }
                } else if (cmd == "listen") {
                    std::string fl;
                    iss >> fl;
                    fl = genjam::to_lower_ascii(fl);
                    if (fl == "on" || fl == "1") {
                        controller.set_listen_input(true);
                        std::cout << "  Listen -> ON\n";
                    } else if (fl == "off" || fl == "0") {
                        controller.set_listen_input(false);
                        std::cout << "  Listen -> OFF\n";
                    }
                } else if (cmd == "wet") {
                    float v = 1.4f;
                    if (iss >> v) { controller.set_wet_gain(v); std::cout << "  Wet -> " << v << "\n"; }
                } else if (cmd == "dry") {
                    float v = 0.0f;
                    if (iss >> v) { controller.set_dry_gain(v); std::cout << "  Dry -> " << v << "\n"; }
                } else if (cmd == "in") {
                    float v = 1.0f;
                    if (iss >> v) { controller.set_input_gain(v); std::cout << "  In -> " << v << "\n"; }
                } else if (cmd == "reset") {
                    controller.request_reset();
                    std::cout << "  Groove reset requested.\n";
                } else if (cmd == "status") {
                    const auto v = controller.viz_snapshot();
                    std::cout << "  Mode: " << genjam::operating_mode_name(controller.mode())
                              << " | Tap: " << genjam::viz_tap_source_name(controller.viz_tap())
                              << " | Engine: " << (controller.is_engine_loaded() ? "LOADED" : (controller.is_booting_engine() ? "BOOTING" : "STANDBY"))
                              << "\n  DSP : " << std::fixed << std::setprecision(1) << v.db << " dB"
                              << " | BPM=" << v.bpm << (v.bpm_locked ? "*" : "")
                              << " | Chord=" << genjam::chord_or_key_name(v.chord_code)
                              << " | Key=" << genjam::chord_or_key_name(v.key_code)
                              << " | Pitch=" << v.pitch_hz << " Hz\n";
                } else {
                    std::cout << "  Unknown command '" << cmd << "'. Type 'help'.\n";
                }
            } catch (const std::exception & e) {
                std::cout << "  Error: " << e.what() << "\n";
            }
        }

        if (stdin_eof && opt.enable_ui && !g_stop_requested.load(std::memory_order_acquire)) {
            std::cout << "\n[GenJam] Stdin closed; Rack UI remains running at "
                      << web->url() << " until Ctrl+C or termination.\n" << std::flush;
            while (!g_stop_requested.load(std::memory_order_acquire)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }

        std::cout << "\n[GenJam] Shutting down cleanly...\n" << std::flush;
        if (web) web->stop();
        controller.stop();
        return 0;
    } catch (const std::exception & e) {
        std::cerr << "[GenJam] Fatal error: " << e.what() << "\n";
        return 1;
    }
}
