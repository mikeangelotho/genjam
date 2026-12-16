#include "web_server.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

// Include cpp-httplib BEFORE <windows.h> so <winsock2.h> precedes <windows.h>.
#include <httplib.h>
#include <cJSON.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace genjam {
namespace {

constexpr size_t kMaxHttpPayloadBytes = 64ULL * 1024ULL * 1024ULL;

std::filesystem::path get_executable_dir() {
    wchar_t buf[MAX_PATH] = {};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return std::filesystem::current_path();
    }
    return std::filesystem::path(buf).parent_path();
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

JsonPtr parse_json_object(const std::string & body) {
    if (body.empty()) {
        return JsonPtr(cJSON_CreateObject());
    }
    JsonPtr doc(cJSON_ParseWithLength(body.c_str(), body.size()));
    if (!doc || !cJSON_IsObject(doc.get())) {
        throw std::runtime_error("Request body must be a valid JSON object");
    }
    return doc;
}

double round_decimals(double v, double scale) noexcept {
    if (!std::isfinite(v)) return 0.0;
    return std::round(v * scale) / scale;
}

void send_json(httplib::Response & res, int status, const cJSON * obj) {
    res.status = status;
    res.set_header("Cache-Control", "no-store");
    res.set_content(dump_json(obj), "application/json; charset=utf-8");
}

void send_json_raw(httplib::Response & res, int status, std::string json_str) {
    res.status = status;
    res.set_header("Cache-Control", "no-store");
    res.set_content(std::move(json_str), "application/json; charset=utf-8");
}

void send_error(httplib::Response & res, int status, const std::string & msg) {
    JsonPtr root(cJSON_CreateObject());
    cJSON_AddBoolToObject(root.get(), "ok", 0);
    cJSON_AddStringToObject(root.get(), "error", msg.c_str());
    send_json(res, status, root.get());
}

bool is_safe_asset_name(const std::string & name) {
    if (name.empty() || name.size() > 128) return false;
    for (unsigned char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        if (!ok) return false;
    }
    if (name.find("..") != std::string::npos) return false;
    return true;
}

void serve_file(const std::filesystem::path & path,
                const char * content_type,
                httplib::Response & res) {
    std::error_code ec;
    if (path.empty() || !std::filesystem::is_regular_file(path, ec)) {
        res.status = 404;
        res.set_header("Cache-Control", "no-store");
        res.set_content("Not found", "text/plain; charset=utf-8");
        return;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        res.status = 500;
        res.set_header("Cache-Control", "no-store");
        res.set_content("Failed to read file", "text/plain; charset=utf-8");
        return;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    res.status = 200;
    res.set_header("Cache-Control", "no-store");
    res.set_content(ss.str(), content_type);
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

}  // namespace

struct WebServer::Impl {
    Impl(GenJamController & ctrl, std::string h, int p)
        : controller(ctrl), host(std::move(h)), port(p) {
        server.set_payload_max_length(kMaxHttpPayloadBytes);
        server.set_keep_alive_max_count(10000);
        ui_dir = find_ui_dir();
        register_routes();
    }

    ~Impl() {
        stop();
    }

    std::filesystem::path find_ui_dir() const {
        const auto exe_dir = get_executable_dir();
        const auto cwd = std::filesystem::current_path();
        const auto root = controller.project_root();

        const std::vector<std::filesystem::path> candidates = {
            root / "ui",
            cwd / "ui",
            exe_dir / "ui",
            exe_dir.parent_path() / "ui",
            exe_dir.parent_path().parent_path() / "ui",
        };
        std::error_code ec;
        for (const auto & p : candidates) {
            if (!p.empty() && std::filesystem::is_regular_file(p / "index.html", ec)) {
                return std::filesystem::weakly_canonical(p, ec);
            }
        }
        return {};
    }

    void register_routes() {
        // Static UI routes (using canonical ui_dir cached on startup)
        server.Get("/", [this](const httplib::Request &, httplib::Response & res) {
            serve_file(ui_dir.empty() ? std::filesystem::path() : (ui_dir / "index.html"),
                       "text/html; charset=utf-8", res);
        });

        server.Get(R"(/css/([A-Za-z0-9._-]+))", [this](const httplib::Request & req, httplib::Response & res) {
            const std::string name = req.matches[1];
            if (!is_safe_asset_name(name)) {
                res.status = 400;
                res.set_content("Invalid filename", "text/plain");
                return;
            }
            serve_file(ui_dir.empty() ? std::filesystem::path() : (ui_dir / "css" / name),
                       "text/css; charset=utf-8", res);
        });

        server.Get(R"(/js/([A-Za-z0-9._-]+))", [this](const httplib::Request & req, httplib::Response & res) {
            const std::string name = req.matches[1];
            if (!is_safe_asset_name(name)) {
                res.status = 400;
                res.set_content("Invalid filename", "text/plain");
                return;
            }
            serve_file(ui_dir.empty() ? std::filesystem::path() : (ui_dir / "js" / name),
                       "text/javascript; charset=utf-8", res);
        });

        // Unified state (15 Hz polling)
        server.Get("/api/state", [this](const httplib::Request &, httplib::Response & res) {
            try {
                send_json_raw(res, 200, controller.build_state_json());
            } catch (const std::exception & e) {
                send_error(res, 500, e.what());
            }
        });

        // 60 Hz ultra-fast binary DSP visualizer packet (3,392 bytes)
        server.Get("/api/viz", [this](const httplib::Request &, httplib::Response & res) {
            try {
                const VizBinaryPacket pkt = controller.viz_binary_snapshot();
                res.status = 200;
                res.set_header("Cache-Control", "no-store");
                res.set_content(reinterpret_cast<const char *>(&pkt), sizeof(pkt), "application/octet-stream");
            } catch (const std::exception & e) {
                send_error(res, 500, e.what());
            }
        });

        // JSON debug/test mirror of DSP visualizer telemetry
        server.Get("/api/viz/json", [this](const httplib::Request &, httplib::Response & res) {
            try {
                send_json_raw(res, 200, controller.build_viz_json());
            } catch (const std::exception & e) {
                send_error(res, 500, e.what());
            }
        });

        // Switch operating mode (visualizer | magenta | both)
        server.Post("/api/mode", [this](const httplib::Request & req, httplib::Response & res) {
            try {
                JsonPtr doc = parse_json_object(req.body);
                const cJSON * m_it = cJSON_GetObjectItemCaseSensitive(doc.get(), "mode");
                if (!m_it || !cJSON_IsString(m_it) || !m_it->valuestring) {
                    throw std::runtime_error("Missing required string field 'mode' (visualizer | magenta | both)");
                }
                const auto parsed = parse_operating_mode(m_it->valuestring);
                if (!parsed) {
                    throw std::runtime_error(std::string("Invalid mode: ") + m_it->valuestring);
                }
                bool unload_gpu = false;
                if (const cJSON * u_it = cJSON_GetObjectItemCaseSensitive(doc.get(), "unload_gpu")) {
                    if (cJSON_IsBool(u_it)) {
                        unload_gpu = cJSON_IsTrue(u_it) != 0;
                    }
                }

                const ModeSwitchResult r = controller.set_mode(*parsed, unload_gpu);
                JsonPtr out(cJSON_CreateObject());
                cJSON_AddBoolToObject(out.get(), "ok", 1);
                cJSON_AddStringToObject(out.get(), "mode", operating_mode_name(r.mode));
                cJSON_AddStringToObject(out.get(), "viz_tap", viz_tap_source_name(r.viz_tap));
                cJSON_AddBoolToObject(out.get(), "engine_loaded", r.engine_loaded ? 1 : 0);
                cJSON_AddBoolToObject(out.get(), "booting_engine", r.booting_engine ? 1 : 0);
                send_json(res, 200, out.get());
            } catch (const std::exception & e) {
                send_error(res, 400, e.what());
            }
        });

        // Switch visualizer tap source (input | band | mix)
        server.Post("/api/viz/tap", [this](const httplib::Request & req, httplib::Response & res) {
            try {
                JsonPtr doc = parse_json_object(req.body);
                const cJSON * s_it = cJSON_GetObjectItemCaseSensitive(doc.get(), "source");
                if (!s_it || !cJSON_IsString(s_it) || !s_it->valuestring) {
                    throw std::runtime_error("Missing required string field 'source' (input | band | mix)");
                }
                const auto parsed = parse_viz_tap_source(s_it->valuestring);
                if (!parsed) {
                    throw std::runtime_error(std::string("Invalid source: ") + s_it->valuestring);
                }
                const VizTapSource tap = controller.set_viz_tap(*parsed);
                JsonPtr out(cJSON_CreateObject());
                cJSON_AddBoolToObject(out.get(), "ok", 1);
                cJSON_AddStringToObject(out.get(), "viz_tap", viz_tap_source_name(tap));
                send_json(res, 200, out.get());
            } catch (const std::exception & e) {
                send_error(res, 400, e.what());
            }
        });

        // Explicitly eject CUDA engine and release 100% VRAM
        server.Post("/api/engine/unload", [this](const httplib::Request &, httplib::Response & res) {
            try {
                const ModeSwitchResult r = controller.unload_engine();
                JsonPtr out(cJSON_CreateObject());
                cJSON_AddBoolToObject(out.get(), "ok", 1);
                cJSON_AddStringToObject(out.get(), "mode", operating_mode_name(r.mode));
                cJSON_AddStringToObject(out.get(), "viz_tap", viz_tap_source_name(r.viz_tap));
                cJSON_AddBoolToObject(out.get(), "engine_loaded", r.engine_loaded ? 1 : 0);
                send_json(res, 200, out.get());
            } catch (const std::exception & e) {
                send_error(res, 500, e.what());
            }
        });

        // Audio devices (real WASAPI endpoints, or synthetic devices in --demo mode)
        server.Get("/api/devices", [this](const httplib::Request &, httplib::Response & res) {
            try {
                const auto devices = controller.list_devices();
                JsonPtr root(cJSON_CreateObject());
                cJSON_AddBoolToObject(root.get(), "ok", 1);

                auto append_list = [&](const char * key, const std::vector<AudioDeviceInfo> & list) {
                    cJSON * arr = cJSON_AddArrayToObject(root.get(), key);
                    for (size_t i = 0; i < list.size(); ++i) {
                        const auto & d = list[i];
                        cJSON * item = cJSON_CreateObject();
                        cJSON_AddNumberToObject(item, "index", static_cast<double>(i));
                        cJSON_AddStringToObject(item, "id", d.id.c_str());
                        cJSON_AddStringToObject(item, "name", d.name.c_str());
                        cJSON_AddNumberToObject(item, "native_rate", d.native_sample_rate);
                        cJSON_AddNumberToObject(item, "native_channels", d.native_channels);
                        cJSON_AddBoolToObject(item, "is_default", d.is_default ? 1 : 0);
                        cJSON_AddBoolToObject(item, "is_mustang", d.is_mustang_lt ? 1 : 0);
                        cJSON_AddItemToArray(arr, item);
                    }
                };
                append_list("capture", devices.capture);
                append_list("render", devices.render);
                send_json(res, 200, root.get());
            } catch (const std::exception & e) {
                send_error(res, 500, e.what());
            }
        });

        // Scan GenJam/models + sibling magenta-rt3-guitar/models
        server.Get("/api/models", [this](const httplib::Request &, httplib::Response & res) {
            try {
                struct ModelEntry {
                    std::string name;
                    std::string path;
                    double size_mb = 0.0;
                };
                std::vector<ModelEntry> entries;
                std::error_code ec;

                if (controller.is_demo_mode()) {
                    entries = {
                        {"magenta-rt3-base-q4_k.gguf", "models/magenta-rt3-base-q4_k.gguf", 1842.4},
                        {"magenta-rt3-base-q8_0.gguf", "models/magenta-rt3-base-q8_0.gguf", 3120.8},
                    };
                } else {
                    auto add_if_unique = [&](const std::filesystem::path & p) {
                        const auto canon = std::filesystem::weakly_canonical(p, ec);
                        const std::string p_str = canon.empty() ? p.string() : canon.string();
                        for (const auto & e : entries) {
                            if (to_lower_ascii(e.path) == to_lower_ascii(p_str)) return;
                        }
                        const auto sz = std::filesystem::file_size(p, ec);
                        entries.push_back({
                            p.filename().string(),
                            p_str,
                            static_cast<double>(sz) / (1024.0 * 1024.0)
                        });
                    };

                    for (const auto & dir : controller.model_search_dirs()) {
                        if (!std::filesystem::is_directory(dir, ec)) continue;
                        for (const auto & de : std::filesystem::directory_iterator(dir, ec)) {
                            if (!de.is_regular_file(ec)) continue;
                            if (to_lower_ascii(de.path().extension().string()) == ".gguf") {
                                add_if_unique(de.path());
                            }
                        }
                    }

                    if (auto eng = controller.engine_snapshot()) {
                        const auto cur = std::filesystem::path(eng->live_state().model_path);
                        if (std::filesystem::is_regular_file(cur, ec)) {
                            add_if_unique(cur);
                        }
                    }

                    std::sort(entries.begin(), entries.end(), [](const ModelEntry & a, const ModelEntry & b) {
                        return to_lower_ascii(a.name) < to_lower_ascii(b.name);
                    });
                }

                JsonPtr root(cJSON_CreateObject());
                cJSON_AddBoolToObject(root.get(), "ok", 1);
                cJSON * arr = cJSON_AddArrayToObject(root.get(), "models");
                for (const auto & m : entries) {
                    cJSON * item = cJSON_CreateObject();
                    cJSON_AddStringToObject(item, "name", m.name.c_str());
                    cJSON_AddStringToObject(item, "path", m.path.c_str());
                    cJSON_AddNumberToObject(item, "size_mb", round_decimals(m.size_mb, 10.0));
                    cJSON_AddItemToArray(arr, item);
                }
                send_json(res, 200, root.get());
            } catch (const std::exception & e) {
                send_error(res, 500, e.what());
            }
        });

        // Presets
        server.Get("/api/presets", [](const httplib::Request &, httplib::Response & res) {
            JsonPtr root(cJSON_CreateObject());
            cJSON_AddBoolToObject(root.get(), "ok", 1);
            cJSON * arr = cJSON_AddArrayToObject(root.get(), "presets");
            for (const auto & p : builtin_presets()) {
                cJSON * item = cJSON_CreateObject();
                cJSON_AddStringToObject(item, "name", p.name);
                cJSON_AddStringToObject(item, "description", p.description);
                cJSON_AddStringToObject(item, "role", target_role_name(p.role));
                cJSON_AddStringToObject(item, "style", p.style);
                cJSON_AddNumberToObject(item, "guidance", round_decimals(p.guidance, 100.0));
                cJSON_AddNumberToObject(item, "audio_guidance", round_decimals(p.audio_guidance, 100.0));
                cJSON_AddNumberToObject(item, "role_guidance", round_decimals(p.role_guidance, 100.0));
                cJSON_AddNumberToObject(item, "rvq", p.rvq);
                cJSON_AddItemToArray(arr, item);
            }
            send_json(res, 200, root.get());
        });

        // Instant musical & mixer params
        server.Post("/api/params", [this](const httplib::Request & req, httplib::Response & res) {
            try {
                JsonPtr doc = parse_json_object(req.body);
                cJSON * root = doc.get();

                std::optional<int32_t> role;
                std::optional<float> guidance;
                std::optional<float> audio_guidance;
                std::optional<float> role_guidance;
                std::optional<int> rvq;
                std::optional<bool> use_mapper;
                std::optional<bool> listen;
                std::optional<float> wet_gain;
                std::optional<float> dry_gain;
                std::optional<float> input_gain;
                std::optional<InputChannelMode> input_channel;

                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(root, "role")) {
                    if (!cJSON_IsString(it) || !it->valuestring) throw std::runtime_error("'role' must be a string");
                    const auto parsed = parse_target_role(it->valuestring);
                    if (!parsed) throw std::runtime_error(std::string("Invalid role: ") + it->valuestring);
                    role = *parsed;
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(root, "guidance")) {
                    if (!cJSON_IsNumber(it) || !std::isfinite(it->valuedouble)) throw std::runtime_error("'guidance' must be a finite number");
                    guidance = static_cast<float>(it->valuedouble);
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(root, "audio_guidance")) {
                    if (!cJSON_IsNumber(it) || !std::isfinite(it->valuedouble)) throw std::runtime_error("'audio_guidance' must be a finite number");
                    audio_guidance = static_cast<float>(it->valuedouble);
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(root, "role_guidance")) {
                    if (!cJSON_IsNumber(it) || !std::isfinite(it->valuedouble)) throw std::runtime_error("'role_guidance' must be a finite number");
                    role_guidance = static_cast<float>(it->valuedouble);
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(root, "rvq")) {
                    if (!cJSON_IsNumber(it) || !std::isfinite(it->valuedouble)) throw std::runtime_error("'rvq' must be an integer in [0, 12]");
                    rvq = static_cast<int>(std::llround(it->valuedouble));
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(root, "use_mapper")) {
                    if (!cJSON_IsBool(it)) throw std::runtime_error("'use_mapper' must be a boolean");
                    use_mapper = cJSON_IsTrue(it) != 0;
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(root, "listen")) {
                    if (!cJSON_IsBool(it)) throw std::runtime_error("'listen' must be a boolean");
                    listen = cJSON_IsTrue(it) != 0;
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(root, "wet_gain")) {
                    if (!cJSON_IsNumber(it) || !std::isfinite(it->valuedouble)) throw std::runtime_error("'wet_gain' must be a finite number");
                    wet_gain = static_cast<float>(it->valuedouble);
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(root, "dry_gain")) {
                    if (!cJSON_IsNumber(it) || !std::isfinite(it->valuedouble)) throw std::runtime_error("'dry_gain' must be a finite number");
                    dry_gain = static_cast<float>(it->valuedouble);
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(root, "input_gain")) {
                    if (!cJSON_IsNumber(it) || !std::isfinite(it->valuedouble)) throw std::runtime_error("'input_gain' must be a finite number");
                    input_gain = static_cast<float>(it->valuedouble);
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(root, "input_channel")) {
                    if (!cJSON_IsString(it) || !it->valuestring) throw std::runtime_error("'input_channel' must be a string");
                    const auto parsed = parse_input_channel_mode(it->valuestring);
                    if (!parsed) throw std::runtime_error(std::string("Invalid input_channel: ") + it->valuestring);
                    input_channel = *parsed;
                }

                if (role) controller.set_target_role(*role);
                if (guidance) controller.set_guidance_scale(*guidance);
                if (audio_guidance) controller.set_audio_guidance_scale(*audio_guidance);
                if (role_guidance) controller.set_role_guidance_scale(*role_guidance);
                if (rvq) controller.set_style_rvq_levels(*rvq);
                if (listen) controller.set_listen_input(*listen);
                if (wet_gain) controller.set_wet_gain(*wet_gain);
                if (dry_gain) controller.set_dry_gain(*dry_gain);
                if (input_gain) controller.set_input_gain(*input_gain);
                if (input_channel) controller.set_input_channel_mode(*input_channel);
                if (use_mapper) controller.set_use_mapper(*use_mapper);

                JsonPtr ok_obj(cJSON_CreateObject());
                cJSON_AddBoolToObject(ok_obj.get(), "ok", 1);
                send_json(res, 200, ok_obj.get());
            } catch (const std::exception & e) {
                send_error(res, 400, e.what());
            }
        });

        // Style text prompt
        server.Post("/api/style", [this](const httplib::Request & req, httplib::Response & res) {
            try {
                JsonPtr doc = parse_json_object(req.body);
                const cJSON * text_it = cJSON_GetObjectItemCaseSensitive(doc.get(), "text");
                if (!text_it || !cJSON_IsString(text_it) || !text_it->valuestring) {
                    throw std::runtime_error("Missing required string field 'text'");
                }
                std::optional<bool> mapper_override;
                if (const cJSON * m_it = cJSON_GetObjectItemCaseSensitive(doc.get(), "use_mapper")) {
                    if (!cJSON_IsBool(m_it)) throw std::runtime_error("'use_mapper' must be a boolean");
                    mapper_override = cJSON_IsTrue(m_it) != 0;
                }

                const double encode_ms = controller.set_style_text(text_it->valuestring, mapper_override);
                JsonPtr out(cJSON_CreateObject());
                cJSON_AddBoolToObject(out.get(), "ok", 1);
                cJSON_AddNumberToObject(out.get(), "encode_ms", round_decimals(encode_ms, 10.0));
                send_json(res, 200, out.get());
            } catch (const std::exception & e) {
                send_error(res, 400, e.what());
            }
        });

        // Audio style reference (.wav upload or path)
        server.Post("/api/style-ref", [this](const httplib::Request & req, httplib::Response & res) {
            try {
                const std::string ct = to_lower_ascii(req.get_header_value("Content-Type"));
                std::string label;
                double encode_ms = 0.0;

                if (ct.find("application/json") != std::string::npos) {
                    JsonPtr doc = parse_json_object(req.body);
                    const cJSON * path_it = cJSON_GetObjectItemCaseSensitive(doc.get(), "path");
                    if (!path_it || !cJSON_IsString(path_it) || !path_it->valuestring || path_it->valuestring[0] == '\0') {
                        throw std::runtime_error("Missing required string field 'path'");
                    }
                    encode_ms = controller.set_style_audio_file(std::filesystem::path(path_it->valuestring), label);
                } else if (req.is_multipart_form_data()) {
                    if (req.form.files.empty()) throw std::runtime_error("Multipart request contains no uploaded WAV file");
                    const auto & part = req.form.files.begin()->second;
                    const std::string hint = !part.filename.empty() ? part.filename : req.get_header_value("X-Filename", "reference.wav");
                    encode_ms = controller.set_style_audio_bytes(part.content, hint, label);
                } else {
                    if (req.body.empty()) throw std::runtime_error("Empty request body for /api/style-ref");
                    const std::string hint = req.get_header_value("X-Filename", "reference.wav");
                    encode_ms = controller.set_style_audio_bytes(req.body, hint, label);
                }

                JsonPtr out(cJSON_CreateObject());
                cJSON_AddBoolToObject(out.get(), "ok", 1);
                cJSON_AddStringToObject(out.get(), "name", label.c_str());
                cJSON_AddNumberToObject(out.get(), "encode_ms", round_decimals(encode_ms, 10.0));
                send_json(res, 200, out.get());
            } catch (const std::exception & e) {
                send_error(res, 400, e.what());
            }
        });

        // Apply preset
        server.Post("/api/preset", [this](const httplib::Request & req, httplib::Response & res) {
            try {
                JsonPtr doc = parse_json_object(req.body);
                const cJSON * name_it = cJSON_GetObjectItemCaseSensitive(doc.get(), "name");
                if (!name_it || !cJSON_IsString(name_it) || !name_it->valuestring) {
                    throw std::runtime_error("Missing required string field 'name'");
                }
                const double encode_ms = controller.apply_preset(name_it->valuestring);
                JsonPtr out(cJSON_CreateObject());
                cJSON_AddBoolToObject(out.get(), "ok", 1);
                cJSON_AddNumberToObject(out.get(), "encode_ms", round_decimals(encode_ms, 10.0));
                send_json(res, 200, out.get());
            } catch (const std::exception & e) {
                send_error(res, 400, e.what());
            }
        });

        // Sampling parameters
        server.Post("/api/sampling", [this](const httplib::Request & req, httplib::Response & res) {
            try {
                JsonPtr doc = parse_json_object(req.body);
                std::optional<float> temp;
                std::optional<int> top_k;
                std::optional<uint32_t> seed;

                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(doc.get(), "temperature")) {
                    if (!cJSON_IsNumber(it) || !std::isfinite(it->valuedouble) || it->valuedouble < 0.0) {
                        throw std::runtime_error("'temperature' must be a finite number >= 0");
                    }
                    temp = static_cast<float>(it->valuedouble);
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(doc.get(), "top_k")) {
                    if (!cJSON_IsNumber(it) || !std::isfinite(it->valuedouble) || it->valuedouble < 0.0 || it->valuedouble > 1024.0) {
                        throw std::runtime_error("'top_k' must be an integer in [0, 1024]");
                    }
                    top_k = static_cast<int>(std::llround(it->valuedouble));
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(doc.get(), "seed")) {
                    if (!cJSON_IsNumber(it) || !std::isfinite(it->valuedouble) || it->valuedouble < 0.0) {
                        throw std::runtime_error("'seed' must be a non-negative integer");
                    }
                    seed = static_cast<uint32_t>(std::llround(it->valuedouble));
                }

                controller.set_sampling_options(temp, top_k, seed);
                JsonPtr out(cJSON_CreateObject());
                cJSON_AddBoolToObject(out.get(), "ok", 1);
                send_json(res, 200, out.get());
            } catch (const std::exception & e) {
                send_error(res, 400, e.what());
            }
        });

        // Reset groove
        server.Post("/api/reset", [this](const httplib::Request &, httplib::Response & res) {
            try {
                controller.request_reset();
                JsonPtr out(cJSON_CreateObject());
                cJSON_AddBoolToObject(out.get(), "ok", 1);
                send_json(res, 200, out.get());
            } catch (const std::exception & e) {
                send_error(res, 500, e.what());
            }
        });

        // Audio device / buffer hot-swap
        server.Post("/api/audio", [this](const httplib::Request & req, httplib::Response & res) {
            try {
                JsonPtr doc = parse_json_object(req.body);
                std::optional<std::string> input_q;
                std::optional<std::string> output_q;
                std::optional<int> buf_frames;
                std::optional<InputChannelMode> chan;

                auto parse_dev_query = [](const cJSON * it, const char * field) -> std::string {
                    if (cJSON_IsString(it) && it->valuestring) return it->valuestring;
                    if (cJSON_IsNumber(it) && std::isfinite(it->valuedouble)) {
                        return std::to_string(static_cast<int>(std::llround(it->valuedouble)));
                    }
                    throw std::runtime_error(std::string("'") + field + "' must be a device index or string");
                };

                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(doc.get(), "input")) input_q = parse_dev_query(it, "input");
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(doc.get(), "output")) output_q = parse_dev_query(it, "output");
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(doc.get(), "buffer_frames")) {
                    if (!cJSON_IsNumber(it) || !std::isfinite(it->valuedouble)) throw std::runtime_error("'buffer_frames' must be an integer in [1, 25]");
                    buf_frames = static_cast<int>(std::llround(it->valuedouble));
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(doc.get(), "input_channel")) {
                    if (!cJSON_IsString(it) || !it->valuestring) throw std::runtime_error("'input_channel' must be a string");
                    const auto parsed = parse_input_channel_mode(it->valuestring);
                    if (!parsed) throw std::runtime_error(std::string("Invalid input_channel: ") + it->valuestring);
                    chan = *parsed;
                }

                const AudioEndpointState ep = controller.switch_audio(input_q, output_q, buf_frames, chan);
                JsonPtr out(cJSON_CreateObject());
                cJSON_AddBoolToObject(out.get(), "ok", 1);
                add_audio_state_object(out.get(), "audio", ep);
                send_json(res, 200, out.get());
            } catch (const std::exception & e) {
                send_error(res, 400, e.what());
            }
        });

        // Streaming WAV recorder
        server.Post("/api/record", [this](const httplib::Request & req, httplib::Response & res) {
            try {
                JsonPtr doc = parse_json_object(req.body);
                const cJSON * tgt_it = cJSON_GetObjectItemCaseSensitive(doc.get(), "target");
                const cJSON * act_it = cJSON_GetObjectItemCaseSensitive(doc.get(), "action");
                if (!tgt_it || !cJSON_IsString(tgt_it) || !tgt_it->valuestring) {
                    throw std::runtime_error("Missing required string field 'target' (wet | mix | both)");
                }
                if (!act_it || !cJSON_IsString(act_it) || !act_it->valuestring) {
                    throw std::runtime_error("Missing required string field 'action' (start | stop)");
                }
                const RecordingState rec = controller.set_recording(tgt_it->valuestring, act_it->valuestring);
                JsonPtr out(cJSON_CreateObject());
                cJSON_AddBoolToObject(out.get(), "ok", 1);
                add_recording_state_object(out.get(), "recording", rec);
                send_json(res, 200, out.get());
            } catch (const std::exception & e) {
                send_error(res, 400, e.what());
            }
        });

        // Engine hot-reload
        server.Post("/api/engine/reload", [this](const httplib::Request & req, httplib::Response & res) {
            try {
                JsonPtr doc = parse_json_object(req.body);
                std::optional<std::filesystem::path> model_path;
                std::optional<std::string> weight_type;
                std::optional<std::string> codec_f16;
                std::optional<int> gpu_threads;

                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(doc.get(), "model_path")) {
                    if (!cJSON_IsString(it) || !it->valuestring || it->valuestring[0] == '\0') {
                        throw std::runtime_error("'model_path' must be a non-empty string");
                    }
                    model_path = std::filesystem::path(it->valuestring);
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(doc.get(), "weight_type")) {
                    if (!cJSON_IsString(it) || !it->valuestring) throw std::runtime_error("'weight_type' must be a string");
                    weight_type = it->valuestring;
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(doc.get(), "codec_f16_mode")) {
                    if (!cJSON_IsString(it) || !it->valuestring) throw std::runtime_error("'codec_f16_mode' must be a string");
                    codec_f16 = it->valuestring;
                }
                if (const cJSON * it = cJSON_GetObjectItemCaseSensitive(doc.get(), "gpu_threads")) {
                    if (!cJSON_IsNumber(it) || !std::isfinite(it->valuedouble)) throw std::runtime_error("'gpu_threads' must be an integer");
                    gpu_threads = static_cast<int>(std::llround(it->valuedouble));
                }

                const ReloadResult r = controller.reload_engine(model_path, weight_type, codec_f16, gpu_threads);
                JsonPtr out(cJSON_CreateObject());
                cJSON_AddBoolToObject(out.get(), "ok", 1);
                cJSON_AddNumberToObject(out.get(), "load_ms", round_decimals(r.load_ms, 10.0));
                cJSON_AddNumberToObject(out.get(), "warmup_ms", round_decimals(r.warmup_ms, 10.0));
                send_json(res, 200, out.get());
            } catch (const std::exception & e) {
                send_error(res, 400, e.what());
            }
        });
    }

    void start() {
        if (running.load(std::memory_order_acquire)) return;
        if (!server.bind_to_port(host, port)) {
            throw std::runtime_error("Failed to bind GenJam HTTP server on " + host + ":" + std::to_string(port) +
                                     " (port may already be in use)");
        }
        running.store(true, std::memory_order_release);
        listen_thread = std::thread([this]() {
            server.listen_after_bind();
            running.store(false, std::memory_order_release);
        });
        server.wait_until_ready();
    }

    void stop() {
        if (server.is_running()) {
            server.stop();
        }
        if (listen_thread.joinable()) {
            listen_thread.join();
        }
        running.store(false, std::memory_order_release);
    }

    GenJamController & controller;
    std::string host;
    int port = 8765;
    std::filesystem::path ui_dir;
    httplib::Server server;
    std::thread listen_thread;
    std::atomic<bool> running{false};
};

WebServer::WebServer(GenJamController & controller, std::string host, int port)
    : impl_(std::make_unique<Impl>(controller, std::move(host), port)) {}

WebServer::~WebServer() = default;

void WebServer::start() { impl_->start(); }
void WebServer::stop() { impl_->stop(); }
bool WebServer::is_running() const noexcept { return impl_->running.load(std::memory_order_acquire); }
std::string WebServer::url() const { return "http://" + impl_->host + ":" + std::to_string(impl_->port); }
std::filesystem::path WebServer::resolved_ui_dir() const { return impl_->ui_dir; }

}  // namespace genjam
