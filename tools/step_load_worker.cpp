#include "step_cache.hpp"
#include "step_import_job.hpp"

#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "[carbon] STEP worker: expected one source path\n");
        return 64;
    }

    std::fprintf(stderr, "[carbon] STEP worker: checking cache / tessellating\n");
    std::fflush(stderr);
    photon::EditMesh mesh;
    photon::StepCacheReport report;
    std::string error;
    if (!photon::load_step_cached(argv[1], &mesh, &error, &report)) {
        std::fprintf(stderr, "[carbon] STEP worker: source load failed: %s\n",
                     error.empty() ? "unknown error" : error.c_str());
        return photon::kStepWorkerLoadFailed;
    }
    if (report.disposition == photon::StepCacheDisposition::MissNotStored) {
        std::fprintf(
            stderr,
            "[carbon] STEP worker: source imported, but transfer cache is unavailable: %s\n",
            report.cache_diagnostic.empty() ? "cache entry was not stored"
                                            : report.cache_diagnostic.c_str());
        return photon::kStepWorkerTransferUnavailable;
    }
    std::fprintf(stderr, "[carbon] STEP worker: cache ready (%s)\n",
                 report.disposition == photon::StepCacheDisposition::Hit ? "hit"
                                                                         : "stored");
    return 0;
}
