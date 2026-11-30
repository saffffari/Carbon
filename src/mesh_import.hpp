#pragma once
// Shared machinery of the scene importers (glTF, COLLADA, USD, 3MF, FBX, 3DM
// and PLY colours): a triangle soup in Carbon's frame (millimetres, +Z up)
// with one object id and one material id per triangle, the file's materials
// as read-only ImportedMaterial facts (materials.hpp), texture means, a
// colour palette for per-vertex / per-face colours, and the load note.
//
// Everything here is a tessellation: mesh imports are never exact geometry.
#include "mesh.hpp"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace photon {

// The source file's up axis.
enum class UpAxis : uint8_t { X, Y, Z };

// Source coordinates (`mm_per_unit` millimetres per unit, `up` axis up) to
// Carbon's millimetres with +Z up. Y up: (x, y, z) -> (x, -z, y), the glTF /
// Blender convention; X up (COLLADA): (x, y, z) -> (-y, -z, x).
glm::dmat4 to_carbon_frame(double mm_per_unit, UpAxis up);

// Millimetres per unit for a length unit's name as files write it
// ("millimeter", "inch", "cm", "metre", ...); 0 when the name is unknown.
double mm_per_unit_named(std::string_view name);

// Imports refuse sources past this many triangles rather than exhausting
// memory (the exchange limit of the mesh editor is the same order).
inline constexpr size_t kImportTriangleLimit = 20000000;

// What a successful load could not honour or simplified. Never a failure:
// the parts fall back and the hint says so.
struct ImportNote {
    std::vector<std::string> missing_textures; // as the file names them
    int flattened = 0;                         // textures shown as their mean colour
    int folded = 0;                            // materials past 237 merged by colour
    std::vector<std::string> facts;            // other remarks, worded for the hint
    void fact(const std::string& f);           // added once
    std::string text() const;                  // " · "-joined, empty when nothing to say
};

// ---------------------------------------------------------------------------
// Textures. The renderer carries no UVs, so a map is flattened to its mean.
struct TextureMean {
    bool ok = false;
    glm::vec3 color{0.0f}; // LINEAR rgb: sRGB-decoded, alpha-weighted (colour maps)
    glm::vec3 data{0.0f};  // raw channels / 255, unweighted (data maps: metallic-roughness)
    float alpha = 1.0f;    // mean alpha
};
// Images over 8192 x 8192 pixels are refused rather than decoded.
TextureMean texture_mean_file(const std::string& path);
TextureMean texture_mean_memory(const void* bytes, size_t size);

// A texture to decode: bytes when non-empty, else the file at `path`.
struct TextureSource {
    std::string path;
    std::vector<uint8_t> bytes;
};
// Decoding dominates opening a textured file: decode many, a few at a time.
std::vector<TextureMean> texture_means(const std::vector<TextureSource>& sources);

// A file a model names, beside `dir` unless absolute. Paths written on
// another machine are common (C:\models\wood.png, file:///..., %20): the
// separators and escapes are normalised and the bare file name beside `dir`
// is tried last. Returns the first candidate that exists, else the first.
std::string resolve_asset(const std::string& dir, std::string name);

// sRGB 8-bit to linear.
inline float srgb8_to_linear(uint8_t c) {
    const float v = (float)c / 255.0f;
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

// ---------------------------------------------------------------------------
// Per-triangle colours (vertex or face colours) to imported materials.
// Identical colours share one material; colours that nearly match (within
// 1/64 per channel) share a bin whose material is their mean. Past the room
// left in the table the bins are reduced by median cut, and the note's
// "MATERIALS PAST 237 MERGED BY COLOR" counts what merged.
class ColorPalette {
public:
    ColorPalette();
    // One triangle's colour (LINEAR rgb, 0..1). Returns its bin; resolve()
    // maps bins to material ids.
    uint32_t add(const glm::vec3& linear);
    // Builds the materials into `table` (named "COLOR #RRGGBB") and returns
    // bin -> material id. *folded counts colours merged past the cap.
    std::vector<uint8_t> resolve(std::vector<ImportedMaterial>& table, int* folded) const;
    size_t bins() const { return used_.size(); }

private:
    struct Bin {
        double r = 0, g = 0, b = 0;
        uint64_t n = 0;
    };
    std::vector<Bin> grid_;           // 64^3 bins, indexed by 6-bit sRGB per channel
    std::vector<uint32_t> used_;      // grid indices in first-use order
    std::vector<uint32_t> slot_;      // grid index -> position in used_ (or ~0)
};

// ---------------------------------------------------------------------------
// The soup a scene importer fills.
struct ImportSoup {
    Mesh mesh;                        // bounds and normals set; materials + tri_material
                                      // when any triangle wears a material
    std::vector<uint32_t> tri_object; // object id per triangle (a node instance)
    uint32_t objects = 0;
    ImportNote note;
};

class SoupBuilder {
public:
    // Intern a file material (equal ones are shared); a full table folds the
    // material into the nearest colour and counts it in the note.
    uint8_t material(const ImportedMaterial& m);
    std::vector<ImportedMaterial>& table() { return soup_.mesh.materials; }
    ImportNote& note() { return soup_.note; }

    // Start an object (a node instance with geometry); later triangles belong
    // to it. An object that receives no triangle takes no id.
    void begin_object() { open_ = false; }

    // Append an indexed triangle list. `pos(i)` gives vertex i (glm::dvec3)
    // in source units; `xf` takes it to Carbon. `tri_mat` (one id per
    // triangle, may be null) or `mat` names the material. Winding flips under
    // a mirroring transform. Returns false and sets *err on a non-finite
    // vertex, an index outside the vertices or the triangle limit.
    template <class Pos>
    bool add(const glm::dmat4& xf, size_t nverts, Pos&& pos, const uint32_t* idx, size_t ntris,
             const uint8_t* tri_mat, uint8_t mat, std::string* err);

    // Bounds and area-weighted normals; the builder is spent afterwards.
    ImportSoup finish();
    size_t triangles() const { return soup_.mesh.indices.size() / 3; }

private:
    bool begin_tris(size_t ntris, std::string* err);
    bool push_vertex(const glm::dvec3& p, std::string* err);
    ImportSoup soup_;
    bool open_ = false;
    bool any_material_ = false;
};

// ---------------------------------------------------------------------------
// The scene formats. Each fills an ImportSoup (one object per node instance
// or build item, the file's materials) or returns false with *err set.
//   glTF 2.0 (.gltf, .glb) - metres, +Y up              import_gltf.cpp
//   COLLADA (.dae)        - <unit meter>, <up_axis>      import_collada.cpp
//   3MF (.3mf)            - the model's unit attribute   import_3mf.cpp
//   USD (.usd .usda .usdc .usdz) - metersPerUnit, upAxis import_usd.cpp
bool load_gltf(const std::string& path, ImportSoup* out, std::string* err);
bool load_collada(const std::string& path, ImportSoup* out, std::string* err);
bool load_3mf(const std::string& path, ImportSoup* out, std::string* err);
bool load_usd(const std::string& path, ImportSoup* out, std::string* err);
bool usd_supported(); // false in a build without tinyusdz

// True for the extensions above; load_scene dispatches on them.
bool file_is_scene(const std::string& path);
bool load_scene(const std::string& path, ImportSoup* out, std::string* err);

template <class Pos>
bool SoupBuilder::add(const glm::dmat4& xf, size_t nverts, Pos&& pos, const uint32_t* idx,
                      size_t ntris, const uint8_t* tri_mat, uint8_t mat, std::string* err) {
    if (ntris == 0 || nverts == 0) return true;
    if (!begin_tris(ntris, err)) return false;
    Mesh& m = soup_.mesh;
    const size_t base = m.verts.size();
    m.verts.reserve(base + nverts);
    for (size_t i = 0; i < nverts; ++i) {
        const glm::dvec3 p = glm::dvec3(xf * glm::dvec4(glm::dvec3(pos(i)), 1.0));
        if (!push_vertex(p, err)) return false;
    }
    const bool flip = glm::determinant(glm::dmat3(xf)) < 0.0;
    m.indices.reserve(m.indices.size() + ntris * 3);
    m.tri_material.reserve(m.tri_material.size() + ntris);
    soup_.tri_object.reserve(soup_.tri_object.size() + ntris);
    const uint32_t object = soup_.objects - 1;
    for (size_t t = 0; t < ntris; ++t) {
        uint32_t a = idx[3 * t], b = idx[3 * t + 1], c = idx[3 * t + 2];
        if (a >= nverts || b >= nverts || c >= nverts) {
            if (err) *err = "Triangle index outside the vertices";
            return false;
        }
        if (flip) std::swap(b, c);
        m.indices.push_back((uint32_t)(base + a));
        m.indices.push_back((uint32_t)(base + b));
        m.indices.push_back((uint32_t)(base + c));
        const uint8_t id = tri_mat ? tri_mat[t] : mat;
        any_material_ = any_material_ || id != 0;
        m.tri_material.push_back(id);
        soup_.tri_object.push_back(object);
    }
    return true;
}

} // namespace photon
