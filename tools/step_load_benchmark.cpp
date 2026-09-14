#include "step_cache.hpp"
#include "step_loader.hpp"
#include "snap.hpp"

#include <bit>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#if defined(__linux__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;

struct Sample {
    std::string path;
    int pass = 0;
    std::uintmax_t bytes = 0;
    double milliseconds = 0.0;
    std::uint64_t rss_before_kib = 0;
    std::uint64_t rss_after_kib = 0;
    std::uint64_t peak_rss_kib = 0;
    std::size_t vertices = 0;
    std::size_t triangles = 0;
    std::size_t faces = 0;
    std::size_t edges = 0;
    std::uint32_t solids = 0;
    std::uint64_t mesh_hash = 0;
    bool derive = false;
    double render_mesh_ms = 0.0;
    std::size_t render_vertices = 0;
    double feature_lines_ms = 0.0;
    std::size_t feature_line_vertices = 0;
    double feature_vertices_ms = 0.0;
    std::size_t feature_vertices = 0;
    double snap_ms = 0.0;
    bool cache_mode = false;
    photon::StepCacheDisposition cache_disposition =
        photon::StepCacheDisposition::MissNotStored;
    bool source_hash_reused = false;
    double fingerprint_ms = 0.0;
    double cache_read_ms = 0.0;
    double loader_ms = 0.0;
    double cache_write_ms = 0.0;
    std::string cache_path;
    std::string cache_diagnostic;
    bool ok = false;
    std::string error;
};

std::uint64_t proc_status_kib(std::string_view key) {
#if defined(__linux__)
    std::ifstream in("/proc/self/status");
    std::string line;
    while (std::getline(in, line)) {
        if (!line.starts_with(key)) continue;
        std::istringstream values(line.substr(key.size()));
        std::uint64_t value = 0;
        if (values >> value) return value;
        break;
    }
#else
    (void)key;
#endif
    return 0;
}

std::uint64_t peak_rss_kib() {
#if defined(__linux__)
    const auto proc_peak = proc_status_kib("VmHWM:");
    if (proc_peak != 0) return proc_peak;
#endif
#if defined(__linux__) || defined(__APPLE__)
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0) {
#if defined(__APPLE__)
        return static_cast<std::uint64_t>(usage.ru_maxrss) / 1024;
#else
        return static_cast<std::uint64_t>(usage.ru_maxrss);
#endif
    }
#endif
    return 0;
}

std::uint64_t current_rss_kib() {
#if defined(__linux__)
    return proc_status_kib("VmRSS:");
#else
    return peak_rss_kib();
#endif
}

bool parse_positive_int(const std::string& text, int* out) {
    try {
        std::size_t used = 0;
        const int value = std::stoi(text, &used);
        if (used != text.size() || value < 1) return false;
        *out = value;
        return true;
    } catch (...) {
        return false;
    }
}

void hash_u64(std::uint64_t* hash, std::uint64_t value) {
    for (int byte = 0; byte < 8; ++byte) {
        *hash ^= (value >> (byte * 8)) & 0xffu;
        *hash *= 1099511628211ull;
    }
}

std::uint64_t mesh_provenance_hash(const photon::EditMesh& mesh) {
    std::uint64_t hash = 1469598103934665603ull;
    hash_u64(&hash, mesh.pos.size());
    for (const glm::vec3& p : mesh.pos) {
        hash_u64(&hash, std::bit_cast<std::uint32_t>(p.x));
        hash_u64(&hash, std::bit_cast<std::uint32_t>(p.y));
        hash_u64(&hash, std::bit_cast<std::uint32_t>(p.z));
    }
    hash_u64(&hash, mesh.tris.size());
    for (const glm::uvec3& tri : mesh.tris) {
        hash_u64(&hash, tri.x);
        hash_u64(&hash, tri.y);
        hash_u64(&hash, tri.z);
    }
    hash_u64(&hash, mesh.tri_face.size());
    for (const std::uint32_t face : mesh.tri_face) hash_u64(&hash, face);
    hash_u64(&hash, mesh.tri_solid.size());
    for (const std::uint32_t solid : mesh.tri_solid) hash_u64(&hash, solid);
    hash_u64(&hash, mesh.tri_material.size());
    for (const std::uint8_t material : mesh.tri_material) hash_u64(&hash, material);
    hash_u64(&hash, mesh.solid_count);
    for (const float bound : {mesh.bmin.x, mesh.bmin.y, mesh.bmin.z,
                              mesh.bmax.x, mesh.bmax.y, mesh.bmax.z})
        hash_u64(&hash, std::bit_cast<std::uint32_t>(bound));
    return hash;
}

const char* cache_disposition_name(photon::StepCacheDisposition disposition) {
    switch (disposition) {
        case photon::StepCacheDisposition::Hit: return "hit";
        case photon::StepCacheDisposition::MissStored: return "miss_stored";
        case photon::StepCacheDisposition::MissNotStored: return "miss_uncached";
    }
    return "unknown";
}

void print_sample(const Sample& sample) {
    std::cout << "STEP_BENCH"
              << " pass=" << sample.pass
              << " file=" << std::quoted(sample.path)
              << " bytes=" << sample.bytes
              << " ms=" << std::fixed << std::setprecision(3) << sample.milliseconds
              << " rss_before_kib=" << sample.rss_before_kib
              << " rss_after_kib=" << sample.rss_after_kib
              << " peak_rss_kib=" << sample.peak_rss_kib
              << " vertices=" << sample.vertices
              << " triangles=" << sample.triangles
              << " faces=" << sample.faces
              << " edges=" << sample.edges
              << " solids=" << sample.solids
              << " mesh_hash=0x" << std::hex << std::setw(16)
              << std::setfill('0') << sample.mesh_hash << std::dec
              << std::setfill(' ')
              << " status=" << (sample.ok ? "ok" : "error");
    if (sample.derive) {
        std::cout << " render_mesh_ms=" << sample.render_mesh_ms
                  << " render_vertices=" << sample.render_vertices
                  << " feature_lines_ms=" << sample.feature_lines_ms
                  << " feature_line_vertices=" << sample.feature_line_vertices
                  << " feature_vertices_ms=" << sample.feature_vertices_ms
                  << " feature_vertices=" << sample.feature_vertices
                  << " snap_ms=" << sample.snap_ms;
    }
    if (sample.cache_mode) {
        std::cout << " cache=" << cache_disposition_name(sample.cache_disposition)
                  << " source_hash_reused=" << (sample.source_hash_reused ? 1 : 0)
                  << " fingerprint_ms=" << sample.fingerprint_ms
                  << " cache_read_ms=" << sample.cache_read_ms
                  << " loader_ms=" << sample.loader_ms
                  << " cache_write_ms=" << sample.cache_write_ms
                  << " cache_path=" << std::quoted(sample.cache_path);
        if (!sample.cache_diagnostic.empty())
            std::cout << " cache_note=" << std::quoted(sample.cache_diagnostic);
    }
    if (!sample.error.empty()) std::cout << " error=" << std::quoted(sample.error);
    std::cout << '\n';
}

void print_usage(const char* argv0) {
    std::cerr << "usage: " << argv0
              << " [--passes N] [--cached] [--cache-root DIR] "
                 "[--derive] "
                 "FILE.step [FILE.step ...]\n";
}

} // namespace

int main(int argc, char** argv) {
    int passes = 2;
    bool cached = false;
    bool derive = false;
    std::filesystem::path cache_root;
    std::vector<std::string> paths;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--passes") {
            if (i + 1 >= argc || !parse_positive_int(argv[++i], &passes)) {
                print_usage(argv[0]);
                return 2;
            }
        } else if (arg == "--cached") {
            cached = true;
        } else if (arg == "--derive") {
            derive = true;
        } else if (arg == "--cache-root") {
            if (i + 1 >= argc) {
                print_usage(argv[0]);
                return 2;
            }
            cached = true;
            cache_root = argv[++i];
        } else if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        } else {
            paths.push_back(arg);
        }
    }
    if (paths.empty()) {
        print_usage(argv[0]);
        return 2;
    }

    std::cout << "STEP_BENCH_BEGIN"
              << " supported=" << (photon::step_supported() ? 1 : 0)
              << " mode=" << (cached ? "cached" : "raw")
              << " derive=" << (derive ? 1 : 0)
              << " passes=" << passes
              << " files=" << paths.size();
    if (cached) std::cout << " cache_root=" << std::quoted(cache_root.string());
    std::cout << '\n';

    std::vector<Sample> samples;
    samples.reserve(static_cast<std::size_t>(passes) * paths.size());
    int failures = 0;
    const auto suite_start = Clock::now();
    photon::StepCacheOptions cache_options;
    cache_options.root = cache_root;

    for (int pass = 1; pass <= passes; ++pass) {
        for (const auto& path : paths) {
            Sample sample;
            sample.path = path;
            sample.pass = pass;
            std::error_code file_error;
            sample.bytes = std::filesystem::file_size(path, file_error);
            if (file_error) sample.bytes = 0;
            sample.rss_before_kib = current_rss_kib();

            photon::EditMesh mesh;
            std::string error;
            photon::StepCacheReport cache_report;
            const auto start = Clock::now();
            sample.cache_mode = cached;
            sample.ok = cached
                            ? photon::load_step_cached(
                                  path, &mesh, &error, &cache_report, cache_options)
                            : photon::load_step(path, &mesh, &error);
            const auto stop = Clock::now();
            sample.milliseconds =
                std::chrono::duration<double, std::milli>(stop - start).count();
            sample.rss_after_kib = current_rss_kib();
            sample.peak_rss_kib = peak_rss_kib();
            sample.vertices = mesh.pos.size();
            sample.triangles = mesh.tris.size();
            sample.faces = mesh.faces.size();
            sample.edges = mesh.edges.size();
            sample.solids = mesh.solid_count;
            sample.mesh_hash = mesh_provenance_hash(mesh);
            sample.derive = derive && sample.ok;
            if (sample.derive) {
                {
                    const auto phase = Clock::now();
                    const photon::Mesh render = mesh.to_render_mesh();
                    sample.render_mesh_ms =
                        std::chrono::duration<double, std::milli>(
                            Clock::now() - phase).count();
                    sample.render_vertices = render.verts.size();
                }
                {
                    const auto phase = Clock::now();
                    const std::vector<glm::vec4> lines = mesh.feature_edge_lines();
                    sample.feature_lines_ms =
                        std::chrono::duration<double, std::milli>(
                            Clock::now() - phase).count();
                    sample.feature_line_vertices = lines.size();
                }
                {
                    const auto phase = Clock::now();
                    const std::vector<std::uint32_t> vertices = mesh.feature_verts();
                    sample.feature_vertices_ms =
                        std::chrono::duration<double, std::milli>(
                            Clock::now() - phase).count();
                    sample.feature_vertices = vertices.size();
                }
                {
                    photon::SnapEngine snap;
                    const auto phase = Clock::now();
                    snap.rebuild(mesh);
                    sample.snap_ms =
                        std::chrono::duration<double, std::milli>(
                            Clock::now() - phase).count();
                }
                sample.peak_rss_kib = peak_rss_kib();
            }
            if (cached) {
                sample.cache_disposition = cache_report.disposition;
                sample.source_hash_reused = cache_report.source_hash_reused;
                sample.fingerprint_ms = cache_report.fingerprint_ms;
                sample.cache_read_ms = cache_report.cache_read_ms;
                sample.loader_ms = cache_report.loader_ms;
                sample.cache_write_ms = cache_report.cache_write_ms;
                sample.cache_path = cache_report.cache_path.string();
                sample.cache_diagnostic = std::move(cache_report.cache_diagnostic);
            }
            sample.error = std::move(error);
            if (!sample.ok) ++failures;
            print_sample(sample);
            samples.push_back(std::move(sample));
        }
    }

    for (const auto& path : paths) {
        const Sample* first = nullptr;
        const Sample* last = nullptr;
        for (const auto& sample : samples) {
            if (sample.path != path || !sample.ok) continue;
            if (first == nullptr) first = &sample;
            last = &sample;
        }
        if (first == nullptr || last == nullptr) continue;
        const double speedup = last->milliseconds > 0.0
                                   ? first->milliseconds / last->milliseconds
                                   : 0.0;
        std::cout << "STEP_BENCH_COMPARE"
                  << " file=" << std::quoted(path)
                  << " first_ms=" << std::fixed << std::setprecision(3)
                  << first->milliseconds
                  << " last_ms=" << last->milliseconds
                  << " speedup=" << std::setprecision(2) << speedup << "x\n";
    }

    const double suite_ms = std::chrono::duration<double, std::milli>(
                                Clock::now() - suite_start)
                                .count();
    std::cout << "STEP_BENCH_END"
              << " samples=" << samples.size()
              << " failures=" << failures
              << " suite_ms=" << std::fixed << std::setprecision(3) << suite_ms
              << " peak_rss_kib=" << peak_rss_kib() << '\n';
    return failures == 0 ? 0 : 1;
}
