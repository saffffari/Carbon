// USD import (.usd, .usda, .usdc, .usdz) through tinyusdz and its Tydra
// render-scene converter: meshes (triangulated) under their xform
// hierarchy, GeomSubset material binds, UsdPreviewSurface materials
// (diffuseColor, metallic, roughness, emissiveColor, opacity; a texture's
// mean in place of its value), and the displayColor primvar where no
// material is bound. Sublayers, references, payloads, inherits and variants
// are composed for loose files; a .usdz package reads its own assets.
// metersPerUnit (unauthored: 0.01, the USD fallback) and upAxis (Y or Z)
// convert to Carbon's millimetres with +Z up.
#include "mesh_import.hpp"

#ifdef CARBON_HAS_TINYUSDZ

#include "composition.hh"
#include "io-util.hh"
#include "tinyusdz.hh"
#include "tydra/render-data.hh"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace photon {

namespace {

namespace tu = tinyusdz;
namespace ty = tinyusdz::tydra;

glm::dmat4 to_glm(const tu::value::matrix4d& m) {
    // USD matrices are row-major acting on row vectors: the same storage is
    // glm's column-major acting on column vectors.
    glm::dmat4 g(1.0);
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) g[c][r] = m.m[c][r];
    return g;
}

// Compose sublayers, references, payloads, inherits and variants of a loose
// USD file into a stage. *composed is false (and the stage untouched) when
// the file has no composition arcs; false is returned when tinyusdz cannot
// compose them.
bool composed_stage(const std::string& path, tu::Stage* stage, bool* composed, std::string* warn,
                    std::string* err) {
    *composed = false;
    tu::Layer layer;
    if (!tu::LoadLayerFromFile(path, &layer, warn, err)) return false;
    const bool sublayers = !tu::ExtractSublayerAssetPaths(layer).empty();
    if (!sublayers && !layer.check_unresolved_references() && !layer.check_unresolved_payload() &&
        !layer.check_unresolved_inherits() && !layer.check_unresolved_variant())
        return true;
    const std::string dir = std::filesystem::path(path).parent_path().string();
    tu::AssetResolutionResolver resolver;
    resolver.set_current_working_path(dir);
    resolver.set_search_paths({dir});
    if (sublayers) {
        tu::Layer out;
        if (!tu::CompositeSublayers(resolver, layer, &out, warn, err)) return false;
        layer = std::move(out);
    }
    for (int i = 0; i < 16; ++i) {
        bool changed = false;
        if (layer.check_unresolved_references()) {
            tu::Layer out;
            if (!tu::CompositeReferences(resolver, layer, &out, warn, err)) return false;
            layer = std::move(out);
            changed = true;
        }
        if (layer.check_unresolved_payload()) {
            tu::Layer out;
            if (!tu::CompositePayload(resolver, layer, &out, warn, err)) return false;
            layer = std::move(out);
            changed = true;
        }
        if (layer.check_unresolved_inherits()) {
            tu::Layer out;
            if (!tu::CompositeInherits(layer, &out, warn, err)) return false;
            layer = std::move(out);
            changed = true;
        }
        if (layer.check_unresolved_variant()) {
            tu::Layer out;
            if (!tu::CompositeVariant(layer, &out, warn, err)) return false;
            layer = std::move(out);
            changed = true;
        }
        if (!changed) break;
    }
    const tu::Layer& flat = layer; // only the const overload is defined upstream
    if (!tu::LayerToStage(flat, stage, warn, err)) return false;
    *composed = true;
    return true;
}

// Float rgb of a vertex attribute's element `i` (float3 colours).
bool color_at(const ty::VertexAttribute& a, size_t i, glm::vec3* out) {
    if (a.format != ty::VertexAttributeFormat::Vec3) return false;
    const size_t stride = a.stride ? a.stride : a.stride_bytes();
    if (stride < 12 || (i + 1) * stride > a.data.size()) return false;
    float v[3];
    std::memcpy(v, a.data.data() + i * stride, 12);
    *out = glm::vec3(v[0], v[1], v[2]);
    return true;
}

} // namespace

bool usd_supported() { return true; }

bool load_usd(const std::string& path, ImportSoup* out, std::string* err) {
    auto fail = [&](const std::string& why) {
        if (err) *err = why;
        return false;
    };
    std::string warn, terr;
    tu::Stage stage;
    const bool usdz = tu::IsUSDZ(path);
    bool composed = false, arcs_failed = false;
    if (!usdz) {
        std::string cwarn, cerr;
        if (!composed_stage(path, &stage, &composed, &cwarn, &cerr)) {
            arcs_failed = true;
            stage = tu::Stage();
        }
    }
    if (!composed && !tu::LoadUSDFromFile(path, &stage, &warn, &terr)) {
        const std::string first = terr.substr(0, terr.find('\n'));
        return fail("USD: " + (first.empty() ? std::string("cannot be read") : first));
    }

    // Units and axes: OpenUSD's fallbacks when unauthored.
    SoupBuilder soup;
    ImportNote& note = soup.note();
    const auto& metas = stage.metas();
    if (arcs_failed) note.fact("REFERENCES NOT COMPOSED");
    double meters = 0.01;
    if (metas.metersPerUnit.authored()) {
        meters = metas.metersPerUnit.get_value();
        if (!(meters > 0.0) || !std::isfinite(meters)) return fail("USD: invalid metersPerUnit");
    } else {
        note.fact("NO metersPerUnit: CENTIMETRES (THE USD FALLBACK)");
    }
    UpAxis up = UpAxis::Y;
    if (metas.upAxis.authored()) {
        const tu::Axis a = metas.upAxis.get_value();
        if (a == tu::Axis::Z) up = UpAxis::Z;
        else if (a == tu::Axis::X) return fail("USD: upAxis X is not valid USD");
    }
    const glm::dmat4 frame = to_carbon_frame(meters * 1000.0, up);

    // Tydra: triangulated meshes, materials and the node tree. Texture
    // assets are read raw (Carbon decodes them for their means).
    ty::RenderScene scene;
    ty::RenderSceneConverter converter;
    ty::RenderSceneConverterEnv env(stage);
    env.mesh_config.triangulate = true;
    env.mesh_config.build_vertex_indices = false;
    env.mesh_config.compute_normals = false;
    env.mesh_config.compute_tangents_and_binormals = false;
    env.scene_config.load_texture_assets = false;
    env.usd_filename = path;
    tu::USDZAsset usdz_asset;
    if (usdz) {
        if (tu::ReadUSDZAssetInfoFromFile(path, &usdz_asset, &warn, &terr))
            tu::SetupUSDZAssetResolution(env.asset_resolver, &usdz_asset);
    } else {
        env.set_search_paths({std::filesystem::path(path).parent_path().string()});
    }
    if (!converter.ConvertToRenderScene(env, &scene)) {
        const std::string e = converter.GetError();
        return fail("USD: " + e.substr(0, e.find('\n')));
    }

    // Materials: UsdPreviewSurface values, textures flattened to their mean
    // (through the UsdUVTexture scale and bias).
    std::vector<TextureSource> sources(scene.textures.size());
    for (size_t t = 0; t < scene.textures.size(); ++t) {
        const int64_t img = scene.textures[t].texture_image_id;
        if (img < 0 || (size_t)img >= scene.images.size()) continue;
        const int64_t buf = scene.images[(size_t)img].buffer_id;
        if (buf >= 0 && (size_t)buf < scene.buffers.size()) sources[t].bytes = scene.buffers[(size_t)buf].data;
        else sources[t].path = scene.images[(size_t)img].asset_identifier;
    }
    const std::vector<TextureMean> means = texture_means(sources);
    std::set<int> reported, flattened_tex;
    auto label_of = [&](int tex) {
        const int64_t img = scene.textures[(size_t)tex].texture_image_id;
        return img >= 0 && (size_t)img < scene.images.size() ? scene.images[(size_t)img].asset_identifier
                                                              : scene.textures[(size_t)tex].abs_path;
    };
    auto texture = [&](int tex) -> const TextureMean* {
        if (tex < 0 || (size_t)tex >= means.size()) return nullptr;
        if (!means[(size_t)tex].ok) {
            if (reported.insert(tex).second) note.missing_textures.push_back(label_of(tex));
            return nullptr;
        }
        flattened_tex.insert(tex);
        return &means[(size_t)tex];
    };
    // A texture's value through its scale and bias: colour channels from the
    // sRGB-decoded mean, scalar channels from the raw data.
    auto scalar = [&](const ty::ShaderParam<float>& p) {
        float v = p.value;
        if (p.is_texture())
            if (const TextureMean* t = texture(p.texture_id)) {
                const ty::UVTexture& u = scene.textures[(size_t)p.texture_id];
                float raw = t->data.x;
                switch (u.connectedOutputChannel) {
                    case ty::UVTexture::Channel::G: raw = t->data.y; break;
                    case ty::UVTexture::Channel::B: raw = t->data.z; break;
                    case ty::UVTexture::Channel::A: raw = t->alpha; break;
                    default: break;
                }
                v = raw * u.scale[0] + u.bias[0];
            }
        return v;
    };
    std::vector<uint8_t> material_id(scene.materials.size(), 0);
    for (size_t i = 0; i < scene.materials.size(); ++i) {
        const ty::RenderMaterial& rm = scene.materials[i];
        const ty::PreviewSurfaceShader& s = rm.surfaceShader;
        ImportedMaterial m;
        m.name = !rm.display_name.empty() ? rm.display_name : !rm.name.empty() ? rm.name : rm.abs_path;
        glm::vec3 albedo(s.diffuseColor.value[0], s.diffuseColor.value[1], s.diffuseColor.value[2]);
        if (s.diffuseColor.is_texture()) {
            m.texture = label_of(s.diffuseColor.texture_id);
            if (const TextureMean* t = texture(s.diffuseColor.texture_id)) {
                const ty::UVTexture& u = scene.textures[(size_t)s.diffuseColor.texture_id];
                albedo = t->color * glm::vec3(u.scale[0], u.scale[1], u.scale[2]) +
                         glm::vec3(u.bias[0], u.bias[1], u.bias[2]);
                m.texture_state = ImportedTexture::Flattened;
            } else {
                m.texture_state = ImportedTexture::Missing;
            }
        }
        glm::vec3 emission(s.emissiveColor.value[0], s.emissiveColor.value[1], s.emissiveColor.value[2]);
        if (s.emissiveColor.is_texture())
            if (const TextureMean* t = texture(s.emissiveColor.texture_id)) {
                const ty::UVTexture& u = scene.textures[(size_t)s.emissiveColor.texture_id];
                emission = t->color * glm::vec3(u.scale[0], u.scale[1], u.scale[2]) +
                           glm::vec3(u.bias[0], u.bias[1], u.bias[2]);
            }
        m.albedo = glm::clamp(albedo, 0.0f, 1.0f);
        m.emission = glm::max(emission, 0.0f);
        m.metallic = s.useSpecularWorkflow ? 0.0f : std::clamp(scalar(s.metallic), 0.0f, 1.0f);
        m.roughness = std::clamp(scalar(s.roughness), 0.0f, 1.0f);
        m.opacity = std::clamp(scalar(s.opacity), 0.0f, 1.0f);
        material_id[i] = soup.material(m);
    }
    note.flattened = (int)flattened_tex.size(); // every texture read, colour or data

    // displayColor where no material is bound: binned like vertex colours.
    // The first pass collects the colours; materials are made once all are
    // known, then the second pass emits the geometry.
    struct Draw {
        const ty::RenderMesh* mesh;
        glm::dmat4 world;
        std::vector<uint32_t> tris;
        std::vector<uint32_t> token; // material id, or kBin | palette bin
    };
    constexpr uint32_t kBin = 0x80000000u;
    const glm::vec3 fallback_display(0.18f); // UsdGeom's unauthored displayColor
    ColorPalette palette;
    std::vector<Draw> draws;
    std::vector<std::pair<const ty::Node*, glm::dmat4>> stack;
    for (auto it = scene.nodes.rbegin(); it != scene.nodes.rend(); ++it) stack.push_back({&*it, glm::dmat4(1.0)});
    while (!stack.empty()) {
        auto [node, parent] = stack.back();
        stack.pop_back();
        (void)parent;
        const glm::dmat4 world = to_glm(node->global_matrix);
        for (auto it = node->children.rbegin(); it != node->children.rend(); ++it) stack.push_back({&*it, world});
        if (node->nodeType != ty::NodeType::Mesh || node->id < 0 || (size_t)node->id >= scene.meshes.size()) continue;
        const ty::RenderMesh& rm = scene.meshes[(size_t)node->id];
        const std::vector<uint32_t>& fvi = rm.faceVertexIndices();
        const std::vector<uint32_t>& fvc = rm.faceVertexCounts();
        Draw d{&rm, world, {}, {}};
        // Triangles (the converter triangulates; fan anything left over).
        size_t at = 0;
        std::vector<uint32_t> face_of; // triangle -> triangulated face
        for (size_t f = 0; f < fvc.size(); ++f) {
            const uint32_t n = fvc[f];
            if (at + n > fvi.size()) break;
            for (uint32_t k = 2; k < n; ++k) {
                d.tris.insert(d.tris.end(), {fvi[at], fvi[at + k - 1], fvi[at + k]});
                face_of.push_back((uint32_t)f);
            }
            at += n;
        }
        if (fvc.empty())
            for (size_t i = 0; i + 2 < fvi.size(); i += 3) {
                d.tris.insert(d.tris.end(), {fvi[i], fvi[i + 1], fvi[i + 2]});
                face_of.push_back((uint32_t)(i / 3));
            }
        if (!rm.is_rightHanded)
            for (size_t t = 0; t + 2 < d.tris.size(); t += 3) std::swap(d.tris[t + 1], d.tris[t + 2]);
        const size_t nt = d.tris.size() / 3;
        // Per face: the whole-mesh material, overridden by GeomSubsets.
        std::vector<int> face_material(fvc.empty() ? nt : fvc.size(), rm.material_id);
        for (const auto& [name, subset] : rm.material_subsetMap) {
            (void)name;
            for (int f : subset.indices())
                if (f >= 0 && (size_t)f < face_material.size()) face_material[(size_t)f] = subset.material_id;
        }
        d.token.assign(nt, 0);
        const bool vertex_colors = !rm.vertex_colors.empty();
        const size_t ncolors = vertex_colors ? rm.vertex_colors.vertex_count() : 0;
        for (size_t t = 0; t < nt; ++t) {
            const int mat = face_material[face_of[t] < face_material.size() ? face_of[t] : 0];
            if (mat >= 0 && (size_t)mat < material_id.size()) {
                d.token[t] = material_id[(size_t)mat];
                continue;
            }
            // displayColor: per corner (facevarying), per point, or one.
            glm::vec3 c = glm::vec3(rm.displayColor[0], rm.displayColor[1], rm.displayColor[2]);
            if (vertex_colors) {
                glm::vec3 sum(0.0f), v;
                int got = 0;
                for (int k = 0; k < 3; ++k) {
                    const size_t corner = 3 * t + (size_t)k;
                    const size_t idx = ncolors == fvi.size() || ncolors == 3 * nt ? corner
                                       : ncolors == rm.points.size()           ? d.tris[corner]
                                       : ncolors == face_material.size()       ? face_of[t]
                                                                               : 0;
                    if (color_at(rm.vertex_colors, idx, &v)) {
                        sum += v;
                        ++got;
                    }
                }
                if (got) c = sum / (float)got;
            } else if (c == fallback_display) {
                continue; // nothing authored: DEFAULT
            }
            d.token[t] = kBin | palette.add(c);
        }
        draws.push_back(std::move(d));
    }
    const std::vector<uint8_t> bins = palette.resolve(soup.table(), &note.folded);

    std::vector<uint8_t> mats;
    for (const Draw& d : draws) {
        if (d.tris.empty()) continue;
        mats.resize(d.token.size());
        for (size_t t = 0; t < d.token.size(); ++t)
            mats[t] = (d.token[t] & kBin) ? bins[d.token[t] & ~kBin] : (uint8_t)d.token[t];
        soup.begin_object(); // one object per mesh prim
        const auto& pts = d.mesh->points;
        std::string why;
        if (!soup.add(
                frame * d.world, pts.size(),
                [&](size_t i) { return glm::dvec3(pts[i][0], pts[i][1], pts[i][2]); }, d.tris.data(),
                d.tris.size() / 3, mats.data(), 0, &why))
            return fail("USD: " + why);
    }
    if (soup.triangles() == 0) return fail("USD has no mesh geometry");
    if (!scene.animations.empty()) note.fact("ANIMATION IGNORED");
    *out = soup.finish();
    return true;
}

} // namespace photon

#else

namespace photon {
bool usd_supported() { return false; }
bool load_usd(const std::string&, ImportSoup*, std::string* err) {
    if (err) *err = "This Carbon was built without USD support (tinyusdz)";
    return false;
}
} // namespace photon

#endif
