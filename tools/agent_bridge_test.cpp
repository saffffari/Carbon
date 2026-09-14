#include "agent_bridge.hpp"

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

using photon::AgentBridge;
using J = photon::alu::JValue;
namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
struct Directory {
    std::string path;
    Directory() { char name[] = "/tmp/carbon-bridge-test-XXXXXX"; auto* p = ::mkdtemp(name); require(p, "mkdtemp failed"); path = p; }
    ~Directory() { std::error_code ignored; std::filesystem::remove_all(path, ignored); }
};
struct Socket {
    int fd = -1;
    explicit Socket(const std::string& path) {
        fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        require(fd >= 0, "socket failed");
        sockaddr_un address{}; address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
        require(::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof address) == 0, "connect failed");
    }
    ~Socket() { if (fd >= 0) ::close(fd); }
};
std::string frame(const std::string& body) {
    auto size = body.size(); std::string result(4, '\0');
    for (int i = 0; i < 4; ++i) result[i] = char(size >> ((3 - i) * 8));
    return result + body;
}
void send_all(int fd, const std::string& bytes) {
    size_t sent = 0;
    while (sent < bytes.size()) { auto n = ::send(fd, bytes.data() + sent, bytes.size() - sent, MSG_NOSIGNAL); require(n > 0, "send failed"); sent += size_t(n); }
}
J receive(AgentBridge& bridge, int fd, const AgentBridge::Handler& handler) {
    std::string bytes;
    for (int tries = 0; tries < 4096; ++tries) {
        bridge.poll(handler);
        std::array<char, 8192> buffer{};
        const auto n = ::recv(fd, buffer.data(), buffer.size(), MSG_DONTWAIT);
        if (n > 0) bytes.append(buffer.data(), size_t(n));
        else if (n < 0) require(errno == EAGAIN || errno == EWOULDBLOCK, "recv failed");
        if (bytes.size() >= 4) {
            size_t size = 0;
            for (int i = 0; i < 4; ++i) size = (size << 8) | static_cast<unsigned char>(bytes[i]);
            require(size <= AgentBridge::max_frame_bytes, "response frame too large");
            if (bytes.size() == size + 4) {
                J result; std::string error;
                require(photon::alu::json_parse(bytes.substr(4), &result, &error), "invalid response JSON");
                return result;
            }
        }
        require(n != 0, "premature connection close");
    }
    throw std::runtime_error("response did not finish");
}
J exchange(AgentBridge& bridge, const std::string& body, const AgentBridge::Handler& handler) {
    Socket socket(bridge.socket_path()); send_all(socket.fd, frame(body));
    return receive(bridge, socket.fd, handler);
}
}

int main() {
    try {
        Directory dir;
        AgentBridge bridge;
        std::string error;
        require(!bridge.start("relative.sock", &error), "relative path accepted");
        require(!bridge.start("/tmp/carbon-insecure-test.sock", &error), "public directory accepted");
        require(!bridge.start(dir.path + "/../ambiguous.sock", &error), "unnormalized path accepted");
        const std::string path = dir.path + "/bridge.sock";
        require(bridge.start(path, &error), error.c_str());
        require(bridge.running(), "bridge not running");
        struct stat info{}; require(::lstat(path.c_str(), &info) == 0, "socket missing");
        require((info.st_mode & 0777) == 0600 && S_ISSOCK(info.st_mode), "socket not private");
        AgentBridge second;
        require(!second.start(path, &error), "replaced active endpoint");
        int calls = 0;
        auto handler = [&](const J& request) {
            ++calls;
            require(request.str("method") == "carbon_status", "wrong dispatch method");
            require(request.get("params") && request.get("params")->is_object(), "wrong parameters");
            J out = J::make_object(); out.set("ok", J::of(true)); out.set("revision", J::of(7.0));
            out.set("label", J::of("aluminium / 日本語")); return out;
        };
        const std::string request = R"({"id":"first","method":"carbon_status","params":{}})";
        auto response = exchange(bridge, request, handler);
        require(response.str("id") == "first" && response.get("result")->num("revision") == 7, "result did not round trip");
        require(calls == 1, "handler invoked more than once");
        // Partial header/body must never reach the app, and must not block poll.
        {
            Socket socket(path); auto bytes = frame(request);
            for (size_t i = 0; i + 1 < bytes.size(); ++i) {
                send_all(socket.fd, bytes.substr(i, 1)); bridge.poll(handler);
                require(calls == 1, "incomplete request dispatched");
            }
            send_all(socket.fd, bytes.substr(bytes.size() - 1));
            response = receive(bridge, socket.fd, handler);
            require(response.get("result") && calls == 2, "fragmented request failed");
        }
        const std::array<std::string, 8> malformed = {
            "not json", "[]", R"({"id":true,"method":"carbon_status","params":{}})",
            R"({"id":1,"method":"carbon_status","params":{"x":1,"x":2}})",
            R"({"id":1,"method":"carbon_status","params":[],"extra":0})",
            R"({"id":1,"method":"carbon_status","params":{"bad":NaN}})",
            R"({"id":1,"method":"carbon_status","params":{},"other":1})",
            std::string("{\"id\":1,\"method\":\"carbon_status\",\"params\":{\"x\":\"") + char(0xc0) + char(0xaf) + "\"}}"
        };
        for (const auto& body : malformed) {
            response = exchange(bridge, body, handler);
            require(response.get("error"), "malformed request not rejected");
        }
        require(calls == 2, "malformed request mutated application");
        {
            Socket socket(path); send_all(socket.fd, std::string("\0\x10\0\x01", 4));
            response = receive(bridge, socket.fd, handler);
            require(response.get("error")->str("code") == "invalid_frame", "oversized frame accepted");
        }
        {
            Socket socket(path); send_all(socket.fd, std::string(4, '\0'));
            response = receive(bridge, socket.fd, handler);
            require(response.get("error")->str("code") == "invalid_frame", "empty frame accepted");
        }
        {
            Socket socket(path); send_all(socket.fd, frame(request).substr(0, 8));
        }
        bridge.poll(handler); require(calls == 2, "truncated request reached handler");
        response = exchange(bridge, request, {});
        require(response.get("error")->str("code") == "unavailable", "missing handler accepted");
        response = exchange(bridge, request, [](const J&) -> J { throw std::runtime_error("private details"); });
        require(response.get("error")->str("code") == "handler_exception", "exception escaped transport");
        response = exchange(bridge, request, [](const J&) {
            J out = J::make_object(); out.set("text", J::of(std::string(300000, 'x'))); return out;
        });
        require(response.get("result")->str("text").size() == 300000, "partial output corrupted");
        response = exchange(bridge, request, [](const J&) { return J::of(std::string(AgentBridge::max_frame_bytes, 'x')); });
        require(response.get("error")->str("code") == "response_too_large", "oversized response accepted");
        bridge.stop(); require(!std::filesystem::exists(path), "owned socket not removed");
        require(!bridge.running(), "stop did not close listener");
        const auto nested = dir.path + "/private/socket";
        require(bridge.start(nested, &error), "private parent creation failed");
        bridge.stop();
        // Shutdown must not unlink a file that replaced the owned socket.
        require(bridge.start(path, &error), "restart failed");
        require(::unlink(path.c_str()) == 0, "test unlink failed");
        { std::ofstream replacement(path); replacement << "preserve me"; }
        bridge.stop(); require(std::filesystem::is_regular_file(path), "shutdown deleted replacement file");
        std::puts("agent_bridge_test: PASS (local framing, ownership, malformed input, bounds, fragmentation, exceptions)");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "agent_bridge_test: FAIL: %s\n", error.what()); return 1;
    }
}
