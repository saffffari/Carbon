#include "step_import_job.hpp"
#include "primitives.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#endif

namespace {

int failures = 0;

void check(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

bool wait_finished(photon::StepImportJob* job, int timeout_ms = 2000) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        job->poll();
        if (job->finished()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
}

int fake_worker(const std::string& mode) {
    if (mode == "success" || mode == "success path with spaces.step")
        return 0;
    if (mode == "failure") {
        std::fprintf(stderr, "deliberate worker diagnostic\n");
        return 7;
    }
    if (mode == "crash") {
        std::raise(SIGSEGV);
        return 8;
    }
    if (mode == "slow") {
        for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    return 9;
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--fake-worker")
        return fake_worker(argv[2]);

#if !defined(__unix__) && !defined(__APPLE__)
    std::printf("step_import_job_test: skipped (POSIX worker unavailable)\n");
    return 0;
#else
    const std::filesystem::path self = std::filesystem::canonical(argv[0]);
    const std::vector<std::string> fake_args{"--fake-worker"};

    check(photon::step_publish_allowed(41, 41, false),
          "matching untouched revision should publish");
    check(!photon::step_publish_allowed(41, 42, false),
          "newer document revision must reject stale result");
    check(!photon::step_publish_allowed(41, 41, true),
          "active interaction must reject background result");

    {
        photon::StepImportJob job;
        std::string error;
        check(job.start("success path with spaces.step", &error, self, fake_args),
              "successful worker should spawn");
        check(wait_finished(&job), "successful worker should finish");
        check(job.state() == photon::StepImportState::Succeeded,
              "zero exit should succeed");
        check(job.exit_code() == 0, "success exit code should be retained");
    }
    {
        photon::StepImportJob job;
        std::string error;
        check(job.start("failure", &error, self, fake_args),
              "failing worker should spawn");
        check(wait_finished(&job), "failing worker should finish");
        check(job.state() == photon::StepImportState::Failed,
              "non-zero exit should fail");
        check(job.exit_code() == 7, "failure exit code should be retained");
        check(job.diagnostic().find("deliberate worker diagnostic") !=
                  std::string::npos,
              "worker stderr should be captured");
    }
    {
        photon::StepImportJob job;
        std::string error;
        check(job.start("crash", &error, self, fake_args),
              "crashing worker should spawn");
        check(wait_finished(&job), "crashing worker should finish");
        check(job.state() == photon::StepImportState::Failed,
              "worker signal should fail without crashing parent");
        check(job.term_signal() == SIGSEGV,
              "worker termination signal should be retained");
    }
    {
        photon::StepImportJob job;
        std::string error;
        check(job.start("slow", &error, self, fake_args),
              "slow worker should spawn");
        const auto begin = std::chrono::steady_clock::now();
        job.cancel();
        const double cancel_ms = std::chrono::duration<double, std::milli>(
                                     std::chrono::steady_clock::now() - begin)
                                     .count();
        check(cancel_ms < 100.0, "cancel must not wait for the worker");
        check(job.state() == photon::StepImportState::Cancelled,
              "cancel should publish cancelled state immediately");
        check(job.start("success", &error, self, fake_args),
              "a new job should start after cancellation");
        check(wait_finished(&job), "replacement worker should finish");
        check(job.state() == photon::StepImportState::Succeeded,
              "replacement job should not inherit cancellation");
    }
    {
        photon::StepImportJob job;
        std::string error;
        check(!job.start("unused", &error, "/definitely/missing/carbon-step-worker"),
              "missing worker should fail synchronously");
        check(job.state() == photon::StepImportState::Failed,
              "spawn failure should have failed state");
        check(!error.empty(), "spawn failure should explain itself");
    }
    {
        photon::StepMeshDecodeJob job;
        std::string error;
        check(job.start(
                  "cached", [](const std::string&, photon::EditMesh* out,
                                std::string*) {
                      *out = photon::EditMesh::from_mesh(
                          photon::make_box(10.0f, 20.0f, 30.0f));
                      return true;
                  },
                  &error),
              "cache decoder should start");
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::seconds(2);
        while (!job.finished() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        photon::PreparedStepMesh result;
        check(job.take(&result), "prepared cache result should be movable");
        check(!result.edit.empty() && !result.render.empty(),
              "decoder should prepare edit and render meshes");
        check(!result.feature_lines.empty() && !result.feature_verts.empty(),
              "decoder should prepare feature overlays");
    }
    {
        std::atomic<int> active{0};
        std::atomic<int> max_active{0};
        auto decoder = [&active, &max_active](const std::string&,
                                               photon::EditMesh*,
                                               std::string*) {
            const int now = active.fetch_add(1) + 1;
            int observed = max_active.load();
            while (now > observed &&
                   !max_active.compare_exchange_weak(observed, now)) {}
            std::this_thread::sleep_for(std::chrono::milliseconds(80));
            active.fetch_sub(1);
            return false;
        };
        photon::StepMeshDecodeJob first;
        photon::StepMeshDecodeJob second;
        std::string error;
        check(first.start("gate-a", decoder, &error),
              "first gated cache decoder should start");
        check(second.start("gate-b", decoder, &error),
              "second gated cache decoder should start");
        const auto deadline = std::chrono::steady_clock::now() +
                              std::chrono::seconds(2);
        while ((!first.finished() || !second.finished()) &&
               std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        check(first.finished() && second.finished(),
              "gated cache decoders should finish");
        check(max_active.load() == 1,
              "bulk cache decode preparation must be process-wide serialized");
    }
    {
        photon::StepMeshDecodeJob job;
        std::string error;
        check(job.start(
                  "slow-cache", [](const std::string&, photon::EditMesh*,
                                    std::string*) {
                      std::this_thread::sleep_for(std::chrono::milliseconds(250));
                      return false;
                  },
                  &error),
              "slow cache decoder should start");
        const auto begin = std::chrono::steady_clock::now();
        job.cancel();
        const double cancel_ms = std::chrono::duration<double, std::milli>(
                                     std::chrono::steady_clock::now() - begin)
                                     .count();
        check(cancel_ms < 100.0, "cache decoder cancel must never join");
        check(job.state() == photon::StepImportState::Cancelled,
              "cache decoder should publish cancellation immediately");
    }

    if (failures) {
        std::fprintf(stderr, "step_import_job_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("step_import_job_test: all checks passed\n");
    return 0;
#endif
}
