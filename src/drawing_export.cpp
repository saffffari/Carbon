#include "drawing_export.hpp"

#include <imgui.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <thread>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace photon {
namespace {
std::string quoted(const std::string& value) {
    std::string out = "\"";
    for (const unsigned char c : value) {
        if (c == '\\' || c == '"') { out.push_back('\\'); out.push_back(static_cast<char>(c)); }
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 0x20) out += ' ';
        else out.push_back(static_cast<char>(c));
    }
    return out + "\"";
}
struct DrawingSnapshot {
    std::vector<glm::vec3> vertices;
    std::vector<glm::uvec3> triangles;
    std::vector<EditMesh::Edge> edges;
    std::vector<uint32_t> solids;
    std::vector<uint8_t> hidden;
};
std::string run_export(DrawingSnapshot snapshot, std::string config, std::string output,
                       std::atomic<bool>* cancelled, bool* succeeded) {
    if (cancelled->load()) return "Drawing export cancelled.";
    std::vector<int64_t> mapping(snapshot.triangles.size(), -1);
    std::vector<glm::uvec3> visible;
    for (std::size_t i = 0; i < snapshot.triangles.size(); ++i) {
        const auto solid = i < snapshot.solids.size() ? snapshot.solids[i] : 0;
        if (solid < snapshot.hidden.size() && snapshot.hidden[solid]) continue;
        mapping[i] = static_cast<int64_t>(visible.size());
        visible.push_back(snapshot.triangles[i]);
    }
    if (visible.empty()) return "No visible triangles to export.";
    char temporary[] = "/tmp/carbon-drawing-XXXXXX";
    const int fd = mkstemp(temporary);
    if (fd < 0) return "Could not create a drawing snapshot file.";
    close(fd);
    const std::string request_path = temporary;
    const std::string log_path = request_path + ".log";
    struct Cleanup {
        std::string request, log;
        ~Cleanup() { std::error_code ec; std::filesystem::remove(request, ec); std::filesystem::remove(log, ec); }
    } cleanup{request_path, log_path};
    std::ofstream file(request_path);
    file << std::setprecision(9) << "{\"config\":" << config << ",\"vertices\":[";
    // Referenced vertices only, so hidden bodies do not inflate dimensions.
    std::vector<int64_t> vertex_map(snapshot.vertices.size(), -1);
    std::vector<glm::vec3> vertices;
    for (const auto& tri : visible) for (int j = 0; j < 3; ++j) {
        if (tri[j] >= vertex_map.size()) return "Mesh has an invalid triangle vertex.";
        if (vertex_map[tri[j]] < 0) {
            vertex_map[tri[j]] = static_cast<int64_t>(vertices.size());
            vertices.push_back(snapshot.vertices[tri[j]]);
        }
    }
    for (std::size_t i = 0; i < vertices.size(); ++i) {
        if (cancelled->load()) return "Drawing export cancelled.";
        const auto& p = vertices[i];
        if (i) file << ',';
        file << '[' << p.x << ',' << p.y << ',' << p.z << ']';
    }
    file << "],\"triangles\":[";
    for (std::size_t i = 0; i < visible.size(); ++i) {
        const auto& t = visible[i];
        if (i) file << ',';
        file << '[' << vertex_map[t.x] << ',' << vertex_map[t.y] << ',' << vertex_map[t.z] << ']';
    }
    file << "],\"edges\":[";
    bool first = true;
    for (const auto& edge : snapshot.edges) {
        const auto t0 = edge.t0 < mapping.size() ? mapping[edge.t0] : -1;
        const auto t1 = edge.t1 < mapping.size() ? mapping[edge.t1] : -1;
        if (t0 < 0 && t1 < 0) continue;
        if (edge.v0 >= vertex_map.size() || edge.v1 >= vertex_map.size()) continue;
        if (!first) file << ',';
        first = false;
        file << '[' << vertex_map[edge.v0] << ',' << vertex_map[edge.v1] << ',' << t0 << ',' << t1 << ','
             << ((edge.feature || t0 < 0 || t1 < 0) ? 1 : 0) << ']';
    }
    file << "]}";
    file.close();
    if (!file) return "Could not finish the drawing snapshot.";
    if (cancelled->load()) return "Drawing export cancelled.";
    const auto script = (std::filesystem::path(PHOTON_DATA_DIR).parent_path() / "tools/drawing_export.py").string();
    const char* override_python = std::getenv("CARBON_DRAWING_PYTHON");
    const std::string python = override_python && *override_python ? override_python : "python3";
    const int log = open(log_path.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (log < 0) return "Could not open the export log.";
    const pid_t child = fork();
    if (child == 0) {
        dup2(log, STDOUT_FILENO); dup2(log, STDERR_FILENO); close(log);
        execlp(python.c_str(), python.c_str(), script.c_str(), request_path.c_str(), output.c_str(), nullptr);
        _exit(127);
    }
    close(log);
    if (child < 0) return "Could not launch the drawing worker.";
    int status = 0;
    bool stopped = false;
    for (;;) {
        const pid_t result = waitpid(child, &status, WNOHANG);
        if (result == child) break;
        if (result < 0 && errno != EINTR) return "Could not read the drawing worker status.";
        if (cancelled->load() && !stopped) { kill(child, SIGTERM); stopped = true; }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (stopped) return "Drawing export cancelled. Any partial output remains labeled by its missing verification.json.";
    std::ifstream log_file(log_path);
    std::ostringstream log_text; log_text << log_file.rdbuf();
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        return "Drawing export failed: " + log_text.str();
    *succeeded = true;
    return "Created SVG/PDF drawing sheets and technical 5K view in " + output;
}
} // namespace

DrawingExport::~DrawingExport() {
    cancel_.store(true);
    if (job_.valid()) job_.wait();
}
bool DrawingExport::start(const EditMesh& mesh, const DrawingExportOptions& options,
                           const std::vector<uint8_t>* hidden, const std::string& source,
                           const std::string& bom, std::string* error) {
    poll();
    const auto reject = [&](const std::string& message) {
        if (error) *error = message;
        if (!busy_) { status_ = message; succeeded_ = false; }
        return false;
    };
    if (busy_) return reject("A drawing export is already running.");
    if (mesh.tris.empty()) return reject("Open a model before exporting drawings.");
    if (options.output_directory.empty()) return reject("Choose a new output directory.");
    for (const auto* field : {&options.output_directory, &options.title, &options.client,
                             &options.studio, &options.revision, &options.stamp_path, &options.notes}) {
        if (field->find('\0') != std::string::npos || field->size() > 65536)
            return reject("Drawing fields must be plain text and at most 65536 bytes.");
    }
    std::error_code ec;
    const auto output = std::filesystem::absolute(options.output_directory, ec).string();
    if (ec || std::filesystem::exists(output, ec) || ec)
        return reject("Choose a new output directory; existing exports are preserved.");
    std::string config = "{\"title\":" + quoted(options.title) + ",\"client\":" + quoted(options.client) +
        ",\"studio\":" + quoted(options.studio) + ",\"revision\":" + quoted(options.revision) +
        ",\"stamp\":" + quoted(options.stamp_path) + ",\"notes\":" + quoted(options.notes) +
        ",\"source\":" + quoted(source) + ",\"bom\":" + quoted(bom) + ",\"png\":" + (options.png ? "true" : "false") + "}";
    DrawingSnapshot snapshot{mesh.pos, mesh.tris, mesh.edges, mesh.tri_solid, hidden ? *hidden : std::vector<uint8_t>{}};
    cancel_.store(false);
    busy_ = true;
    succeeded_ = false;
    output_path_ = output;
    ++job_id_;
    status_ = "Projecting visible mesh edges in a background worker...";
    job_ = std::async(std::launch::async, [this, snapshot=std::move(snapshot), config=std::move(config), output]() mutable {
        bool success = false;
        try {
            auto message = run_export(std::move(snapshot), std::move(config), output, &cancel_, &success);
            return std::make_pair(success, std::move(message));
        }
        catch (const std::exception& error) { return std::make_pair(false, std::string("Drawing export failed: ") + error.what()); }
    });
    return true;
}
void DrawingExport::poll() {
    if (busy_ && job_.valid() && job_.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
        auto result = job_.get(); succeeded_ = result.first; status_ = std::move(result.second); busy_ = false;
    }
}
void DrawingExport::draw(const EditMesh& mesh, const std::vector<uint8_t>* hidden,
                          const std::string& source, const std::string& bom) {
    poll();
    if (!visible) return;
    ImGui::SetNextWindowSize(ImVec2(700, 570), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("TECHNICAL DRAWINGS", &visible)) { ImGui::End(); return; }
    ImGui::TextWrapped("11 x 17 landscape SVG/PDF sheets with aligned front, top and right views, overall dimensions, build notes and a 5120 x 2880 technical axonometric.");
    ImGui::TextWrapped("Mesh-based review: verify nominal dimensions, tolerances, materials and machining strategy before fabrication.");
    ImGui::BeginDisabled(busy_);
    ImGui::InputText("NEW OUTPUT DIRECTORY", output_.data(), output_.size());
    ImGui::InputText("PROJECT TITLE (OPTIONAL)", title_.data(), title_.size());
    ImGui::InputText("CLIENT (OPTIONAL)", client_.data(), client_.size());
    ImGui::InputText("STUDIO (OPTIONAL)", studio_.data(), studio_.size());
    ImGui::InputText("REVISION (OPTIONAL)", revision_.data(), revision_.size());
    ImGui::InputText("AUTHENTIC STAMP PNG (OPTIONAL)", stamp_.data(), stamp_.size());
    ImGui::InputTextMultiline("MANUFACTURING NOTES", notes_.data(), notes_.size(), ImVec2(-1, 100));
    ImGui::Checkbox("ALSO EXPORT NATIVE 5K PNG", &png_);
    if (ImGui::Button("EXPORT SVG + PDF")) {
        DrawingExportOptions options;
        options.output_directory = output_.data(); options.title = title_.data();
        options.client = client_.data(); options.studio = studio_.data();
        options.revision = revision_.data(); options.stamp_path = stamp_.data();
        options.notes = notes_.data(); options.png = png_;
        start(mesh, options, hidden, source, bom);
    }
    ImGui::EndDisabled();
    if (busy_) { ImGui::SameLine(); if (ImGui::Button("CANCEL")) cancel(); }
    if (!status_.empty()) ImGui::TextWrapped("%s", status_.c_str());
    ImGui::End();
}
} // namespace photon
