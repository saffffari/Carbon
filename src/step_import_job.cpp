#include "step_import_job.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#if defined(__unix__) || defined(__APPLE__)
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
extern char** environ;
#endif

namespace photon {

namespace {

constexpr std::size_t kMaxDiagnosticBytes = 16 * 1024;

double since_ms(std::chrono::steady_clock::time_point start) {
    if (start.time_since_epoch().count() == 0) return 0.0;
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - start)
        .count();
}

void append_bounded(std::string* destination, const char* bytes,
                    std::size_t count) {
    if (count >= kMaxDiagnosticBytes) {
        destination->assign(bytes + count - kMaxDiagnosticBytes,
                            kMaxDiagnosticBytes);
        return;
    }
    if (destination->size() + count > kMaxDiagnosticBytes)
        destination->erase(0, destination->size() + count - kMaxDiagnosticBytes);
    destination->append(bytes, count);
}

std::mutex& step_decode_gate() {
    // Decode workers are detached so close never waits for a cache restore.
    // Keep the process-wide gate alive until process teardown rather than
    // racing a function-local mutex destructor against an outstanding worker.
    static std::mutex* gate = new std::mutex;
    return *gate;
}

} // namespace

StepImportJob::~StepImportJob() {
    cancel();
    reap_cancelled();
    if (diagnostic_fd_ >= 0) {
#if defined(__unix__) || defined(__APPLE__)
        ::close(diagnostic_fd_);
#endif
        diagnostic_fd_ = -1;
    }
}

std::filesystem::path StepImportJob::default_worker_path() {
    if (const char* configured = std::getenv("CARBON_STEP_WORKER");
        configured && *configured)
        return configured;

#if defined(__linux__)
    char executable[4096];
    const ssize_t count = ::readlink("/proc/self/exe", executable,
                                     sizeof(executable) - 1);
    if (count > 0) {
        executable[count] = '\0';
        return std::filesystem::path(executable).parent_path() /
               "step_load_worker";
    }
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    if (_NSGetExecutablePath(nullptr, &size) == -1 && size > 0) {
        std::vector<char> executable(size);
        if (_NSGetExecutablePath(executable.data(), &size) == 0)
            return std::filesystem::path(executable.data()).parent_path() /
                   "step_load_worker";
    }
#endif
    return "step_load_worker";
}

bool StepImportJob::start(const std::string& source, std::string* error,
                          const std::filesystem::path& worker,
                          const std::vector<std::string>& worker_args) {
    cancel();
    reap_cancelled();
    reset();
    source_ = source;

#if defined(__unix__) || defined(__APPLE__)
    const std::filesystem::path executable =
        worker.empty() ? default_worker_path() : worker;
    int pipe_fds[2] = {-1, -1};
    if (::pipe(pipe_fds) != 0) {
        if (error) *error = std::string("cannot create STEP worker pipe: ") +
                            std::strerror(errno);
        state_ = StepImportState::Failed;
        return false;
    }
    const int flags = ::fcntl(pipe_fds[0], F_GETFL, 0);
    if (flags >= 0) ::fcntl(pipe_fds[0], F_SETFL, flags | O_NONBLOCK);
    ::fcntl(pipe_fds[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(pipe_fds[1], F_SETFD, FD_CLOEXEC);

    std::vector<std::string> owned_args;
    owned_args.reserve(worker_args.size() + 2);
    owned_args.push_back(executable.string());
    owned_args.insert(owned_args.end(), worker_args.begin(), worker_args.end());
    owned_args.push_back(source);
    std::vector<char*> argv;
    argv.reserve(owned_args.size() + 1);
    for (std::string& arg : owned_args) argv.push_back(arg.data());
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    int spawn_error = posix_spawn_file_actions_init(&actions);
    const bool actions_initialized = spawn_error == 0;
    if (spawn_error == 0)
        spawn_error = posix_spawn_file_actions_adddup2(
            &actions, pipe_fds[1], STDERR_FILENO);
    if (spawn_error == 0)
        spawn_error = posix_spawn_file_actions_addclose(&actions, pipe_fds[0]);
    if (spawn_error == 0 && pipe_fds[1] != STDERR_FILENO)
        spawn_error = posix_spawn_file_actions_addclose(&actions, pipe_fds[1]);

    pid_t child = -1;
    if (spawn_error == 0)
        spawn_error = ::posix_spawn(&child, executable.c_str(), &actions,
                                    nullptr, argv.data(), environ);
    if (actions_initialized) posix_spawn_file_actions_destroy(&actions);
    ::close(pipe_fds[1]);
    if (spawn_error != 0) {
        ::close(pipe_fds[0]);
        const std::string message = "cannot start STEP worker " +
                                    executable.string() + ": " +
                                    std::strerror(spawn_error);
        if (error) *error = message;
        diagnostic_ = message;
        state_ = StepImportState::Failed;
        return false;
    }

    diagnostic_fd_ = pipe_fds[0];
    pid_ = static_cast<int>(child);
    started_ = std::chrono::steady_clock::now();
    state_ = StepImportState::Running;
    return true;
#else
    const std::string message =
        "crash-isolated STEP loading is not available on this platform";
    if (error) *error = message;
    diagnostic_ = message;
    state_ = StepImportState::Failed;
    return false;
#endif
}

void StepImportJob::drain_diagnostics() {
#if defined(__unix__) || defined(__APPLE__)
    if (diagnostic_fd_ < 0) return;
    char buffer[1024];
    for (;;) {
        const ssize_t count = ::read(diagnostic_fd_, buffer, sizeof(buffer));
        if (count > 0) {
            append_bounded(&diagnostic_, buffer, static_cast<std::size_t>(count));
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        if (count == 0 || (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
            ::close(diagnostic_fd_);
            diagnostic_fd_ = -1;
        }
        return;
    }
#endif
}

void StepImportJob::reap_cancelled() {
#if defined(__unix__) || defined(__APPLE__)
    for (std::size_t i = 0; i < cancelled_pids_.size();) {
        int status = 0;
        const pid_t result = ::waitpid(cancelled_pids_[i], &status, WNOHANG);
        if (result == cancelled_pids_[i] || (result < 0 && errno == ECHILD))
            cancelled_pids_.erase(cancelled_pids_.begin() +
                                  static_cast<std::ptrdiff_t>(i));
        else
            ++i;
    }
#endif
}

void StepImportJob::poll() {
    drain_diagnostics();
    reap_cancelled();
    if (state_ != StepImportState::Running || pid_ < 0) return;
#if defined(__unix__) || defined(__APPLE__)
    int status = 0;
    const pid_t result = ::waitpid(pid_, &status, WNOHANG);
    if (result == 0) return;
    if (result < 0) {
        if (errno == EINTR) return;
        state_ = StepImportState::Failed;
        append_bounded(&diagnostic_, "waitpid failed", 14);
    } else if (WIFEXITED(status)) {
        exit_code_ = WEXITSTATUS(status);
        state_ = exit_code_ == 0 ? StepImportState::Succeeded
                                 : StepImportState::Failed;
    } else if (WIFSIGNALED(status)) {
        term_signal_ = WTERMSIG(status);
        state_ = StepImportState::Failed;
    } else {
        return;
    }
    pid_ = -1;
    finished_ms_ = since_ms(started_);
    drain_diagnostics();
#endif
}

void StepImportJob::cancel() {
    drain_diagnostics();
#if defined(__unix__) || defined(__APPLE__)
    if (pid_ > 0) {
        // SIGKILL is intentional here. OCCT work has no committed state in the
        // UI process, and a polite terminate grace period would make Escape or
        // window close latency depend on foreign code.
        ::kill(pid_, SIGKILL);
        int status = 0;
        pid_t result = -1;
        do {
            result = ::waitpid(pid_, &status, WNOHANG);
        } while (result < 0 && errno == EINTR);
        if (result == 0 || (result < 0 && errno != ECHILD))
            cancelled_pids_.push_back(pid_);
        pid_ = -1;
    }
#endif
    if (state_ == StepImportState::Running) {
        finished_ms_ = since_ms(started_);
        state_ = StepImportState::Cancelled;
    }
    if (diagnostic_fd_ >= 0) {
#if defined(__unix__) || defined(__APPLE__)
        ::close(diagnostic_fd_);
#endif
        diagnostic_fd_ = -1;
    }
}

void StepImportJob::reset() {
    if (state_ == StepImportState::Running) return;
    drain_diagnostics();
    state_ = StepImportState::Idle;
    exit_code_ = -1;
    term_signal_ = 0;
    source_.clear();
    diagnostic_.clear();
    started_ = {};
    finished_ms_ = 0.0;
}

double StepImportJob::elapsed_ms() const {
    return state_ == StepImportState::Running ? since_ms(started_) : finished_ms_;
}

struct StepMeshDecodeJob::Shared {
    std::atomic<StepImportState> state{StepImportState::Idle};
    std::atomic<bool> cancel_requested{false};
    std::chrono::steady_clock::time_point started{};
    std::atomic<double> finished_ms{0.0};
    std::mutex mutex;
    PreparedStepMesh result;
    std::string error;
};

StepMeshDecodeJob::~StepMeshDecodeJob() { cancel(); }

bool StepMeshDecodeJob::start(const std::string& source,
                              StepDecodeFunction decoder,
                              std::string* error) {
    cancel();
    if (!decoder) {
        if (error) *error = "STEP cache decoder is not configured";
        return false;
    }
    auto shared = std::make_shared<Shared>();
    shared->started = std::chrono::steady_clock::now();
    shared->state = StepImportState::Running;
    shared_ = shared;
    try {
        std::thread([shared, source, decoder = std::move(decoder)]() mutable {
            // Only one cache decode/render derivation may consume bulk RAM at
            // once. Replaced jobs wait here, observe their cancel flag, then
            // leave without touching the cache; close never joins this gate.
            std::unique_lock<std::mutex> decode_lock(step_decode_gate());
            if (shared->cancel_requested.load(std::memory_order_acquire)) {
                StepImportState expected = StepImportState::Running;
                shared->state.compare_exchange_strong(
                    expected, StepImportState::Cancelled,
                    std::memory_order_release, std::memory_order_acquire);
                shared->finished_ms.store(since_ms(shared->started),
                                          std::memory_order_release);
                return;
            }
            PreparedStepMesh prepared;
            std::string decode_error;
            bool ok = false;
            try {
                ok = decoder(source, &prepared.edit, &decode_error);
                if (ok && prepared.edit.empty()) {
                    ok = false;
                    decode_error = "STEP cache restored empty geometry";
                }
                if (ok && !shared->cancel_requested.load(std::memory_order_acquire)) {
                    prepared.vert_solid.assign(prepared.edit.pos.size(), 0);
                    for (const EditMesh::Face& face : prepared.edit.faces) {
                        if (shared->cancel_requested.load(std::memory_order_relaxed))
                            break;
                        for (std::uint32_t tri : face.tris) {
                            if (tri >= prepared.edit.tris.size()) continue;
                            const glm::uvec3& vertices = prepared.edit.tris[tri];
                            prepared.vert_solid[vertices.x] = face.solid;
                            prepared.vert_solid[vertices.y] = face.solid;
                            prepared.vert_solid[vertices.z] = face.solid;
                        }
                    }
                    if (!shared->cancel_requested.load(std::memory_order_acquire)) {
                        prepared.render = prepared.edit.to_render_mesh(
                            &prepared.render_tri_src, &prepared.vert_src);
                        if (!shared->cancel_requested.load(std::memory_order_acquire)) {
                            prepared.feature_lines = prepared.edit.feature_edge_lines();
                        }
                        if (!shared->cancel_requested.load(std::memory_order_acquire)) {
                            prepared.feature_verts = prepared.edit.feature_verts();
                        }
                        if (!shared->cancel_requested.load(std::memory_order_acquire)) {
                            prepared.snap.rebuild(prepared.edit);
                        }
                    }
                }
            } catch (const std::exception& ex) {
                ok = false;
                decode_error = std::string("STEP cache decoder exception: ") + ex.what();
            } catch (...) {
                ok = false;
                decode_error = "STEP cache decoder exception";
            }

            const bool cancelled =
                shared->cancel_requested.load(std::memory_order_acquire);
            if (!cancelled) {
                {
                    std::lock_guard<std::mutex> lock(shared->mutex);
                    if (ok) shared->result = std::move(prepared);
                    else shared->error = std::move(decode_error);
                }
            }
            StepImportState expected = StepImportState::Running;
            const StepImportState terminal =
                cancelled ? StepImportState::Cancelled
                          : ok ? StepImportState::Succeeded
                               : StepImportState::Failed;
            const bool published = shared->state.compare_exchange_strong(
                expected, terminal, std::memory_order_release,
                std::memory_order_acquire);
            // Cancellation is a logical discard; a phase already executing
            // completes under the gate, but no later phase or App publish runs.
            if (!published && expected == StepImportState::Cancelled) {
                // cancel() won after preparation was moved into shared state.
                // Release that potentially very large result promptly.
                std::lock_guard<std::mutex> lock(shared->mutex);
                shared->result = PreparedStepMesh{};
                shared->error.clear();
            }
            shared->finished_ms.store(since_ms(shared->started),
                                      std::memory_order_release);
        }).detach();
    } catch (const std::exception& ex) {
        shared_.reset();
        if (error) *error = std::string("cannot start STEP cache decoder: ") + ex.what();
        return false;
    }
    return true;
}

void StepMeshDecodeJob::cancel() {
    if (!shared_) return;
    StepImportState expected = StepImportState::Running;
    shared_->state.compare_exchange_strong(
        expected, StepImportState::Cancelled,
        std::memory_order_release, std::memory_order_acquire);
    shared_->cancel_requested.store(true, std::memory_order_release);
}

void StepMeshDecodeJob::reset() {
    cancel();
    shared_.reset();
}

StepImportState StepMeshDecodeJob::state() const {
    return shared_ ? shared_->state.load(std::memory_order_acquire)
                   : StepImportState::Idle;
}

bool StepMeshDecodeJob::take(PreparedStepMesh* result) {
    if (!shared_ || state() != StepImportState::Succeeded || !result) return false;
    // Keep the shared allocation alive until after its mutex is unlocked.
    const std::shared_ptr<Shared> shared = shared_;
    {
        std::lock_guard<std::mutex> lock(shared->mutex);
        *result = std::move(shared->result);
    }
    shared_.reset();
    return true;
}

double StepMeshDecodeJob::elapsed_ms() const {
    if (!shared_) return 0.0;
    if (state() == StepImportState::Running) return since_ms(shared_->started);
    return shared_->finished_ms.load(std::memory_order_acquire);
}

} // namespace photon
