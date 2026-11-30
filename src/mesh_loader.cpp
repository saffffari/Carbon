#include "mesh_loader.hpp"
#include "format_io.hpp"
#include "mesh_import.hpp"

#include <stb_image.h>
#include <tinyply.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <istream>
#include <limits>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>

namespace photon {

using tinyply::PlyData;
using tinyply::PlyFile;
using tinyply::Type;

namespace {

// Recompute the bounding box and (if requested) area-weighted per-vertex normals
// from the current vertices + indices. Always run finalize before returning a mesh.
void finalize(Mesh& m, bool compute_normals) {
    glm::vec3 bmin{std::numeric_limits<float>::max()};
    glm::vec3 bmax{std::numeric_limits<float>::lowest()};
    for (const auto& v : m.verts) {
        bmin = glm::min(bmin, v.pos);
        bmax = glm::max(bmax, v.pos);
    }
    m.bmin = bmin;
    m.bmax = bmax;

    if (!compute_normals) return;
    for (auto& v : m.verts) v.normal = glm::vec3(0.0f);
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        uint32_t a = m.indices[i], b = m.indices[i + 1], c = m.indices[i + 2];
        if (a >= m.verts.size() || b >= m.verts.size() || c >= m.verts.size()) continue;
        glm::vec3 p0 = m.verts[a].pos, p1 = m.verts[b].pos, p2 = m.verts[c].pos;
        // Un-normalized cross => weighted by triangle area; sum over incident faces.
        glm::vec3 fn = glm::cross(p1 - p0, p2 - p0);
        m.verts[a].normal += fn;
        m.verts[b].normal += fn;
        m.verts[c].normal += fn;
    }
    for (auto& v : m.verts) {
        float len = glm::length(v.normal);
        v.normal = (len > 1e-12f) ? v.normal / len : glm::vec3(0.0f, 1.0f, 0.0f);
    }
}

std::string to_lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// ----------------------------- MTL -----------------------------------------
// An OBJ's materials arrive as read-only ImportedMaterial facts. Nothing in an
// MTL can fail the OBJ: an unreadable library, a name no library defines or
// an unreadable texture falls back and is named in the load note.

namespace fs = std::filesystem;

std::string trim_copy(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) ++a;
    while (b > a && std::isspace((unsigned char)s[b - 1])) --b;
    return std::string(s.substr(a, b - a));
}

bool parse_number(std::string_view tok, float* out) {
    if (!tok.empty() && tok.front() == '+') tok.remove_prefix(1);
    float v = 0.0f;
    const auto [end, ec] = std::from_chars(tok.data(), tok.data() + tok.size(), v);
    if (ec != std::errc() || end != tok.data() + tok.size() || !std::isfinite(v)) return false;
    *out = v;
    return true;
}

// Whitespace-separated tokens with their offsets (names may hold spaces, so
// callers sometimes want "the rest of the line from token i").
struct Token {
    std::string_view text;
    size_t at = 0;
};
std::vector<Token> tokens_of(std::string_view s) {
    std::vector<Token> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && std::isspace((unsigned char)s[i])) ++i;
        const size_t a = i;
        while (i < s.size() && !std::isspace((unsigned char)s[i])) ++i;
        if (i > a) out.push_back({s.substr(a, i - a), a});
    }
    return out;
}

// A statement's keyword (lower case) and its trimmed arguments.
bool split_statement(std::string line, std::string* keyword, std::string* args) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const std::vector<Token> t = tokens_of(line);
    if (t.empty() || t[0].text[0] == '#') return false;
    *keyword = to_lower(std::string(t[0].text));
    *args = trim_copy(std::string_view(line).substr(t[0].at + t[0].text.size()));
    return true;
}

// The file name of a map statement after its options (-s/-o/-t u [v [w]],
// -mm base gain, -bm/-boost/-texres value, -blendu/-blendv/-clamp/-cc on|off,
// -imfchan c, -type t). An unknown option swallows the numbers after it. The
// name is the rest of the line, so it may contain spaces.
std::string map_file_name(std::string_view args) {
    const std::vector<Token> t = tokens_of(args);
    size_t i = 0;
    float num = 0.0f;
    while (i < t.size() && t[i].text.size() > 1 && t[i].text[0] == '-' &&
           !parse_number(t[i].text, &num)) {
        const std::string opt = to_lower(std::string(t[i].text));
        ++i;
        int arity = 3;
        bool word = false;
        if (opt == "-mm") arity = 2;
        else if (opt == "-bm" || opt == "-boost" || opt == "-texres") arity = 1;
        else if (opt == "-blendu" || opt == "-blendv" || opt == "-clamp" || opt == "-cc" ||
                 opt == "-imfchan" || opt == "-type") {
            arity = 1;
            word = true;
        }
        for (int k = 0; k < arity && i < t.size(); ++k) {
            if (!word && !parse_number(t[i].text, &num)) break;
            ++i;
        }
    }
    return i < t.size() ? trim_copy(args.substr(t[i].at)) : std::string();
}

// A file an OBJ or MTL names, relative to `dir` unless absolute. Paths
// written on another machine are common (C:\models\wood.png): backslashes
// read as separators and the bare file name beside `dir` is tried last.
fs::path resolve_beside(const fs::path& dir, std::string name) {
    std::replace(name.begin(), name.end(), '\\', '/');
    const fs::path p(name);
    std::vector<fs::path> candidates{p.is_absolute() ? p : dir / p};
    if (p.has_filename()) candidates.push_back(dir / p.filename());
    std::error_code ec;
    for (const fs::path& c : candidates)
        if (fs::is_regular_file(c, ec)) return c;
    return candidates.front(); // does not exist; named in the note
}

struct MtlSpec {
    std::string name;
    glm::vec3 kd{0.8f};
    glm::vec3 ks{0.0f};
    bool has_ks = false;
    float ns = 0.0f;
    bool has_ns = false;
    float d = 1.0f;
    bool has_d = false;
    float tr = 0.0f;
    bool has_tr = false;
    glm::vec3 ke{0.0f};
    int illum = -1;
    float pr = -1.0f, pm = -1.0f;
    std::string map_kd;
};

// "Kd r [g b]"; the spectral / xyz forms are not read (the statement keeps
// its default).
bool parse_color(std::string_view args, glm::vec3* out) {
    const std::vector<Token> t = tokens_of(args);
    float c[3] = {0.0f, 0.0f, 0.0f};
    if (t.empty() || !parse_number(t[0].text, &c[0])) return false;
    c[1] = c[2] = c[0];
    for (size_t k = 1; k < 3 && k < t.size(); ++k)
        if (!parse_number(t[k].text, &c[k])) return false;
    *out = {c[0], c[1], c[2]};
    return true;
}

// The first numeric argument ("d -halo 0.5" reads 0.5).
bool parse_scalar(std::string_view args, float* out) {
    for (const Token& t : tokens_of(args))
        if (parse_number(t.text, out)) return true;
    return false;
}

bool read_mtl(const fs::path& file, std::vector<MtlSpec>* out) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return false;
    std::ifstream in(file);
    if (!in) return false;
    std::string line, kw, args;
    size_t cur = (size_t)-1;
    while (std::getline(in, line)) {
        if (!split_statement(line, &kw, &args)) continue;
        if (kw == "newmtl") {
            out->emplace_back();
            out->back().name = args;
            cur = out->size() - 1;
            continue;
        }
        if (cur == (size_t)-1) continue; // statements before any newmtl
        MtlSpec& s = (*out)[cur];
        float v = 0.0f;
        if (kw == "kd") parse_color(args, &s.kd);
        else if (kw == "ks") s.has_ks = parse_color(args, &s.ks) || s.has_ks;
        else if (kw == "ke") parse_color(args, &s.ke);
        else if (kw == "ns") { if (parse_scalar(args, &v)) { s.ns = v; s.has_ns = true; } }
        else if (kw == "d") { if (parse_scalar(args, &v)) { s.d = v; s.has_d = true; } }
        else if (kw == "tr") { if (parse_scalar(args, &v)) { s.tr = v; s.has_tr = true; } }
        else if (kw == "illum") { if (parse_scalar(args, &v)) s.illum = (int)v; }
        else if (kw == "pr") { if (parse_scalar(args, &v)) s.pr = v; }
        else if (kw == "pm") { if (parse_scalar(args, &v)) s.pm = v; }
        else if (kw == "map_kd") s.map_kd = map_file_name(args);
    }
    return true;
}

// The mean colour of a texture, LINEAR, alpha-weighted so a cut-out's matte
// does not tint it (mesh_import.cpp: sampled on a <= 1024 x 1024 grid;
// images over 8192^2 pixels are refused rather than decoded).
bool texture_mean_linear(const fs::path& file, glm::vec3* out) {
    const TextureMean m = texture_mean_file(file.string());
    if (m.ok) *out = m.color;
    return m.ok;
}

struct MaterialReport {
    std::vector<std::string> missing_mtl; // as the OBJ names them
    std::vector<std::string> undefined;   // usemtl names no library defines
    std::vector<std::string> missing_tex; // map_Kd as the MTL names them
    int flattened = 0;
    int folded = 0;
    bool no_library = false;
};

struct TextureMeans {
    std::unordered_map<std::string, bool> ok; // resolved path -> readable
    std::unordered_map<std::string, glm::vec3> mean;
};

ImportedMaterial build_material(const MtlSpec& s, const fs::path& mtl_dir, TextureMeans* textures,
                                MaterialReport* report) {
    ImportedMaterial m;
    m.name = s.name;
    // Kd and Ke are taken as linear reflectance / radiance (Blender's reading).
    m.albedo = glm::clamp(s.kd, 0.0f, 1.0f);
    // Roughness: Pr when given; no highlight (illum 0/1, black Ks) is fully
    // rough; otherwise Ns through Blender's mapping, so a Blender round trip
    // keeps its value; DEFAULT's 0.55 when nothing says.
    if (s.pr >= 0.0f)
        m.roughness = std::clamp(s.pr, 0.0f, 1.0f);
    else if (s.illum == 0 || s.illum == 1 ||
             (s.has_ks && std::max({s.ks.x, s.ks.y, s.ks.z}) <= 1e-4f))
        m.roughness = 1.0f;
    else if (s.has_ns)
        m.roughness = 1.0f - std::sqrt(std::clamp(s.ns, 0.0f, 1000.0f) / 1000.0f);
    m.metallic = s.pm >= 0.0f ? std::clamp(s.pm, 0.0f, 1.0f) : 0.0f;
    m.opacity = std::clamp(s.has_d ? s.d : s.has_tr ? 1.0f - s.tr : 1.0f, 0.0f, 1.0f);
    m.emission = glm::max(s.ke, 0.0f);
    if (!s.map_kd.empty()) {
        // The renderer carries no UVs, so the map is flattened to its mean
        // colour, which replaces Kd (exporters often write a placeholder Kd
        // beside a map, and Blender's importer ignores it too). A map that
        // cannot be read leaves Kd standing.
        const fs::path tex = resolve_beside(mtl_dir, s.map_kd);
        m.texture = tex.string();
        auto [it, fresh] = textures->ok.emplace(m.texture, false);
        if (fresh) {
            glm::vec3 mean(0.0f);
            it->second = texture_mean_linear(tex, &mean);
            if (it->second) textures->mean[m.texture] = mean;
        }
        if (it->second) {
            m.albedo = textures->mean[m.texture];
            m.texture_state = ImportedTexture::Flattened;
            ++report->flattened;
        } else {
            m.texture_state = ImportedTexture::Missing;
            report->missing_tex.push_back(s.map_kd);
        }
    }
    return m;
}

std::string material_note(const MaterialReport& r) {
    auto first_plus = [](const std::vector<std::string>& v) {
        return v.front() + (v.size() > 1 ? " +" + std::to_string(v.size() - 1) : std::string());
    };
    std::string note;
    auto add = [&](const std::string& part) { note += (note.empty() ? "" : " \xC2\xB7 ") + part; };
    if (!r.missing_mtl.empty()) add("MTL NOT FOUND: " + first_plus(r.missing_mtl));
    if (!r.undefined.empty())
        add((r.no_library ? "NO MTL FOR " : "NOT IN MTL: ") + first_plus(r.undefined));
    if (!r.missing_mtl.empty() || !r.undefined.empty()) add("DEFAULT MATERIAL");
    if (!r.missing_tex.empty()) add("TEXTURE NOT READ: " + first_plus(r.missing_tex));
    if (r.flattened == 1) add("TEXTURE SHOWN AS ITS AVERAGE COLOR");
    else if (r.flattened > 1) add(std::to_string(r.flattened) + " TEXTURES SHOWN AS AVERAGE COLOR");
    if (r.folded > 0) add(std::to_string(r.folded) + " MATERIALS PAST 237 MERGED BY COLOR");
    return note;
}

// Resolve the OBJ's usemtl names against its mtllib libraries into
// mesh->materials + mesh->tri_material (tri_slot: the usemtl slot of every
// triangle, -1 before any usemtl).
void resolve_obj_materials(const std::string& obj_path, const std::vector<std::string>& mtllibs,
                           const std::vector<std::string>& slot_names,
                           const std::vector<int>& tri_slot, Mesh* mesh, std::string* note) {
    const fs::path dir = fs::path(obj_path).parent_path();
    MaterialReport report;
    report.no_library = mtllibs.empty();
    // Libraries in mtllib order; the first definition of a name wins.
    std::vector<std::pair<MtlSpec, fs::path>> specs; // spec + the directory of its MTL
    std::unordered_map<std::string, size_t> spec_of;
    std::set<std::string> read_files;
    for (const std::string& stmt : mtllibs) {
        // "mtllib a.mtl b.mtl" names several libraries, yet one name may also
        // contain spaces: the whole statement wins when it names a file.
        std::vector<std::string> names;
        std::error_code ec;
        if (fs::is_regular_file(resolve_beside(dir, stmt), ec)) names.push_back(stmt);
        else
            for (const Token& t : tokens_of(stmt)) names.emplace_back(t.text);
        for (const std::string& name : names) {
            const fs::path file = resolve_beside(dir, name);
            if (!read_files.insert(file.lexically_normal().string()).second) continue;
            std::vector<MtlSpec> lib;
            if (!read_mtl(file, &lib)) {
                report.missing_mtl.push_back(name);
                std::fprintf(stderr, "[carbon] %s: MTL not readable: %s\n", obj_path.c_str(),
                             file.string().c_str());
                continue;
            }
            for (MtlSpec& s : lib)
                if (spec_of.emplace(s.name, specs.size()).second)
                    specs.emplace_back(std::move(s), file.parent_path());
        }
    }

    // Decoding dominates an open with textures: decode every texture the used
    // materials name once, a few at a time, before building them.
    TextureMeans textures;
    {
        std::vector<std::string> paths;
        for (const std::string& name : slot_names) {
            const auto it = spec_of.find(name);
            if (it == spec_of.end() || specs[it->second].first.map_kd.empty()) continue;
            std::string p = resolve_beside(specs[it->second].second,
                                           specs[it->second].first.map_kd).string();
            if (textures.ok.emplace(p, false).second) paths.push_back(std::move(p));
        }
        std::vector<glm::vec3> means(paths.size(), glm::vec3(0.0f));
        std::vector<uint8_t> ok(paths.size(), 0);
        std::atomic<size_t> next{0};
        auto work = [&] {
            for (size_t i; (i = next.fetch_add(1)) < paths.size();)
                ok[i] = texture_mean_linear(paths[i], &means[i]) ? 1 : 0;
        };
        const size_t workers =
            std::min<size_t>(paths.size(), std::clamp(std::thread::hardware_concurrency(), 1u, 4u));
        std::vector<std::thread> pool;
        for (size_t w = 1; w < workers; ++w) pool.emplace_back(work);
        work();
        for (std::thread& t : pool) t.join();
        for (size_t i = 0; i < paths.size(); ++i) {
            textures.ok[paths[i]] = ok[i] != 0;
            if (ok[i]) textures.mean[paths[i]] = means[i];
        }
    }
    std::vector<uint8_t> slot_id(slot_names.size(), 0);
    for (size_t i = 0; i < slot_names.size(); ++i) {
        const auto it = spec_of.find(slot_names[i]);
        if (it == spec_of.end()) {
            report.undefined.push_back(slot_names[i]);
            std::fprintf(stderr, "[carbon] %s: material not defined by any MTL: %s\n",
                         obj_path.c_str(), slot_names[i].c_str());
            continue;
        }
        const ImportedMaterial m = build_material(specs[it->second].first,
                                                  specs[it->second].second, &textures, &report);
        if (m.texture_state == ImportedTexture::Missing)
            std::fprintf(stderr, "[carbon] %s: texture not readable for %s: %s\n",
                         obj_path.c_str(), m.name.c_str(), m.texture.c_str());
        bool folded = false;
        slot_id[i] = intern_imported_material(mesh->materials, m, &folded);
        report.folded += folded ? 1 : 0;
    }
    if (!mesh->materials.empty()) {
        mesh->tri_material.resize(tri_slot.size());
        for (size_t t = 0; t < tri_slot.size(); ++t)
            mesh->tri_material[t] = tri_slot[t] < 0 ? 0 : slot_id[(size_t)tri_slot[t]];
    }
    if (note) *note = material_note(report);
}

// ----------------------------- OBJ -----------------------------------------

Mesh load_obj(const std::string& path, std::string* err, std::string* note) {
    Mesh mesh;
    std::ifstream fs(path);
    if (!fs) {
        if (err) *err = "cannot open file: " + path;
        return mesh;
    }

    std::vector<glm::vec3> positions;
    std::vector<glm::vec3> normals;
    bool had_normals = false;

    // Materials: mtllib statements as written, usemtl names in first-use
    // order, and the active usemtl slot of every emitted triangle.
    std::vector<std::string> mtllibs;
    std::vector<std::string> slot_names;
    std::unordered_map<std::string, int> slot_of;
    std::vector<int> tri_slot;
    int slot = -1;

    // Cache (posIdx,normIdx) -> emitted vertex index so shared verts are reused
    // (an OBJ vertex is the unique pairing of a position and a normal).
    std::unordered_map<long long, uint32_t> emitted;
    auto pack = [](int p, int n) -> long long {
        // Disjoint 64-bit pack: position in the high 32 bits, normal in the low 32, so
        // distinct (p,n) pairs never collide. (The old `<<21 ^` aliased past ~2M normals.)
        return ((long long)(p + 1) << 32) | (long long)(uint32_t)(n + 1);
    };

    auto fix_index = [](int idx, int count) -> int {
        // OBJ is 1-based; negative indices are relative to the end.
        if (idx > 0) return idx - 1;
        if (idx < 0) return count + idx;
        return -1;
    };

    std::string line;
    while (std::getline(fs, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        std::string tag;
        ss >> tag;
        if (tag == "v") {
            glm::vec3 p(0.0f); // zero-init so a truncated "v" line stays finite, not NaN
            ss >> p.x >> p.y >> p.z;
            positions.push_back(p);
        } else if (tag == "vn") {
            glm::vec3 nrm(0.0f);
            ss >> nrm.x >> nrm.y >> nrm.z;
            normals.push_back(nrm);
            had_normals = true;
        } else if (tag == "mtllib" || tag == "usemtl") {
            // Names and paths are the rest of the line (they may hold spaces).
            std::string rest;
            std::getline(ss, rest);
            rest = trim_copy(rest);
            if (tag == "mtllib") {
                if (!rest.empty()) mtllibs.push_back(rest);
            } else if (rest.empty()) {
                slot = -1;
            } else {
                auto [it, inserted] = slot_of.emplace(rest, (int)slot_names.size());
                if (inserted) slot_names.push_back(rest);
                slot = it->second;
            }
        } else if (tag == "f") {
            // Parse the polygon's verts, then fan-triangulate.
            std::vector<uint32_t> face;
            std::string tok;
            while (ss >> tok) {
                int pi = 0, ni = 0;
                // Forms: a | a/t | a/t/n | a//n
                size_t s1 = tok.find('/');
                if (s1 == std::string::npos) {
                    pi = std::atoi(tok.c_str());
                } else {
                    pi = std::atoi(tok.substr(0, s1).c_str());
                    size_t s2 = tok.find('/', s1 + 1);
                    if (s2 != std::string::npos && s2 + 1 < tok.size())
                        ni = std::atoi(tok.substr(s2 + 1).c_str());
                }
                int p = fix_index(pi, (int)positions.size());
                int n = (ni != 0) ? fix_index(ni, (int)normals.size()) : -1;
                if (p < 0 || p >= (int)positions.size()) continue;

                long long key = pack(p, n);
                auto it = emitted.find(key);
                uint32_t vidx;
                if (it != emitted.end()) {
                    vidx = it->second;
                } else {
                    MeshVertex mv{};
                    mv.pos = positions[p];
                    mv.normal = (n >= 0 && n < (int)normals.size()) ? normals[n]
                                                                    : glm::vec3(0.0f);
                    mv.color = {200, 200, 205, 255};
                    vidx = (uint32_t)mesh.verts.size();
                    mesh.verts.push_back(mv);
                    emitted.emplace(key, vidx);
                }
                face.push_back(vidx);
            }
            for (size_t k = 2; k < face.size(); ++k) {
                mesh.indices.push_back(face[0]);
                mesh.indices.push_back(face[k - 1]);
                mesh.indices.push_back(face[k]);
                tri_slot.push_back(slot);
            }
        }
    }

    if (mesh.verts.empty() || mesh.indices.empty()) {
        if (err) *err = "no triangles parsed from OBJ: " + path;
        mesh.verts.clear();
        mesh.indices.clear();
        return mesh;
    }
    // Only a file that assigns materials needs its libraries read.
    if (!slot_names.empty())
        resolve_obj_materials(path, mtllibs, slot_names, tri_slot, &mesh, note);
    finalize(mesh, !had_normals);
    return mesh;
}

// ----------------------------- STL -----------------------------------------

// STL is a bare triangle soup (no shared vertices, no colors). We keep it as a
// soup — three verts per facet with the FACET normal — so it flat-shades the
// way CAD parts should. Topology for editing is rebuilt later by welding
// (EditMesh), not here. Facet normals in files are often junk; we recompute
// from the winding and only fall back to the stored normal on degenerate tris.
constexpr glm::u8vec4 kStlColor{200, 200, 205, 255};

void push_facet(Mesh& mesh, const glm::vec3 v[3], glm::vec3 file_normal) {
    glm::vec3 n = glm::cross(v[1] - v[0], v[2] - v[0]);
    float len = glm::length(n);
    if (len > 1e-12f)
        n /= len;
    else if (glm::length(file_normal) > 1e-6f)
        n = glm::normalize(file_normal);
    else
        return; // fully degenerate: skip
    uint32_t base = (uint32_t)mesh.verts.size();
    for (int k = 0; k < 3; ++k)
        mesh.verts.push_back({v[k], n, kStlColor});
    mesh.indices.push_back(base);
    mesh.indices.push_back(base + 1);
    mesh.indices.push_back(base + 2);
}

Mesh load_stl_ascii(const std::string& path, std::string* err) {
    Mesh mesh;
    std::ifstream fs(path);
    if (!fs) {
        if (err) *err = "cannot open file: " + path;
        return mesh;
    }
    std::string tok;
    glm::vec3 fn(0.0f), v[3];
    int vi = 0;
    while (fs >> tok) {
        if (tok == "facet") {
            fs >> tok; // "normal"
            fs >> fn.x >> fn.y >> fn.z;
            vi = 0;
        } else if (tok == "vertex") {
            glm::vec3 p(0.0f);
            fs >> p.x >> p.y >> p.z;
            if (vi < 3) v[vi] = p;
            ++vi;
        } else if (tok == "endfacet") {
            if (vi == 3) push_facet(mesh, v, fn);
            vi = 0;
        }
    }
    if (mesh.empty()) {
        if (err) *err = "no facets parsed from ASCII STL: " + path;
        return mesh;
    }
    finalize(mesh, false);
    return mesh;
}

Mesh load_stl(const std::string& path, std::string* err) {
    std::ifstream fs(path, std::ios::binary | std::ios::ate);
    if (!fs) {
        if (err) *err = "cannot open file: " + path;
        return {};
    }
    const uint64_t fsize = (uint64_t)fs.tellg();
    fs.seekg(0);

    // Binary iff the header's facet count is consistent with the file size —
    // "solid" at byte 0 alone proves nothing (plenty of binary STLs start with it).
    if (fsize >= 84) {
        char header[80];
        uint32_t count = 0;
        fs.read(header, 80);
        fs.read(reinterpret_cast<char*>(&count), 4);
        if (fsize == 84ull + 50ull * count && count > 0) {
            Mesh mesh;
            mesh.verts.reserve((size_t)count * 3);
            mesh.indices.reserve((size_t)count * 3);
            std::vector<char> buf((size_t)count * 50);
            fs.read(buf.data(), (std::streamsize)buf.size());
            if (!fs) {
                if (err) *err = "truncated binary STL: " + path;
                return {};
            }
            for (uint32_t i = 0; i < count; ++i) {
                const char* rec = buf.data() + (size_t)i * 50;
                float f[12];
                std::memcpy(f, rec, 48);
                glm::vec3 fn{f[0], f[1], f[2]};
                glm::vec3 v[3] = {{f[3], f[4], f[5]}, {f[6], f[7], f[8]}, {f[9], f[10], f[11]}};
                push_facet(mesh, v, fn);
            }
            if (mesh.empty()) {
                if (err) *err = "no valid facets in binary STL: " + path;
                return mesh;
            }
            finalize(mesh, false);
            return mesh;
        }
    }
    return load_stl_ascii(path, err);
}

// ----------------------------- PLY -----------------------------------------

Mesh load_ply_mesh(const std::string& path, std::string* err, std::string* note) {
    std::ifstream fs(path, std::ios::binary);
    if (!fs) {
        if (err) *err = "cannot open file: " + path;
        return {};
    }
    return load_mesh_ply(fs, err, note);
}

} // namespace

Mesh load_mesh_ply(std::istream& is, std::string* err, std::string* note) {
    Mesh mesh;
    try {
        PlyFile file;
        file.parse_header(is);

        std::shared_ptr<PlyData> vtx, nrm, col, faces, fcol;
        vtx = file.request_properties_from_element("vertex", {"x", "y", "z"});
        try {
            nrm = file.request_properties_from_element("vertex", {"nx", "ny", "nz"});
        } catch (...) {
            nrm = nullptr;
        }
        try {
            col = file.request_properties_from_element("vertex", {"red", "green", "blue"});
        } catch (...) {
            try {
                col = file.request_properties_from_element("vertex", {"r", "g", "b"});
            } catch (...) {
                col = nullptr;
            }
        }
        // Face colours (one per face), when the file has them.
        try {
            fcol = file.request_properties_from_element("face", {"red", "green", "blue"});
        } catch (...) {
            try {
                fcol = file.request_properties_from_element("face", {"r", "g", "b"});
            } catch (...) {
                fcol = nullptr;
            }
        }
        // Triangle faces. list_size_hint=3 asks tinyply for exactly-3 lists; if the
        // mesh has variable/quad faces this throws and we re-request with hint 0.
        bool tri_hint = true;
        try {
            faces = file.request_properties_from_element("face", {"vertex_indices"}, 3);
        } catch (...) {
            try {
                faces = file.request_properties_from_element("face", {"vertex_indices"}, 0);
                tri_hint = false;
            } catch (...) {
                try {
                    faces = file.request_properties_from_element("face", {"vertex_index"}, 0);
                    tri_hint = false;
                } catch (...) {
                    faces = nullptr;
                }
            }
        }

        file.read(is);

        const size_t n = vtx ? vtx->count : 0;
        if (n == 0) {
            if (err) *err = "no vertices in PLY";
            return mesh;
        }
        if (!faces || faces->count == 0) {
            if (err) *err = "no faces in PLY (not a mesh)";
            return mesh;
        }
        mesh.verts.resize(n);

        // --- positions ---
        const uint8_t* pbuf = vtx->buffer.get();
        if (vtx->t == Type::FLOAT32) {
            const float* f = reinterpret_cast<const float*>(pbuf);
            for (size_t i = 0; i < n; ++i)
                mesh.verts[i].pos = {f[3 * i], f[3 * i + 1], f[3 * i + 2]};
        } else if (vtx->t == Type::FLOAT64) {
            const double* d = reinterpret_cast<const double*>(pbuf);
            for (size_t i = 0; i < n; ++i)
                mesh.verts[i].pos = {(float)d[3 * i], (float)d[3 * i + 1], (float)d[3 * i + 2]};
        } else {
            if (err) *err = "unsupported position type (need float or double)";
            mesh.verts.clear();
            return mesh;
        }

        // --- normals (optional) ---
        bool had_normals = false;
        if (nrm && nrm->count == n) {
            if (nrm->t == Type::FLOAT32) {
                const float* f = reinterpret_cast<const float*>(nrm->buffer.get());
                for (size_t i = 0; i < n; ++i)
                    mesh.verts[i].normal = {f[3 * i], f[3 * i + 1], f[3 * i + 2]};
                had_normals = true;
            } else if (nrm->t == Type::FLOAT64) {
                const double* d = reinterpret_cast<const double*>(nrm->buffer.get());
                for (size_t i = 0; i < n; ++i)
                    mesh.verts[i].normal = {(float)d[3 * i], (float)d[3 * i + 1],
                                            (float)d[3 * i + 2]};
                had_normals = true;
            }
        }

        // --- colors (optional) ---
        bool vertex_colors = false;
        if (col && col->count == n) {
            if (col->t == Type::UINT8 || col->t == Type::INT8) {
                const uint8_t* c = col->buffer.get();
                for (size_t i = 0; i < n; ++i)
                    mesh.verts[i].color = {c[3 * i], c[3 * i + 1], c[3 * i + 2], 255};
                vertex_colors = true;
            } else if (col->t == Type::FLOAT32) {
                const float* c = reinterpret_cast<const float*>(col->buffer.get());
                auto to8 = [](float v) {
                    return (uint8_t)std::lround(std::clamp(v * 255.0f, 0.0f, 255.0f));
                };
                for (size_t i = 0; i < n; ++i)
                    mesh.verts[i].color = {to8(c[3 * i]), to8(c[3 * i + 1]), to8(c[3 * i + 2]), 255};
                vertex_colors = true;
            } else {
                for (auto& v : mesh.verts) v.color = {200, 200, 205, 255};
            }
        } else {
            for (auto& v : mesh.verts) v.color = {200, 200, 205, 255};
        }
        // Face colours as 8-bit sRGB (uchar, or float 0..1).
        std::vector<glm::u8vec3> face_rgb;
        if (fcol && faces && fcol->count == faces->count) {
            face_rgb.resize(fcol->count);
            if (fcol->t == Type::UINT8 || fcol->t == Type::INT8) {
                const uint8_t* c = fcol->buffer.get();
                for (size_t i = 0; i < fcol->count; ++i) face_rgb[i] = {c[3 * i], c[3 * i + 1], c[3 * i + 2]};
            } else if (fcol->t == Type::FLOAT32) {
                const float* c = reinterpret_cast<const float*>(fcol->buffer.get());
                for (size_t i = 0; i < fcol->count; ++i)
                    for (int k = 0; k < 3; ++k)
                        face_rgb[i][k] = (uint8_t)std::lround(std::clamp(c[3 * i + (size_t)k] * 255.0f, 0.0f, 255.0f));
            } else {
                face_rgb.clear();
            }
        }

        // --- faces -> triangle index list ---
        auto read_index = [&](const uint8_t* base, Type t, size_t i) -> uint32_t {
            switch (t) {
                case Type::UINT32:
                case Type::INT32: return reinterpret_cast<const uint32_t*>(base)[i];
                case Type::UINT16:
                case Type::INT16: return reinterpret_cast<const uint16_t*>(base)[i];
                case Type::UINT8:
                case Type::INT8: return reinterpret_cast<const uint8_t*>(base)[i];
                default: return 0;
            }
        };
        const uint8_t* fbuf = faces->buffer.get();
        if (tri_hint) {
            // Exactly 3 indices per face, tightly packed: count*3 indices total.
            const size_t total = faces->count * 3;
            mesh.indices.reserve(total);
            for (size_t i = 0; i < total; ++i)
                mesh.indices.push_back(read_index(fbuf, faces->t, i));
        } else {
            // Variable-length lists flattened by tinyply (hint 0): we don't have the
            // per-face counts here, so assume a triangulated mesh (the common case)
            // and treat the flat buffer as consecutive triangles.
            const size_t total = faces->buffer.size_bytes() /
                                 ((faces->t == Type::UINT8 || faces->t == Type::INT8) ? 1
                                  : (faces->t == Type::UINT16 || faces->t == Type::INT16)
                                      ? 2
                                      : 4);
            const size_t tris = total / 3;
            mesh.indices.reserve(tris * 3);
            for (size_t i = 0; i < tris * 3; ++i)
                mesh.indices.push_back(read_index(fbuf, faces->t, i));
        }

        // Vertex or face colours become imported materials: each triangle's
        // colour (its face's, else the mean of its corners in linear light)
        // binned by the palette, at most 237 materials merged by colour.
        const size_t ntri = mesh.indices.size() / 3;
        const bool per_face = !face_rgb.empty() && face_rgb.size() == ntri;
        if (per_face || vertex_colors) {
            ColorPalette palette;
            std::vector<uint32_t> bin(ntri, 0);
            for (size_t t = 0; t < ntri; ++t) {
                glm::vec3 c(0.0f);
                if (per_face) {
                    for (int k = 0; k < 3; ++k) c[k] = srgb8_to_linear(face_rgb[t][k]);
                } else {
                    for (int k = 0; k < 3; ++k) {
                        const uint32_t v = mesh.indices[3 * t + (size_t)k];
                        if (v >= n) continue;
                        const glm::u8vec4& vc = mesh.verts[v].color;
                        c += glm::vec3(srgb8_to_linear(vc.r), srgb8_to_linear(vc.g), srgb8_to_linear(vc.b)) / 3.0f;
                    }
                }
                bin[t] = palette.add(c);
            }
            int folded = 0;
            const std::vector<uint8_t> ids = palette.resolve(mesh.materials, &folded);
            mesh.tri_material.resize(ntri);
            for (size_t t = 0; t < ntri; ++t) mesh.tri_material[t] = ids[bin[t]];
            if (note && folded > 0) *note = std::to_string(folded) + " MATERIALS PAST 237 MERGED BY COLOR";
        }

        finalize(mesh, !had_normals);
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        mesh.verts.clear();
        mesh.indices.clear();
    }
    return mesh;
}

Mesh load_mesh(const std::string& path, std::string* err, std::string* note) {
    if (note) note->clear();
    std::string lower = to_lower(path);
    auto has_ext = [&](const char* e) {
        size_t n = std::strlen(e);
        return lower.size() >= n && lower.compare(lower.size() - n, n, e) == 0;
    };
    if (has_ext(".off")) return load_off(path, err);
    if (has_ext(".glb") || has_ext(".gltf")) {
        // glTF through its scene importer; the soup keeps its materials (the
        // node structure is load_rich's).
        ImportSoup soup;
        try {
            if (!load_gltf(path, &soup, err)) return {};
        } catch (const std::exception& e) {
            if (err) *err = e.what();
            return {};
        }
        if (note) *note = soup.note.text();
        return std::move(soup.mesh);
    }
    if (has_ext(".obj")) return load_obj(path, err, note);
    if (has_ext(".stl")) return load_stl(path, err);
    return load_ply_mesh(path, err, note);
}

bool file_is_mesh(const std::string& path) {
    std::string lower = to_lower(path);
    if (lower.ends_with(".off") || lower.ends_with(".glb") || lower.ends_with(".gltf")) return true;
    if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".obj") == 0) return true;
    if (lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".stl") == 0) return true;
    if (!(lower.size() >= 4 && lower.compare(lower.size() - 4, 4, ".ply") == 0)) return false;

    // PLY: a mesh iff the header declares a "face" element. Read just the header.
    std::ifstream fs(path, std::ios::binary);
    if (!fs) return false;
    std::string line;
    bool in_header = false;
    while (std::getline(fs, line)) {
        // Strip a trailing CR (Windows-authored PLYs).
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("ply", 0) == 0) in_header = true;
        if (!in_header) continue;
        if (line.rfind("element face", 0) == 0) return true;
        if (line.rfind("end_header", 0) == 0) break;
    }
    return false;
}

} // namespace photon
