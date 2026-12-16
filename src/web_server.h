#pragma once

#include "genjam_controller.h"

#include <filesystem>
#include <memory>
#include <string>

namespace genjam {

// Embedded localhost HTTP API + multi-file static UI server backed by cpp-httplib + cJSON.
class WebServer {
public:
    WebServer(GenJamController & controller,
              std::string host = "127.0.0.1",
              int port = 8765);
    ~WebServer();

    WebServer(const WebServer &) = delete;
    WebServer & operator=(const WebServer &) = delete;

    void start();
    void stop();

    [[nodiscard]] bool is_running() const noexcept;
    [[nodiscard]] std::string url() const;
    [[nodiscard]] std::filesystem::path resolved_ui_dir() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace genjam
