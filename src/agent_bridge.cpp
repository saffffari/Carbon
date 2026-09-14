#include "agent_bridge.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <unordered_set>
#include <vector>

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace photon {
namespace {
using J = alu::JValue;
using Clock = std::chrono::steady_clock;
constexpr std::size_t io_budget = 64 * 1024;
constexpr auto input_timeout = std::chrono::seconds(5);
constexpr auto output_timeout = std::chrono::seconds(30);

bool fail(std::string* error, const std::string& message) {
    if (error) *error = message;
    return false;
}

bool valid_utf8(const std::string& text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i++]);
        if (c < 0x80) continue;
        unsigned cp = 0, count = 0, minimum = 0;
        if (c >= 0xc2 && c <= 0xdf) { cp = c & 31; count = 1; minimum = 0x80; }
        else if (c >= 0xe0 && c <= 0xef) { cp = c & 15; count = 2; minimum = 0x800; }
        else if (c >= 0xf0 && c <= 0xf4) { cp = c & 7; count = 3; minimum = 0x10000; }
        else return false;
        if (i + count > text.size()) return false;
        while (count--) {
            const auto next = static_cast<unsigned char>(text[i++]);
            if ((next & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (next & 63);
        }
        if (cp < minimum || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return false;
    }
    return true;
}

bool valid_tree(const J& value, std::size_t& nodes, unsigned depth = 0) {
    if (++nodes > 65536 || depth > 64) return false;
    if (value.kind == J::Kind::Number && !std::isfinite(value.number)) return false;
    if (value.kind == J::Kind::String && !valid_utf8(value.string)) return false;
    if (value.is_object()) {
        if (value.keys.size() != value.array.size()) return false;
        std::unordered_set<std::string> keys;
        for (const auto& key : value.keys)
            if (!valid_utf8(key) || !keys.insert(key).second) return false;
    }
    for (const auto& child : value.array)
        if (!valid_tree(child, nodes, depth + 1)) return false;
    return true;
}

bool valid_id(const J* id) {
    if (!id) return false;
    if (id->kind == J::Kind::String) return !id->string.empty() && id->string.size() <= 128;
    return id->kind == J::Kind::Number && std::isfinite(id->number) &&
           id->number >= 0 && id->number <= 9007199254740991.0 &&
           std::floor(id->number) == id->number;
}

J error_response(const J& id, const char* code, const std::string& message) {
    J result = J::make_object();
    result.set("id", id);
    J error = J::make_object();
    error.set("code", J::of(code));
    error.set("message", J::of(message));
    result.set("error", std::move(error));
    return result;
}

std::string encode(const J& value) {
    const auto text = alu::json_write(value);
    std::string bytes(4, '\0');
    const auto size = static_cast<unsigned>(text.size());
    for (int i = 0; i < 4; ++i) bytes[i] = static_cast<char>(size >> ((3 - i) * 8));
    return bytes + text;
}
} // namespace

struct AgentBridge::Impl {
    struct Client {
        int fd = -1;
        std::string input, output;
        std::size_t expected = 0, sent = 0;
        Clock::time_point deadline = Clock::now() + input_timeout;
    };
    int listener = -1;
    std::string path;
    dev_t device = 0;
    ino_t inode = 0;
    std::vector<Client> clients;

    void respond(Client& client, const J& value) {
        client.output = encode(value);
        if (client.output.size() > max_frame_bytes + 4)
            client.output = encode(error_response(J{}, "response_too_large",
                "Response exceeded 1 MiB. Query status before retrying a mutation."));
        client.input.clear();
        client.deadline = Clock::now() + output_timeout;
    }
    void close_client(Client& client) {
        if (client.fd >= 0) ::close(client.fd);
        client.fd = -1;
    }
};

AgentBridge::AgentBridge() : impl_(std::make_unique<Impl>()) {}
AgentBridge::~AgentBridge() { stop(); }
bool AgentBridge::running() const { return impl_->listener >= 0; }
const std::string& AgentBridge::socket_path() const { return impl_->path; }

bool AgentBridge::start_from_environment(std::string* error) {
    const char* path = std::getenv("CARBON_AGENT_SOCKET");
    if (!path || !*path) { if (error) error->clear(); return true; }
    return start(path, error);
}

bool AgentBridge::start(const std::string& path, std::string* error) {
    if (error) error->clear();
    if (running()) return fail(error, "Agent bridge is already running");
    sockaddr_un address{};
    if (path.empty() || path.front() != '/' || path.size() >= sizeof address.sun_path ||
        path.find('\0') != std::string::npos)
        return fail(error, "Agent socket needs a short absolute filesystem path");
    const auto normalized = std::filesystem::path(path).lexically_normal();
    if (normalized.string() != path || normalized.filename().empty())
        return fail(error, "Agent socket path must be normalized and name a file");
    const auto parent = normalized.parent_path().string();
    struct stat info{};
    if (::lstat(parent.c_str(), &info) < 0) {
        if (errno != ENOENT || ::mkdir(parent.c_str(), 0700) < 0 ||
            ::lstat(parent.c_str(), &info) < 0)
            return fail(error, "Cannot create private agent socket directory: " + std::string(std::strerror(errno)));
    }
    if (!S_ISDIR(info.st_mode) || info.st_uid != ::getuid() || (info.st_mode & 0777) != 0700)
        return fail(error, "Agent socket parent must be an owned, non-symlink directory with mode 0700");
    if (::lstat(path.c_str(), &info) == 0 || errno != ENOENT)
        return fail(error, "Agent socket path already exists or cannot be inspected; it was not replaced");

    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return fail(error, "Cannot create agent socket");
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) < 0) {
        ::close(fd);
        return fail(error, "Cannot bind agent socket: " + std::string(std::strerror(errno)));
    }
    // The private parent prevents access during the brief bind/chmod interval.
    if (::chmod(path.c_str(), 0600) < 0 || ::listen(fd, static_cast<int>(max_clients)) < 0 ||
        ::lstat(path.c_str(), &info) < 0 || !S_ISSOCK(info.st_mode)) {
        ::close(fd);
        ::unlink(path.c_str());
        return fail(error, "Cannot secure/listen on agent socket");
    }
    impl_->listener = fd;
    impl_->path = path;
    impl_->device = info.st_dev;
    impl_->inode = info.st_ino;
    return true;
}

void AgentBridge::stop() {
    for (auto& client : impl_->clients) impl_->close_client(client);
    impl_->clients.clear();
    if (impl_->listener >= 0) ::close(impl_->listener);
    impl_->listener = -1;
    struct stat info{};
    if (!impl_->path.empty() && ::lstat(impl_->path.c_str(), &info) == 0 &&
        S_ISSOCK(info.st_mode) && info.st_uid == ::getuid() &&
        info.st_dev == impl_->device && info.st_ino == impl_->inode)
        ::unlink(impl_->path.c_str());
    impl_->path.clear();
}

void AgentBridge::poll(const Handler& handler) {
    if (!running()) return;
    // Accept bounded work even if a local process keeps flooding connections.
    for (std::size_t i = 0; i < max_clients; ++i) {
        const int fd = ::accept4(impl_->listener, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) break;
        ucred credentials{};
        socklen_t size = sizeof credentials;
        if (impl_->clients.size() >= max_clients ||
            ::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &size) < 0 ||
            credentials.uid != ::getuid()) {
            ::close(fd);
            continue;
        }
        Impl::Client client;
        client.fd = fd;
        impl_->clients.push_back(std::move(client));
    }
    std::size_t read_budget = io_budget, write_budget = io_budget;
    bool handled = false;
    for (auto& client : impl_->clients) {
        if (Clock::now() >= client.deadline) { impl_->close_client(client); continue; }
        if (client.output.empty()) {
            while (read_budget > 0) {
                const auto target = client.expected ? client.expected + 4 : 4;
                if (client.input.size() == target) {
                    if (!client.expected) {
                        for (int i = 0; i < 4; ++i)
                            client.expected = (client.expected << 8) | static_cast<unsigned char>(client.input[i]);
                        if (!client.expected || client.expected > max_frame_bytes) {
                            impl_->respond(client, error_response(J{}, "invalid_frame", "Frame length must be 1..1048576 bytes"));
                            break;
                        }
                    } else break;
                }
                const auto remaining = (client.expected ? client.expected + 4 : 4) - client.input.size();
                std::array<char, 16384> buffer{};
                const auto count = std::min({remaining, buffer.size(), read_budget});
                const auto got = ::recv(client.fd, buffer.data(), count, MSG_DONTWAIT);
                if (got < 0) {
                    if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) impl_->close_client(client);
                    break;
                }
                if (!got) { impl_->close_client(client); break; }
                client.input.append(buffer.data(), static_cast<std::size_t>(got));
                read_budget -= static_cast<std::size_t>(got);
            }
            if (client.fd >= 0 && client.output.empty() && client.expected &&
                client.input.size() == client.expected + 4 && !handled) {
                handled = true;
                J request;
                std::string error;
                const auto body = client.input.substr(4);
                std::size_t nodes = 0;
                if (!valid_utf8(body) || !alu::json_parse(body, &request, &error) ||
                    !valid_tree(request, nodes) || !request.is_object()) {
                    impl_->respond(client, error_response(J{}, "invalid_json", "Invalid UTF-8 JSON, duplicate keys, or complexity limit"));
                } else {
                    const auto* id = request.get("id");
                    const auto* params = request.get("params");
                    const auto method = request.str("method");
                    const bool method_valid = !method.empty() && method.size() <= 128 &&
                        std::all_of(method.begin(), method.end(), [](unsigned char c) {
                            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
                        });
                    if (!valid_id(id) || !method_valid || !params || !params->is_object() || request.keys.size() != 3) {
                        impl_->respond(client, error_response(valid_id(id) ? *id : J{}, "invalid_request",
                            "Expected exactly {id,method,params}; params must be an object"));
                    } else if (!handler) {
                        impl_->respond(client, error_response(*id, "unavailable", "Application handler is unavailable"));
                    } else {
                        try {
                            auto result = handler(request);
                            nodes = 0;
                            if (!valid_tree(result, nodes)) {
                                impl_->respond(client, error_response(*id, "invalid_result", "Handler returned invalid JSON; query status before retrying"));
                            } else {
                                J response = J::make_object();
                                response.set("id", *id);
                                response.set("result", std::move(result));
                                impl_->respond(client, response);
                            }
                        } catch (const std::exception&) {
                            impl_->respond(client, error_response(*id, "handler_exception", "Application handler failed; query status before retrying"));
                        } catch (...) {
                            impl_->respond(client, error_response(*id, "handler_exception", "Application handler failed; query status before retrying"));
                        }
                    }
                }
            }
        }
        if (client.fd >= 0 && !client.output.empty() && write_budget) {
            const auto count = std::min(client.output.size() - client.sent, write_budget);
            const auto sent = ::send(client.fd, client.output.data() + client.sent, count, MSG_NOSIGNAL | MSG_DONTWAIT);
            if (sent > 0) { client.sent += static_cast<std::size_t>(sent); write_budget -= static_cast<std::size_t>(sent); }
            else if (sent < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) impl_->close_client(client);
            if (client.sent == client.output.size()) impl_->close_client(client);
        }
    }
    std::erase_if(impl_->clients, [](const auto& client) { return client.fd < 0; });
}

} // namespace photon
