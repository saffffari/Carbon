#include "rich_loader.hpp"
#include "mesh_import.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <unordered_map>
#include <vector>

namespace photon {

static std::string ext_of(const std::string& path) {
    auto dot = path.find_last_of('.');
    std::string ext = (dot == std::string::npos) ? "" : path.substr(dot + 1);
    for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
    return ext;
}

bool file_is_rich(const std::string& path) {
    std::string e = ext_of(path);
    return e == "fbx" || e == "3dm" || file_is_scene(path);
}

} // namespace photon

// ============================== FBX (ufbx) ===================================
#include <ufbx.h>

namespace photon {

bool fbx_supported() { return true; }

namespace {

std::string ufbx_text(const ufbx_string& s) { return std::string(s.data, s.length); }

// The bytes or file of a texture: embedded content first, then the file the
// FBX names (resolved beside it, relative or absolute, else its bare name).
TextureSource fbx_texture_source(const ufbx_texture* t, const std::string& dir) {
    TextureSource s;
    if (t->content.size > 0) {
        const auto* p = static_cast<const uint8_t*>(t->content.data);
        s.bytes.assign(p, p + t->content.size);
        return s;
    }
    for (const ufbx_string* name : {&t->filename, &t->relative_filename, &t->absolute_filename}) {
        if (name->length == 0) continue;
        const std::string p = resolve_asset(dir, ufbx_text(*name));
        std::error_code ec;
        if (std::filesystem::is_regular_file(p, ec)) {
            s.path = p;
            return s;
        }
        if (s.path.empty()) s.path = p;
    }
    return s;
}

std::string fbx_texture_label(const ufbx_texture* t) {
    if (t->relative_filename.length) return ufbx_text(t->relative_filename);
    if (t->filename.length) return ufbx_text(t->filename);
    return ufbx_text(t->name);
}

const ufbx_texture* enabled_texture(const ufbx_material_map& m) { return m.texture; }

} // namespace

static bool load_fbx(const std::string& path, ImportSoup* out, std::string* err) {
    ufbx_load_opts opts = {};
    opts.generate_missing_normals = true;
    // Carbon is Z-up right-handed millimetres (CAD). ufbx retargets whatever
    // the file was authored in (Maya Y-up centimetres, Max Z-up inches) into
    // the root transform, so parts land upright at their true size.
    opts.target_axes = ufbx_axes_right_handed_z_up;
    opts.target_unit_meters = 0.001;
    opts.space_conversion = UFBX_SPACE_CONVERSION_TRANSFORM_ROOT;
    ufbx_error error;
    ufbx_scene* scene = ufbx_load_file(path.c_str(), &opts, &error);
    if (!scene) {
        if (err) *err = std::string("FBX: ") + error.description.data;
        return false;
    }
    std::unique_ptr<ufbx_scene, void (*)(ufbx_scene*)> guard(scene, ufbx_free_scene);
    SoupBuilder soup;
    ImportNote& note = soup.note();
    const std::string dir = std::filesystem::path(path).parent_path().string();

    // Materials the mesh instances use (a node may override its mesh's).
    auto slot_material = [](const ufbx_node* node, const ufbx_mesh* mesh, uint32_t slot) -> const ufbx_material* {
        if (slot < node->materials.count) return node->materials.data[slot];
        if (slot < mesh->materials.count) return mesh->materials.data[slot];
        return nullptr;
    };
    std::vector<const ufbx_material*> used;
    std::unordered_map<const ufbx_material*, bool> seen;
    for (size_t ni = 0; ni < scene->nodes.count; ++ni) {
        const ufbx_node* node = scene->nodes.data[ni];
        if (!node->mesh) continue;
        const size_t slots = std::max(node->materials.count, node->mesh->materials.count);
        for (uint32_t s = 0; s < slots; ++s)
            if (const ufbx_material* m = slot_material(node, node->mesh, s))
                if (seen.emplace(m, true).second) used.push_back(m);
    }
    std::unordered_map<const ufbx_texture*, size_t> tex_slot;
    std::vector<TextureSource> sources;
    std::vector<const ufbx_texture*> textures;
    for (const ufbx_material* m : used)
        for (const ufbx_material_map* map : {&m->pbr.base_color, &m->pbr.roughness, &m->pbr.metalness,
                                             &m->pbr.emission_color})
            if (const ufbx_texture* t = enabled_texture(*map))
                if (tex_slot.emplace(t, sources.size()).second) {
                    sources.push_back(fbx_texture_source(t, dir));
                    textures.push_back(t);
                }
    const std::vector<TextureMean> means = texture_means(sources);
    std::vector<uint8_t> reported(means.size(), 0), flattened_tex(means.size(), 0);
    auto mean_of = [&](const ufbx_material_map& map) -> const TextureMean* {
        const ufbx_texture* t = enabled_texture(map);
        if (!t) return nullptr;
        const size_t i = tex_slot[t];
        if (!means[i].ok) {
            if (!reported[i]++) note.missing_textures.push_back(fbx_texture_label(t));
            return nullptr;
        }
        flattened_tex[i] = 1;
        return &means[i];
    };
    std::unordered_map<const ufbx_material*, uint8_t> material_id;
    for (const ufbx_material* m : used) {
        // ufbx maps every shading model (Lambert / Phong, Arnold, Max
        // Physical, glTF, OpenPBR ...) onto its PBR maps.
        const ufbx_material_pbr_maps& p = m->pbr;
        ImportedMaterial im;
        im.name = m->name.length ? ufbx_text(m->name) : "material " + std::to_string(m->typed_id);
        glm::vec3 base = p.base_color.has_value
                             ? glm::vec3((float)p.base_color.value_vec4.x, (float)p.base_color.value_vec4.y,
                                         (float)p.base_color.value_vec4.z)
                             : glm::vec3(0.8f);
        const float base_factor = p.base_factor.has_value || p.base_color.has_value ? (float)p.base_factor.value_real : 1.0f;
        if (const ufbx_texture* t = enabled_texture(p.base_color)) {
            im.texture = fbx_texture_label(t);
            if (const TextureMean* mean = mean_of(p.base_color)) {
                base = mean->color; // a connected map replaces the colour (Maya, Max, Blender)
                im.texture_state = ImportedTexture::Flattened;
            } else {
                im.texture_state = ImportedTexture::Missing;
            }
        }
        im.albedo = glm::clamp(base * base_factor, 0.0f, 1.0f);
        // No roughness map: a Lambert has no highlight; otherwise DEFAULT's.
        float roughness = m->shader_type == UFBX_SHADER_FBX_LAMBERT ? 1.0f : 0.55f;
        if (p.roughness.has_value) roughness = (float)p.roughness.value_real;
        if (const TextureMean* mean = mean_of(p.roughness)) roughness *= mean->data.x;
        float metallic = p.metalness.has_value ? (float)p.metalness.value_real : 0.0f;
        if (const TextureMean* mean = mean_of(p.metalness)) metallic *= mean->data.x;
        im.roughness = std::clamp(roughness, 0.0f, 1.0f);
        im.metallic = std::clamp(metallic, 0.0f, 1.0f);
        glm::vec3 emission((float)p.emission_color.value_vec4.x, (float)p.emission_color.value_vec4.y,
                           (float)p.emission_color.value_vec4.z);
        if (const TextureMean* mean = mean_of(p.emission_color)) emission = mean->color;
        im.emission = glm::max(emission * (float)p.emission_factor.value_real, 0.0f);
        // Opacity: the PBR models' own; legacy FBX writes transparency.
        float opacity = 1.0f;
        if (p.opacity.has_value) {
            opacity = (float)p.opacity.value_real;
        } else if (p.transmission_factor.has_value || p.transmission_color.has_value) {
            const glm::vec3 tc((float)p.transmission_color.value_vec4.x, (float)p.transmission_color.value_vec4.y,
                               (float)p.transmission_color.value_vec4.z);
            opacity = 1.0f - (float)p.transmission_factor.value_real * (0.2126f * tc.x + 0.7152f * tc.y + 0.0722f * tc.z);
        }
        im.opacity = std::clamp(opacity, 0.0f, 1.0f);
        material_id[m] = soup.material(im);
    }
    note.flattened = (int)std::count(flattened_tex.begin(), flattened_tex.end(), 1);

    std::vector<uint32_t> tri_indices, tris;
    std::vector<uint8_t> mats;
    for (size_t ni = 0; ni < scene->nodes.count; ++ni) {
        const ufbx_node* node = scene->nodes.data[ni];
        const ufbx_mesh* mesh = node->mesh;
        if (!mesh || mesh->num_faces == 0) continue;
        const ufbx_matrix& g = node->geometry_to_world;
        glm::dmat4 xf(1.0);
        for (int c = 0; c < 4; ++c)
            xf[c] = glm::dvec4(g.cols[c].x, g.cols[c].y, g.cols[c].z, c == 3 ? 1.0 : 0.0);
        tris.clear();
        mats.clear();
        for (size_t fi = 0; fi < mesh->num_faces; ++fi) {
            const ufbx_face face = mesh->faces.data[fi];
            if (face.num_indices < 3) continue;
            tri_indices.resize((size_t)(face.num_indices - 2) * 3);
            const uint32_t ntri = ufbx_triangulate_face(tri_indices.data(), tri_indices.size(), mesh, face);
            uint8_t mat = 0;
            if (mesh->face_material.count > fi)
                if (const ufbx_material* m = slot_material(node, mesh, mesh->face_material.data[fi]))
                    mat = material_id[m];
            for (uint32_t t = 0; t < ntri * 3; ++t)
                tris.push_back(mesh->vertex_position.indices.data[tri_indices[t]]);
            mats.insert(mats.end(), ntri, mat);
        }
        if (tris.empty()) continue;
        soup.begin_object(); // one carbon object per FBX node instance
        const ufbx_vec3_list& v = mesh->vertex_position.values;
        std::string why;
        if (!soup.add(
                xf, v.count, [&](size_t i) { return glm::dvec3(v.data[i].x, v.data[i].y, v.data[i].z); },
                tris.data(), tris.size() / 3, mats.data(), 0, &why)) {
            if (err) *err = "FBX: " + why;
            return false;
        }
    }
    if (soup.triangles() == 0) {
        if (err) *err = "FBX: no mesh geometry in file";
        return false;
    }
    if (scene->anim_stacks.count > 0) note.fact("ANIMATION IGNORED");
    *out = soup.finish();
    return true;
}

} // namespace photon

// ============================ Rhino .3dm (openNURBS) ========================
#ifdef SIXP_HAS_OPENNURBS

#include <opennurbs_public.h>

namespace photon {

bool rhino3dm_supported() { return true; }

namespace {

std::string utf8(const ON_wString& w) {
    const ON_String s(w);
    return s.Array() ? std::string(s.Array()) : std::string();
}

glm::vec3 linear_of(const ON_Color& c) {
    return {srgb8_to_linear((uint8_t)c.Red()), srgb8_to_linear((uint8_t)c.Green()),
            srgb8_to_linear((uint8_t)c.Blue())};
}

} // namespace

static bool load_3dm(const std::string& path, ImportSoup* out, std::string* err) {
    ONX_Model model;
    if (!model.Read(path.c_str())) {
        if (err) *err = "3DM: read failed";
        return false;
    }
    SoupBuilder soup;
    ImportNote& note = soup.note();
    const std::string dir = std::filesystem::path(path).parent_path().string();

    // Units: the model's declared unit to millimetres; a unitless model is
    // read in millimetres.
    double mm = ON::UnitScale(model.m_settings.m_ModelUnitsAndTolerances.m_unit_system,
                              ON::LengthUnitSystem::Millimeters);
    if (!std::isfinite(mm) || mm <= 0.0) {
        mm = 1.0;
        note.fact("NO UNITS: READ AS MILLIMETRES");
    }
    const glm::dmat4 frame = to_carbon_frame(mm, UpAxis::Z);

    // An object's material: its render material when one is assigned (by
    // object, layer or parent), else its display colour.
    std::map<int, uint8_t> by_material;
    std::map<unsigned, uint8_t> by_color;
    std::map<std::string, TextureMean> textures; // decoded once per file
    auto material_for = [&](const ON_3dmObjectAttributes* attrs) -> uint8_t {
        if (!attrs) return 0;
        const ON_Material* mat =
            ON_Material::FromModelComponentRef(model.MaterialFromAttributes(*attrs), nullptr);
        if (mat && mat->Index() >= 0) {
            auto it = by_material.find(mat->Index());
            if (it != by_material.end()) return it->second;
            ImportedMaterial im;
            im.name = utf8(mat->Name());
            if (im.name.empty()) im.name = "material " + std::to_string(mat->Index());
            if (mat->IsPhysicallyBased()) {
                const auto pbr = mat->PhysicallyBased();
                const ON_4fColor b = pbr->BaseColor();
                im.albedo = glm::clamp(glm::vec3(b.Red(), b.Green(), b.Blue()), 0.0f, 1.0f);
                im.metallic = std::clamp((float)pbr->Metallic(), 0.0f, 1.0f);
                im.roughness = std::clamp((float)pbr->Roughness(), 0.0f, 1.0f);
                const ON_4fColor e = pbr->Emission();
                im.emission = glm::max(glm::vec3(e.Red(), e.Green(), e.Blue()), 0.0f);
                im.opacity = std::clamp((float)pbr->Opacity(), 0.0f, 1.0f);
            } else {
                im.albedo = linear_of(mat->Diffuse());
                im.emission = linear_of(mat->Emission());
                // Shine 0..255 is a Phong exponent; no shine is fully rough.
                const double shine = mat->Shine();
                im.roughness = shine <= 0.0 ? 1.0f : std::clamp((float)std::sqrt(2.0 / (shine + 2.0)), 0.02f, 1.0f);
                im.opacity = std::clamp(1.0f - (float)mat->Transparency(), 0.0f, 1.0f);
            }
            // The diffuse bitmap, flattened to its mean.
            for (int i = 0; i < mat->m_textures.Count(); ++i) {
                const ON_Texture& t = mat->m_textures[i];
                if (t.m_type != ON_Texture::TYPE::bitmap_texture) continue; // diffuse / PBR base colour
                std::string file = utf8(t.m_image_file_reference.FullPath());
                if (file.empty()) file = utf8(t.m_image_file_reference.RelativePath());
                if (file.empty()) continue;
                im.texture = file;
                const std::string resolved = resolve_asset(dir, file);
                auto [cached, fresh] = textures.emplace(resolved, TextureMean{});
                if (fresh) {
                    cached->second = texture_mean_file(resolved);
                    if (cached->second.ok) ++note.flattened;
                    else note.missing_textures.push_back(file);
                }
                if (cached->second.ok) {
                    im.albedo = cached->second.color;
                    im.texture_state = ImportedTexture::Flattened;
                } else {
                    im.texture_state = ImportedTexture::Missing;
                }
                break;
            }
            return by_material[mat->Index()] = soup.material(im);
        }
        const ON_Color c = model.WireframeColorFromAttributes(*attrs);
        const unsigned key = ((unsigned)c.Red() << 16) | ((unsigned)c.Green() << 8) | (unsigned)c.Blue();
        auto it = by_color.find(key);
        if (it != by_color.end()) return it->second;
        ImportedMaterial im;
        char hex[16];
        std::snprintf(hex, sizeof hex, "#%02X%02X%02X", c.Red(), c.Green(), c.Blue());
        im.name = std::string("DISPLAY ") + hex;
        im.albedo = linear_of(c);
        return by_color[key] = soup.material(im);
    };

    std::vector<uint32_t> tris;
    auto append_mesh = [&](const ON_Mesh* m, uint8_t mat, std::string* why) {
        if (!m || m->VertexCount() <= 0) return true;
        tris.clear();
        const int fc = m->FaceCount();
        for (int f = 0; f < fc; ++f) {
            const ON_MeshFace& mf = m->m_F[f];
            // Quads split into two triangles; triangles have vi[2] == vi[3].
            tris.insert(tris.end(), {(uint32_t)mf.vi[0], (uint32_t)mf.vi[1], (uint32_t)mf.vi[2]});
            if (!mf.IsTriangle()) tris.insert(tris.end(), {(uint32_t)mf.vi[0], (uint32_t)mf.vi[2], (uint32_t)mf.vi[3]});
        }
        const bool dbl = m->HasDoublePrecisionVertices();
        return soup.add(
            frame, (size_t)m->VertexCount(),
            [&](size_t i) {
                if (dbl) {
                    const ON_3dPoint& p = m->m_dV[(int)i];
                    return glm::dvec3(p.x, p.y, p.z);
                }
                const ON_3fPoint& p = m->m_V[(int)i];
                return glm::dvec3(p.x, p.y, p.z);
            },
            tris.data(), tris.size() / 3, nullptr, mat, why);
    };

    bool meshless_brep = false;
    ONX_ModelComponentIterator it(model, ON_ModelComponent::Type::ModelGeometry);
    for (const ON_ModelComponent* c = it.FirstComponent(); c; c = it.NextComponent()) {
        const ON_ModelGeometryComponent* g = ON_ModelGeometryComponent::Cast(c);
        if (!g) continue;
        const ON_Geometry* geo = g->Geometry(nullptr);
        if (!geo) continue;
        std::vector<const ON_Mesh*> meshes;
        ON_SimpleArray<const ON_Mesh*> brep_meshes;
        if (const ON_Mesh* m = ON_Mesh::Cast(geo)) {
            meshes.push_back(m);
        } else if (const ON_Brep* brep = ON_Brep::Cast(geo)) {
            // NURBS solids ship with their render meshes when saved from
            // Rhino; openNURBS cannot tessellate, so meshless breps warn.
            int n = brep->GetMesh(ON::render_mesh, brep_meshes);
            if (n == 0) brep->GetMesh(ON::any_mesh, brep_meshes);
            for (int i = 0; i < brep_meshes.Count(); ++i) meshes.push_back(brep_meshes[i]);
            if (meshes.empty()) meshless_brep = true;
        } else if (const ON_Extrusion* ex = ON_Extrusion::Cast(geo)) {
            if (const ON_Mesh* m = ex->m_mesh_cache.Mesh(ON::render_mesh)) meshes.push_back(m);
        }
        if (meshes.empty()) continue;
        const uint8_t mat = material_for(g->Attributes(nullptr));
        soup.begin_object(); // one carbon object per 3DM object
        for (const ON_Mesh* m : meshes) {
            std::string why;
            if (!append_mesh(m, mat, &why)) {
                if (err) *err = "3DM: " + why;
                return false;
            }
        }
    }
    if (soup.triangles() == 0) {
        if (err) *err = "3DM: no meshed geometry (breps need saved render meshes)";
        return false;
    }
    if (meshless_brep) note.fact("BREPS WITHOUT RENDER MESHES SKIPPED");
    *out = soup.finish();
    return true;
}

} // namespace photon

#else
namespace photon {
bool rhino3dm_supported() { return false; }
static bool load_3dm(const std::string&, ImportSoup*, std::string* err) {
    if (err) *err = "carbon was built without openNURBS (.3dm support)";
    return false;
}
} // namespace photon
#endif

namespace photon {

bool load_rich(const std::string& path, EditMesh* out, std::string* err, std::string* note) {
    if (note) note->clear();
    const std::string e = ext_of(path);
    ImportSoup soup;
    bool ok = false;
    try {
        if (e == "fbx") ok = load_fbx(path, &soup, err);
        else if (e == "3dm") ok = load_3dm(path, &soup, err);
        else if (file_is_scene(path)) ok = load_scene(path, &soup, err);
        else if (err) *err = "unsupported rich format ." + e;
    } catch (const std::exception& ex) {
        if (err) *err = std::string(ex.what());
        ok = false;
    }
    if (!ok) return false;
    // Object identity per node / object / build item; the weld runs per
    // object so a small part in a large scene keeps its detail.
    const float weld = (e == "fbx" || e == "3dm") ? 1e-5f : 1e-6f;
    *out = EditMesh::from_mesh(soup.mesh, weld, 30.0f, nullptr, &soup.tri_object);
    if (out->empty()) {
        if (err) *err = "welding produced an empty mesh";
        return false;
    }
    if (note) *note = soup.note.text();
    std::printf("[carbon] %s: %u objects, %zu materials -> %zu tris\n",
                std::filesystem::path(path).filename().string().c_str(), soup.objects,
                out->imported_materials.size(), out->tris.size());
    return true;
}

} // namespace photon
