#pragma once

#include "edit_mesh.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace photon {

// Persistent cache for the mesh-derived result of STEP/IGES ingestion. The
// source CAD remains immutable and authoritative; cache entries are disposable
// derived data under the user's cache directory.
inline constexpr const char* kStepMeshCacheSchema = "carbon-step-mesh-v1";
inline constexpr const char* kStepLoaderOptions =
    "step-fix-shell-orientation=false;linear-deflection=diag*1.2e-3;"
    "angular-deflection-rad=0.35;"
    "parallel=true;seeded-weld-epsilon=solid-bbox-diag*1e-5;crease-deg=30;"
    "brep-face-seeds=true;brep-solid-seeds=true";

enum class StepCacheDisposition {
    Hit,
    MissStored,
    MissNotStored,
};

struct StepCacheOptions {
    // Empty selects $XDG_CACHE_HOME/carbon/step-mesh, falling back to
    // $HOME/.cache/carbon/step-mesh.
    std::filesystem::path root;

    // Hard read/allocation and disk-retention bounds. A successful import is
    // still returned when an entry is too large to cache.
    std::uint64_t max_entry_bytes = 2ull * 1024 * 1024 * 1024;
    std::uint64_t max_cache_bytes = 8ull * 1024 * 1024 * 1024;
    std::uint32_t max_vertices = 100000000;
    std::uint32_t max_triangles = 100000000;
    std::uint32_t max_faces = 100000000;
    std::uint32_t max_edges = 300000000;

    // Tests and future loader revisions may override these. Every geometry-
    // affecting loader option belongs in loader_options; changing either
    // value deterministically invalidates old entries.
    std::string schema = kStepMeshCacheSchema;
    std::string loader_options = kStepLoaderOptions;
};

struct StepCacheReport {
    StepCacheDisposition disposition = StepCacheDisposition::MissNotStored;
    bool source_hash_reused = false;
    std::uint64_t source_bytes = 0;
    std::uint64_t cache_bytes = 0;
    double fingerprint_ms = 0.0;
    double cache_read_ms = 0.0;
    double loader_ms = 0.0;
    double cache_write_ms = 0.0;
    std::filesystem::path cache_path;
    // Cache diagnostics are deliberately separate from load errors: cache
    // failure never turns a valid STEP import into a product failure.
    std::string cache_diagnostic;
};

using StepLoadFunction =
    std::function<bool(const std::string&, EditMesh*, std::string*)>;

// App-facing wrapper around load_step(). Existing callers may replace
// load_step(path, out, err) directly; a cache miss preserves loader behavior.
bool load_step_cached(const std::string& path, EditMesh* out,
                      std::string* err = nullptr,
                      StepCacheReport* report = nullptr,
                      const StepCacheOptions& options = {});

// Injection seam used by the headless cache tests. Production callers should
// use load_step_cached() so OpenCASCADE remains isolated in step_loader.cpp.
bool load_step_cached_with(const std::string& path, EditMesh* out,
                           std::string* err, StepCacheReport* report,
                           const StepCacheOptions& options,
                           const StepLoadFunction& loader);

std::filesystem::path default_step_cache_root();

} // namespace photon
