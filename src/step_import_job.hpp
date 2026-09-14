#pragma once

#include "edit_mesh.hpp"
#include "mesh.hpp"
#include "snap.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace photon {

// Exit codes shared with tools/step_load_worker.cpp. A transfer-unavailable
// result means OCCT imported the source successfully, but no persistent cache
// entry was available for the UI process to consume without parsing it again.
inline constexpr int kStepWorkerLoadFailed = 70;
inline constexpr int kStepWorkerTransferUnavailable = 75;

enum class StepImportState {
    Idle,
    Running,
    Succeeded,
    Failed,
    Cancelled,
};

inline bool step_publish_allowed(std::uint64_t requested_revision,
                                 std::uint64_t current_revision,
                                 bool interaction_active) {
    return requested_revision == current_revision && !interaction_active;
}

// Crash-isolated, poll-driven STEP import process. No method waits for the
// child: cancel and destruction send SIGKILL and return, so closing Carbon can
// never be held hostage by an OCCT call stuck in kernel I/O.
class StepImportJob {
public:
    StepImportJob() = default;
    ~StepImportJob();
    StepImportJob(const StepImportJob&) = delete;
    StepImportJob& operator=(const StepImportJob&) = delete;

    // The production default is a step_load_worker sibling of the running
    // Carbon executable. Tests may inject an executable and arguments; the
    // source path is always appended as the final argument.
    bool start(const std::string& source, std::string* error = nullptr,
               const std::filesystem::path& worker = {},
               const std::vector<std::string>& worker_args = {});
    void poll();
    void cancel();
    void reset();

    StepImportState state() const { return state_; }
    bool running() const { return state_ == StepImportState::Running; }
    bool finished() const {
        return state_ == StepImportState::Succeeded ||
               state_ == StepImportState::Failed ||
               state_ == StepImportState::Cancelled;
    }
    int exit_code() const { return exit_code_; }
    int term_signal() const { return term_signal_; }
    double elapsed_ms() const;
    const std::string& source() const { return source_; }
    const std::string& diagnostic() const { return diagnostic_; }

    static std::filesystem::path default_worker_path();

private:
    void drain_diagnostics();
    void reap_cancelled();

    StepImportState state_ = StepImportState::Idle;
    int pid_ = -1;
    int diagnostic_fd_ = -1;
    int exit_code_ = -1;
    int term_signal_ = 0;
    std::string source_;
    std::string diagnostic_;
    std::vector<int> cancelled_pids_;
    std::chrono::steady_clock::time_point started_{};
    double finished_ms_ = 0.0;
};

struct PreparedStepMesh {
    EditMesh edit;
    Mesh render;
    std::vector<std::uint32_t> render_tri_src;
    std::vector<std::uint32_t> vert_src;
    std::vector<std::uint32_t> vert_solid;
    std::vector<std::uint32_t> feature_verts;
    std::vector<glm::vec4> feature_lines;
    SnapEngine snap;
};

using StepDecodeFunction =
    std::function<bool(const std::string&, EditMesh*, std::string*)>;

// Cache restoration and the expensive CPU-derived render/snap preparation run
// on a detached shared-state thread behind a process-wide serialization gate.
// Cancellation is an immediate logical discard: a read-only phase already in
// progress may finish in the background, but no later phase is started, it
// owns no App state, and no destructor ever joins it.
class StepMeshDecodeJob {
public:
    StepMeshDecodeJob() = default;
    ~StepMeshDecodeJob();
    StepMeshDecodeJob(const StepMeshDecodeJob&) = delete;
    StepMeshDecodeJob& operator=(const StepMeshDecodeJob&) = delete;

    bool start(const std::string& source, StepDecodeFunction decoder,
               std::string* error = nullptr);
    void cancel();
    void reset();
    StepImportState state() const;
    bool running() const { return state() == StepImportState::Running; }
    bool finished() const {
        const StepImportState value = state();
        return value == StepImportState::Succeeded ||
               value == StepImportState::Failed ||
               value == StepImportState::Cancelled;
    }
    bool take(PreparedStepMesh* result);
    double elapsed_ms() const;

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
};

} // namespace photon
