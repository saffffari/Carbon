#pragma once

#include "edit_mesh.hpp"

#include <array>
#include <atomic>
#include <future>
#include <string>

namespace photon {
struct DrawingExportOptions {
    std::string output_directory, title, client, studio, revision, stamp_path, notes;
    bool png = true;
};

class DrawingExport {
public:
    bool visible = false;
    ~DrawingExport();
    void draw(const EditMesh& mesh, const std::vector<uint8_t>* hidden = nullptr,
              const std::string& source = {}, const std::string& bom = {});
    bool start(const EditMesh&, const DrawingExportOptions&,
               const std::vector<uint8_t>* hidden = nullptr,
               const std::string& source = {}, const std::string& bom = {},
               std::string* error = nullptr);
    void cancel() { if (busy_) cancel_.store(true); }
    void poll(); // Main thread; completes a ready future without blocking.
    bool busy() const { return busy_; }
    bool succeeded() const { return succeeded_; }
    const std::string& status() const { return status_; }
    const std::string& output_path() const { return output_path_; }
    uint64_t job_id() const { return job_id_; }
private:
    std::array<char, 4096> output_{}, stamp_{};
    std::array<char, 256> title_{}, client_{}, studio_{}, revision_{};
    std::array<char, 4096> notes_{};
    std::atomic<bool> cancel_{false};
    std::future<std::pair<bool, std::string>> job_;
    std::string status_;
    std::string output_path_;
    uint64_t job_id_ = 0;
    bool png_ = true;
    bool busy_ = false;
    bool succeeded_ = false;
};
} // namespace photon
