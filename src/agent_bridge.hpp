#pragma once

#include "alu/jsonio.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>

namespace photon {

// Optional, same-user local transport. All methods, including poll(), must be
// called by the UI thread. The handler is never called by a background thread.
// One request/response per connection; 4-byte big-endian length + UTF-8 JSON.
class AgentBridge {
public:
    using Handler = std::function<alu::JValue(const alu::JValue&)>;
    static constexpr std::size_t max_frame_bytes = 1024 * 1024;
    static constexpr std::size_t max_clients = 8;

    AgentBridge();
    ~AgentBridge();
    AgentBridge(const AgentBridge&) = delete;
    AgentBridge& operator=(const AgentBridge&) = delete;

    // An unset/empty CARBON_AGENT_SOCKET keeps the bridge disabled and succeeds.
    bool start_from_environment(std::string* error = nullptr);
    // Absolute path in a private, owned directory (0700). Creates its final
    // parent if absent; never chmods an existing directory or replaces a socket.
    bool start(const std::string& path, std::string* error = nullptr);
    // Nonblocking I/O, bounded to 64 KiB reads + 64 KiB writes and one handler
    // invocation per call. Application handler work itself may be synchronous.
    void poll(const Handler& handler);
    void stop();
    bool running() const;
    const std::string& socket_path() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace photon
