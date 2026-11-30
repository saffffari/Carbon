#include "mesh_import.hpp"

#include <stb_image.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <numeric>
#include <thread>

namespace photon {

namespace fs = std::filesystem;

glm::dmat4 to_carbon_frame(double mm_per_unit, UpAxis up) {
    glm::dmat4 axes(1.0);
    if (up == UpAxis::Y) {
        // (x, y, z) -> (x, -z, y): columns are the images of the source axes.
        axes[0] = glm::dvec4(1, 0, 0, 0);
        axes[1] = glm::dvec4(0, 0, 1, 0);
        axes[2] = glm::dvec4(0, -1, 0, 0);
    } else if (up == UpAxis::X) {
        // (x, y, z) -> (-y, -z, x)
        axes[0] = glm::dvec4(0, 0, 1, 0);
        axes[1] = glm::dvec4(-1, 0, 0, 0);
        axes[2] = glm::dvec4(0, -1, 0, 0);
    }
    glm::dmat4 scale(mm_per_unit);
    scale[3][3] = 1.0;
    return axes * scale;
}

double mm_per_unit_named(std::string_view name) {
    std::string n;
    for (char c : name)
        if (!std::isspace((unsigned char)c)) n.push_back((char)std::tolower((unsigned char)c));
    struct Unit {
        const char* name;
        double mm;
    };
    static const Unit units[] = {
        {"micron", 1e-3},      {"micrometer", 1e-3}, {"micrometre", 1e-3}, {"um", 1e-3},
        {"millimeter", 1.0},   {"millimetre", 1.0},  {"millimeters", 1.0}, {"millimetres", 1.0},
        {"mm", 1.0},           {"centimeter", 10.0}, {"centimetre", 10.0}, {"centimeters", 10.0},
        {"centimetres", 10.0}, {"cm", 10.0},         {"decimeter", 100.0}, {"decimetre", 100.0},
        {"dm", 100.0},         {"meter", 1000.0},    {"metre", 1000.0},    {"meters", 1000.0},
        {"metres", 1000.0},    {"m", 1000.0},        {"kilometer", 1e6},   {"kilometre", 1e6},
        {"km", 1e6},           {"inch", 25.4},       {"inches", 25.4},     {"in", 25.4},
        {"foot", 304.8},       {"feet", 304.8},      {"ft", 304.8},        {"yard", 914.4},
        {"yards", 914.4},      {"yd", 914.4},        {"mile", 1609344.0},  {"miles", 1609344.0},
        {"mil", 0.0254},       {"thou", 0.0254},
    };
    for (const Unit& u : units)
        if (n == u.name) return u.mm;
    return 0.0;
}

// ----------------------------- note -----------------------------------------

void ImportNote::fact(const std::string& f) {
    if (std::find(facts.begin(), facts.end(), f) == facts.end()) facts.push_back(f);
}

std::string ImportNote::text() const {
    std::string note;
    auto add = [&](const std::string& part) { note += (note.empty() ? "" : " \xC2\xB7 ") + part; };
    if (!missing_textures.empty())
        add("TEXTURE NOT READ: " + missing_textures.front() +
            (missing_textures.size() > 1 ? " +" + std::to_string(missing_textures.size() - 1)
                                         : std::string()));
    if (flattened == 1) add("TEXTURE SHOWN AS ITS AVERAGE COLOR");
    else if (flattened > 1) add(std::to_string(flattened) + " TEXTURES SHOWN AS AVERAGE COLOR");
    if (folded > 0) add(std::to_string(folded) + " MATERIALS PAST 237 MERGED BY COLOR");
    for (const std::string& f : facts) add(f);
    return note;
}

// ----------------------------- textures -------------------------------------

namespace {

TextureMean mean_of_pixels(const stbi_uc* px, int w, int h) {
    static const std::array<float, 256> lut = [] {
        std::array<float, 256> t{};
        for (int i = 0; i < 256; ++i) t[(size_t)i] = srgb8_to_linear((uint8_t)i);
        return t;
    }();
    // A <= 1024 x 1024 sample grid: the decode dominates, the sum need not.
    const int sx = std::max(1, w / 1024), sy = std::max(1, h / 1024);
    double weighted[3] = {0.0, 0.0, 0.0}, plain[3] = {0.0, 0.0, 0.0}, raw[3] = {0.0, 0.0, 0.0};
    double wsum = 0.0;
    uint64_t count = 0;
    for (int y = 0; y < h; y += sy)
        for (int x = 0; x < w; x += sx) {
            const stbi_uc* p = px + 4 * ((size_t)y * (size_t)w + (size_t)x);
            const double a = p[3] / 255.0;
            for (int k = 0; k < 3; ++k) {
                weighted[k] += lut[p[k]] * a;
                plain[k] += lut[p[k]];
                raw[k] += p[k] / 255.0;
            }
            wsum += a;
            ++count;
        }
    TextureMean out;
    if (count == 0) return out;
    out.ok = true;
    for (int k = 0; k < 3; ++k) {
        // Alpha-weighted so a cut-out's matte does not tint the colour.
        out.color[k] = (float)(wsum > 1e-6 ? weighted[k] / wsum : plain[k] / (double)count);
        out.data[k] = (float)(raw[k] / (double)count);
    }
    out.alpha = (float)(wsum / (double)count);
    return out;
}

constexpr uint64_t kMaxPixels = 1ull << 26; // 8192 x 8192

} // namespace

TextureMean texture_mean_file(const std::string& path) {
    int w = 0, h = 0, comp = 0;
    if (!stbi_info(path.c_str(), &w, &h, &comp)) return {};
    if (w <= 0 || h <= 0 || (uint64_t)w * (uint64_t)h > kMaxPixels) return {};
    stbi_uc* px = stbi_load(path.c_str(), &w, &h, &comp, 4);
    if (!px) return {};
    TextureMean m = mean_of_pixels(px, w, h);
    stbi_image_free(px);
    return m;
}

TextureMean texture_mean_memory(const void* bytes, size_t size) {
    if (!bytes || size == 0 || size > (size_t)std::numeric_limits<int>::max()) return {};
    const auto* b = static_cast<const stbi_uc*>(bytes);
    int w = 0, h = 0, comp = 0;
    if (!stbi_info_from_memory(b, (int)size, &w, &h, &comp)) return {};
    if (w <= 0 || h <= 0 || (uint64_t)w * (uint64_t)h > kMaxPixels) return {};
    stbi_uc* px = stbi_load_from_memory(b, (int)size, &w, &h, &comp, 4);
    if (!px) return {};
    TextureMean m = mean_of_pixels(px, w, h);
    stbi_image_free(px);
    return m;
}

std::vector<TextureMean> texture_means(const std::vector<TextureSource>& sources) {
    std::vector<TextureMean> out(sources.size());
    std::atomic<size_t> next{0};
    auto work = [&] {
        for (size_t i; (i = next.fetch_add(1)) < sources.size();) {
            const TextureSource& s = sources[i];
            out[i] = s.bytes.empty() ? texture_mean_file(s.path)
                                     : texture_mean_memory(s.bytes.data(), s.bytes.size());
        }
    };
    const size_t workers =
        std::min<size_t>(sources.size(), std::clamp(std::thread::hardware_concurrency(), 1u, 4u));
    std::vector<std::thread> pool;
    for (size_t w = 1; w < workers; ++w) pool.emplace_back(work);
    work();
    for (std::thread& t : pool) t.join();
    return out;
}

std::string resolve_asset(const std::string& dir, std::string name) {
    // file:// URLs and percent escapes ("my%20wood.png").
    if (name.rfind("file://", 0) == 0) {
        name = name.substr(7);
        // file:///C:/x -> C:/x (the Windows drive is tried as written, then
        // its bare file name beside the model).
        if (name.size() > 3 && name[0] == '/' && std::isalpha((unsigned char)name[1]) && name[2] == ':')
            name = name.substr(1);
    }
    std::string decoded;
    decoded.reserve(name.size());
    for (size_t i = 0; i < name.size(); ++i) {
        if (name[i] == '%' && i + 2 < name.size() && std::isxdigit((unsigned char)name[i + 1]) &&
            std::isxdigit((unsigned char)name[i + 2])) {
            decoded.push_back((char)std::stoi(name.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            decoded.push_back(name[i]);
        }
    }
    std::replace(decoded.begin(), decoded.end(), '\\', '/');
    const fs::path p(decoded);
    std::vector<fs::path> candidates{p.is_absolute() ? p : fs::path(dir) / p};
    if (p.has_filename()) candidates.push_back(fs::path(dir) / p.filename());
    std::error_code ec;
    for (const fs::path& c : candidates)
        if (fs::is_regular_file(c, ec)) return c.string();
    return candidates.front().string();
}

// ----------------------------- colour palette --------------------------------

namespace {
uint8_t linear_to_srgb8(float c) {
    return (uint8_t)std::lround(material_linear_to_srgb(c) * 255.0f);
}
} // namespace

ColorPalette::ColorPalette() : grid_(64 * 64 * 64), slot_(64 * 64 * 64, ~0u) {}

uint32_t ColorPalette::add(const glm::vec3& linear) {
    const uint32_t r = linear_to_srgb8(linear.x) >> 2, g = linear_to_srgb8(linear.y) >> 2,
                   b = linear_to_srgb8(linear.z) >> 2;
    const uint32_t cell = (r << 12) | (g << 6) | b;
    Bin& bin = grid_[cell];
    bin.r += linear.x;
    bin.g += linear.y;
    bin.b += linear.z;
    ++bin.n;
    if (slot_[cell] == ~0u) {
        slot_[cell] = (uint32_t)used_.size();
        used_.push_back(cell);
    }
    return slot_[cell];
}

std::vector<uint8_t> ColorPalette::resolve(std::vector<ImportedMaterial>& table, int* folded) const {
    const size_t n = used_.size();
    std::vector<uint8_t> id(n, 0);
    if (n == 0) return id;
    // Mean colour of every bin (linear) and its weight.
    std::vector<glm::dvec3> mean(n);
    std::vector<double> weight(n);
    for (size_t i = 0; i < n; ++i) {
        const Bin& b = grid_[used_[i]];
        mean[i] = glm::dvec3(b.r, b.g, b.b) / (double)b.n;
        weight[i] = (double)b.n;
    }
    auto material_of = [&](const glm::dvec3& c) {
        ImportedMaterial m;
        m.albedo = glm::clamp(glm::vec3(c), 0.0f, 1.0f);
        char hex[16];
        std::snprintf(hex, sizeof hex, "#%02X%02X%02X", linear_to_srgb8(m.albedo.x),
                      linear_to_srgb8(m.albedo.y), linear_to_srgb8(m.albedo.z));
        m.name = std::string("COLOR ") + hex;
        return m;
    };
    const size_t room = (size_t)std::max(0, kImportedMaterialMax - (int)table.size());
    if (n <= room || room == 0) {
        // Room for every colour (or none at all: each folds into the nearest).
        int count = 0;
        for (size_t i = 0; i < n; ++i) {
            bool f = false;
            id[i] = intern_imported_material(table, material_of(mean[i]), &f);
            if (f) ++count;
        }
        if (folded) *folded += count;
        return id;
    }
    // Median cut in sRGB space (closer to perceptual than linear): split the
    // box with the widest channel at its weighted median until the table is
    // full.
    std::vector<glm::dvec3> srgb(n);
    for (size_t i = 0; i < n; ++i)
        for (int k = 0; k < 3; ++k) srgb[i][k] = material_linear_to_srgb((float)mean[i][k]);
    std::vector<uint32_t> order(n);
    std::iota(order.begin(), order.end(), 0u);
    struct Box {
        size_t begin, end;
    };
    auto extent = [&](const Box& b, int* axis) {
        glm::dvec3 lo(1e9), hi(-1e9);
        for (size_t i = b.begin; i < b.end; ++i) {
            lo = glm::min(lo, srgb[order[i]]);
            hi = glm::max(hi, srgb[order[i]]);
        }
        const glm::dvec3 d = hi - lo;
        *axis = d.x >= d.y && d.x >= d.z ? 0 : d.y >= d.z ? 1 : 2;
        return d[*axis];
    };
    std::vector<Box> boxes{{0, n}};
    while (boxes.size() < room) {
        size_t best = boxes.size();
        double best_score = 0.0;
        int best_axis = 0;
        for (size_t i = 0; i < boxes.size(); ++i) {
            if (boxes[i].end - boxes[i].begin < 2) continue;
            int axis = 0;
            const double e = extent(boxes[i], &axis);
            if (e > best_score) {
                best_score = e;
                best = i;
                best_axis = axis;
            }
        }
        if (best == boxes.size()) break; // every box is a single colour
        Box b = boxes[best];
        std::sort(order.begin() + (long)b.begin, order.begin() + (long)b.end,
                  [&](uint32_t x, uint32_t y) { return srgb[x][best_axis] < srgb[y][best_axis]; });
        double total = 0.0;
        for (size_t i = b.begin; i < b.end; ++i) total += weight[order[i]];
        double acc = 0.0;
        size_t cut = b.begin + 1;
        for (size_t i = b.begin; i + 1 < b.end; ++i) {
            acc += weight[order[i]];
            cut = i + 1;
            if (acc >= 0.5 * total) break;
        }
        boxes[best] = {b.begin, cut};
        boxes.push_back({cut, b.end});
    }
    for (const Box& b : boxes) {
        glm::dvec3 sum(0.0);
        double w = 0.0;
        for (size_t i = b.begin; i < b.end; ++i) {
            sum += mean[order[i]] * weight[order[i]];
            w += weight[order[i]];
        }
        const uint8_t mat = intern_imported_material(table, material_of(sum / std::max(w, 1e-30)));
        for (size_t i = b.begin; i < b.end; ++i) id[order[i]] = mat;
    }
    if (folded) *folded += (int)(n - boxes.size());
    return id;
}

// ----------------------------- soup ------------------------------------------

uint8_t SoupBuilder::material(const ImportedMaterial& m) {
    bool folded = false;
    const uint8_t id = intern_imported_material(soup_.mesh.materials, m, &folded);
    if (folded) ++soup_.note.folded;
    return id;
}

bool SoupBuilder::begin_tris(size_t ntris, std::string* err) {
    if (triangles() + ntris > kImportTriangleLimit) {
        if (err) *err = "More than 20 million triangles; split the file";
        return false;
    }
    if (!open_) {
        open_ = true;
        ++soup_.objects;
    }
    return true;
}

bool SoupBuilder::push_vertex(const glm::dvec3& p, std::string* err) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
        std::abs(p.x) > 3e38 || std::abs(p.y) > 3e38 || std::abs(p.z) > 3e38) {
        if (err) *err = "Non-finite vertex";
        return false;
    }
    if (soup_.mesh.verts.size() >= std::numeric_limits<uint32_t>::max()) {
        if (err) *err = "Vertex count exceeds 32-bit indices";
        return false;
    }
    soup_.mesh.verts.push_back({glm::vec3(p), glm::vec3(0.0f), {200, 200, 205, 255}});
    return true;
}

ImportSoup SoupBuilder::finish() {
    Mesh& m = soup_.mesh;
    if (!any_material_) {
        m.tri_material.clear();
        m.materials.clear();
    }
    m.bmin = glm::vec3(std::numeric_limits<float>::max());
    m.bmax = glm::vec3(std::numeric_limits<float>::lowest());
    for (const MeshVertex& v : m.verts) {
        m.bmin = glm::min(m.bmin, v.pos);
        m.bmax = glm::max(m.bmax, v.pos);
    }
    if (m.verts.empty()) m.bmin = m.bmax = glm::vec3(0.0f);
    // Area-weighted vertex normals, scaled to the extent so large finite
    // coordinates cannot overflow the cross products.
    const glm::dvec3 extent = glm::dvec3(m.bmax) - glm::dvec3(m.bmin);
    const double s = std::max({extent.x, extent.y, extent.z, 1e-30});
    for (size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const uint32_t a = m.indices[i], b = m.indices[i + 1], c = m.indices[i + 2];
        const glm::dvec3 pa(m.verts[a].pos), pb(m.verts[b].pos), pc(m.verts[c].pos);
        const glm::vec3 n = glm::vec3(glm::cross((pb - pa) / s, (pc - pa) / s));
        m.verts[a].normal += n;
        m.verts[b].normal += n;
        m.verts[c].normal += n;
    }
    for (MeshVertex& v : m.verts) {
        const float len = glm::length(v.normal);
        v.normal = len > 1e-20f ? v.normal / len : glm::vec3(0.0f, 0.0f, 1.0f);
    }
    return std::move(soup_);
}

} // namespace photon
