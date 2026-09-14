// Headless persistence/corruption/invalidation tests for the derived STEP mesh
// cache. Uses an injected deterministic loader, so no OpenCASCADE or window is
// required.
#include "step_cache.hpp"
#include "primitives.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <bit>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace photon;

static int checks = 0, fails = 0;
#define CHECK(cond, msg)                                                        \
    do {                                                                        \
        ++checks;                                                               \
        if (!(cond)) {                                                          \
            ++fails;                                                            \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
        }                                                                       \
    } while (0)

namespace {

struct TemporaryDirectory {
    std::filesystem::path path;
    TemporaryDirectory() {
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
               ("carbon-step-cache-test-" + std::to_string(nonce));
        std::filesystem::create_directories(path);
    }
    ~TemporaryDirectory() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

int loader_calls = 0;
int mutating_loader_calls = 0;
int forbidden_loader_calls = 0;
bool mutate_source_once = false;

EditMesh fixture_mesh(unsigned variant) {
    EditMesh first = EditMesh::from_mesh(make_box(20.0f, 10.0f, 5.0f));
    EditMesh second = EditMesh::from_mesh(make_box(4.0f, 6.0f, 8.0f));
    std::vector<std::uint32_t> all(second.pos.size());
    for (std::uint32_t i = 0; i < all.size(); ++i) all[i] = i;
    second.transform_verts(all, glm::translate(glm::mat4(1.0f), glm::vec3(30, 2, 1)));
    first.append(second);
    for (std::uint32_t f = 0; f < first.faces.size(); ++f)
        first.set_material_faces({f}, static_cast<std::uint8_t>((f + variant) % 11));
    return first;
}

bool fake_loader(const std::string& path, EditMesh* out, std::string* error) {
    ++loader_calls;
    std::ifstream source(path, std::ios::binary);
    char first = 0;
    source.get(first);
    if (!source) {
        if (error) *error = "fake loader could not read source";
        return false;
    }
    *out = fixture_mesh(static_cast<unsigned char>(first));
    return true;
}

bool mutating_loader(const std::string& path, EditMesh* out, std::string* error) {
    ++mutating_loader_calls;
    std::ifstream source(path, std::ios::binary);
    char first = 0;
    source.get(first);
    if (!source) {
        if (error) *error = "mutating loader could not read source";
        return false;
    }
    *out = fixture_mesh(static_cast<unsigned char>(first));
    if (mutate_source_once) {
        mutate_source_once = false;
        std::ofstream replacement(path, std::ios::binary | std::ios::trunc);
        const std::string bytes = "B-ISO-10303-21-SAME-SIZE";
        replacement.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    return true;
}

bool forbidden_loader(const std::string&, EditMesh*, std::string* error) {
    ++forbidden_loader_calls;
    if (error) *error = "cache hit unexpectedly invoked loader";
    return false;
}

bool same_float(float a, float b) {
    return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}

bool same_vec3(const glm::vec3& a, const glm::vec3& b) {
    return same_float(a.x, b.x) && same_float(a.y, b.y) && same_float(a.z, b.z);
}

bool same_mesh(const EditMesh& a, const EditMesh& b) {
    if (a.pos.size() != b.pos.size() || a.tris != b.tris ||
        a.tri_material != b.tri_material || a.tri_solid != b.tri_solid ||
        a.tri_face != b.tri_face || a.faces.size() != b.faces.size() ||
        a.edges.size() != b.edges.size() || a.solid_count != b.solid_count ||
        !same_vec3(a.bmin, b.bmin) || !same_vec3(a.bmax, b.bmax))
        return false;
    for (std::size_t i = 0; i < a.pos.size(); ++i)
        if (!same_vec3(a.pos[i], b.pos[i])) return false;
    for (std::size_t i = 0; i < a.faces.size(); ++i) {
        const EditMesh::Face& lhs = a.faces[i];
        const EditMesh::Face& rhs = b.faces[i];
        if (lhs.tris != rhs.tris || !same_vec3(lhs.normal, rhs.normal) ||
            !same_vec3(lhs.center, rhs.center) || lhs.solid != rhs.solid ||
            lhs.planar != rhs.planar)
            return false;
    }
    for (std::size_t i = 0; i < a.edges.size(); ++i) {
        const EditMesh::Edge& lhs = a.edges[i];
        const EditMesh::Edge& rhs = b.edges[i];
        if (lhs.v0 != rhs.v0 || lhs.v1 != rhs.v1 || lhs.t0 != rhs.t0 ||
            lhs.t1 != rhs.t1 || lhs.feature != rhs.feature)
            return false;
    }
    return true;
}

void write_source(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

} // namespace

int main() {
    TemporaryDirectory temporary;
    const std::filesystem::path source = temporary.path / "fixture.step";
    const std::string source_a = "A-ISO-10303-21-SAME-SIZE";
    const std::string source_b = "B-ISO-10303-21-SAME-SIZE";
    CHECK(source_a.size() == source_b.size(), "source mutation fixture keeps byte size");
    write_source(source, source_a);

    StepCacheOptions options;
    options.root = temporary.path / "cache";
    EditMesh cold, warm;
    StepCacheReport cold_report, warm_report;
    std::string error;
    CHECK(load_step_cached_with(source.string(), &cold, &error, &cold_report,
                                options, fake_loader),
          error.c_str());
    CHECK(loader_calls == 1, "cold load invokes tessellation loader once");
    CHECK(cold_report.disposition == StepCacheDisposition::MissStored,
          "cold load atomically stores a derived mesh");
    CHECK(std::filesystem::is_regular_file(cold_report.cache_path),
          "cold load publishes one cache object");
    CHECK(cold_report.cache_bytes > 160, "cache report exposes bounded entry size");

    CHECK(load_step_cached_with(source.string(), &warm, &error, &warm_report,
                                options, fake_loader),
          error.c_str());
    CHECK(loader_calls == 1, "warm load bypasses tessellation loader");
    CHECK(warm_report.disposition == StepCacheDisposition::Hit,
          "warm load reports a cache hit truthfully");
    CHECK(warm_report.source_hash_reused,
          "warm load reuses persisted source hash when strong stat is unchanged");
    CHECK(same_mesh(cold, warm),
          "cache hit restores positions/topology/material/face/solid identities exactly");

    // Corruption cannot reach EditMesh: the payload digest and topology checks
    // reject it, remove only the disposable entry, and regenerate from source.
    {
        std::fstream cache(cold_report.cache_path,
                           std::ios::binary | std::ios::in | std::ios::out);
        cache.seekg(170);
        char byte = 0;
        cache.read(&byte, 1);
        byte ^= 0x5a;
        cache.seekp(170);
        cache.write(&byte, 1);
    }
    StepCacheReport recovered_report;
    EditMesh recovered;
    CHECK(load_step_cached_with(source.string(), &recovered, &error,
                                &recovered_report, options, fake_loader),
          error.c_str());
    CHECK(loader_calls == 2, "corrupt cache falls back to the authoritative source");
    CHECK(recovered_report.disposition == StepCacheDisposition::MissStored,
          "corrupt entry is replaced with a valid derived cache");
    CHECK(!recovered_report.cache_diagnostic.empty(),
          "corrupt-cache regeneration remains observable");
    CHECK(same_mesh(cold, recovered), "corruption recovery returns exact source geometry");

    // Header counts carry identity too. They are authenticated together with
    // the payload so a bit flip cannot silently add/remove logical solids.
    {
        std::fstream cache(recovered_report.cache_path,
                           std::ios::binary | std::ios::in | std::ios::out);
        cache.seekg(144); // little-endian solid_count in the fixed header
        char byte = 0;
        cache.read(&byte, 1);
        byte ^= 0x01;
        cache.seekp(144);
        cache.write(&byte, 1);
    }
    StepCacheReport header_recovered_report;
    EditMesh header_recovered;
    CHECK(load_step_cached_with(source.string(), &header_recovered, &error,
                                &header_recovered_report, options, fake_loader),
          error.c_str());
    CHECK(loader_calls == 3,
          "corrupt identity header falls back to the authoritative source");
    CHECK(header_recovered_report.disposition == StepCacheDisposition::MissStored,
          "corrupt identity header is replaced atomically");
    CHECK(same_mesh(cold, header_recovered),
          "header corruption cannot change restored solid identity");

    // Geometry-affecting loader schema/options are part of the cache identity.
    StepCacheOptions revised = options;
    revised.schema = "carbon-step-mesh-v2-test";
    StepCacheReport revised_report;
    EditMesh revised_mesh;
    CHECK(load_step_cached_with(source.string(), &revised_mesh, &error,
                                &revised_report, revised, fake_loader),
          error.c_str());
    CHECK(loader_calls == 4 &&
              revised_report.disposition == StepCacheDisposition::MissStored,
          "loader schema change deterministically invalidates the old entry");
    CHECK(revised_report.cache_path != recovered_report.cache_path,
          "schema change receives a separate content-addressed object");

    // Content changes invalidate even when the byte count is identical.
    write_source(source, source_b);
    StepCacheReport changed_report;
    EditMesh changed;
    CHECK(load_step_cached_with(source.string(), &changed, &error, &changed_report,
                                options, fake_loader),
          error.c_str());
    CHECK(loader_calls == 5 &&
              changed_report.disposition == StepCacheDisposition::MissStored,
          "source content change invalidates cached geometry");
    CHECK(changed_report.cache_path != recovered_report.cache_path,
          "changed source content receives a new cache key");
    CHECK(!same_mesh(changed, recovered),
          "changed source cannot return the previous cached material identity");
    std::ifstream source_check(source, std::ios::binary);
    const std::string preserved((std::istreambuf_iterator<char>(source_check)),
                                std::istreambuf_iterator<char>());
    CHECK(preserved == source_b, "cache never overwrites the imported source");

    // An entry over configured limits is still a successful import, but the
    // report refuses to pretend it was persisted.
    StepCacheOptions bounded = options;
    bounded.schema = "bounded-test";
    bounded.max_entry_bytes = 200;
    StepCacheReport bounded_report;
    EditMesh bounded_mesh;
    CHECK(load_step_cached_with(source.string(), &bounded_mesh, &error,
                                &bounded_report, bounded, fake_loader),
          error.c_str());
    CHECK(loader_calls == 6 &&
              bounded_report.disposition == StepCacheDisposition::MissNotStored,
          "oversize derived mesh loads but is not cached");
    CHECK(!std::filesystem::exists(bounded_report.cache_path),
          "oversize entry leaves no misleading cache object");

    bool temporary_left = false;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(options.root))
        if (entry.path().filename().string().find(".tmp.") != std::string::npos)
            temporary_left = true;
    CHECK(!temporary_left, "atomic publication leaves no temporary artifacts");

    // A loader result may only be published under the fingerprint for the
    // exact source bytes it consumed. Mutation during the first load forces a
    // complete retry; only the stable second version reaches the cache.
    const std::filesystem::path race_source = temporary.path / "mutating.step";
    write_source(race_source, source_a);
    StepCacheOptions race_options;
    race_options.root = temporary.path / "race-cache";
    mutate_source_once = true;
    StepCacheReport race_report;
    EditMesh race_mesh;
    CHECK(load_step_cached_with(race_source.string(), &race_mesh, &error,
                                &race_report, race_options, mutating_loader),
          error.c_str());
    CHECK(mutating_loader_calls == 2,
          "mid-load source mutation retries the complete fingerprint/load transaction");
    CHECK(race_report.disposition == StepCacheDisposition::MissStored,
          "only the stable retried source version is cached");
    CHECK(same_mesh(race_mesh, fixture_mesh(static_cast<unsigned>('B'))),
          "returned geometry matches the final stable source version");
    CHECK(race_report.cache_diagnostic.find("concurrent source mutation") !=
              std::string::npos,
          "source mutation retry remains observable");

    StepCacheReport race_hit_report;
    EditMesh race_hit;
    CHECK(load_step_cached_with(race_source.string(), &race_hit, &error,
                                &race_hit_report, race_options, forbidden_loader),
          error.c_str());
    CHECK(forbidden_loader_calls == 0 &&
              race_hit_report.disposition == StepCacheDisposition::Hit,
          "retried stable content key produces a loader-free cache hit");
    CHECK(same_mesh(race_mesh, race_hit),
          "retried cache hit preserves exact final-source identity");

    // Killed writers leave files only in root/tmp. Dead-PID temps are swept on
    // the next cache entry, while a young unknown owner is retained and
    // counted rather than deleted unsafely.
    const std::filesystem::path temp_root = race_options.root / "tmp";
    std::filesystem::create_directories(temp_root);
    const std::filesystem::path dead_temp =
        temp_root / "orphan.cstepmesh.tmp.2147483647.0";
    write_source(dead_temp, std::string(4096, 'x'));
    StepCacheReport swept_report;
    EditMesh swept_mesh;
    CHECK(load_step_cached_with(race_source.string(), &swept_mesh, &error,
                                &swept_report, race_options, forbidden_loader),
          error.c_str());
    CHECK(!std::filesystem::exists(dead_temp),
          "dead-writer cache temporary is swept before cache probing");

    const std::filesystem::path unknown_temp =
        temp_root / "foreign.cstepmesh.tmp.unknown.0";
    write_source(unknown_temp, std::string(4096, 'y'));
    StepCacheOptions tight_options = race_options;
    tight_options.max_cache_bytes = 1;
    StepCacheReport locked_report;
    EditMesh locked_mesh;
    CHECK(load_step_cached_with(race_source.string(), &locked_mesh, &error,
                                &locked_report, tight_options, forbidden_loader),
          error.c_str());
    CHECK(std::filesystem::exists(unknown_temp),
          "young unknown-writer temporary is not deleted under a possible live writer");
    CHECK(locked_report.cache_diagnostic.find("temporaries exceed retention bound") !=
              std::string::npos,
          "retained temporary bytes count truthfully against the cache bound");
    std::error_code cleanup_error;
    std::filesystem::remove(unknown_temp, cleanup_error);

    std::printf("step_cache_test: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
