// glTF 2.0 import (.gltf with external or data-URI buffers, .glb) through
// cgltf: the default scene's node hierarchy, PBR metallic-roughness (and the
// legacy specular-glossiness extension) as read-only imported materials,
// textures flattened to their mean, skins in their authored pose and default
// morph weights applied. glTF is metres with +Y up; Carbon is millimetres
// with +Z up. Animations are ignored: the file's static pose is imported.
#include "mesh_import.hpp"

#include <cgltf.h>

#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace photon {

namespace {

const char* result_text(cgltf_result r) {
    switch (r) {
        case cgltf_result_data_too_short: return "data shorter than declared";
        case cgltf_result_unknown_format: return "not a glTF file";
        case cgltf_result_invalid_json: return "invalid JSON";
        case cgltf_result_invalid_gltf: return "invalid glTF";
        case cgltf_result_file_not_found: return "a buffer file was not found";
        case cgltf_result_io_error: return "read error";
        case cgltf_result_out_of_memory: return "out of memory";
        case cgltf_result_legacy_gltf: return "glTF 1.0 is not supported; re-export as glTF 2.0";
        default: return "cannot be read";
    }
}

// Extensions a file may require that change nothing Carbon reads, or that it
// reads (materials, quantized attributes, GPU instancing). Textures in
// formats stb cannot decode fall back to their factors.
bool extension_ok(const std::string& e) {
    static const std::set<std::string> ok = {
        "KHR_texture_transform", "KHR_mesh_quantization",   "KHR_texture_basisu",
        "EXT_texture_webp",      "EXT_texture_avif",        "KHR_lights_punctual",
        "EXT_mesh_gpu_instancing", "KHR_materials_variants"};
    return e.rfind("KHR_materials_", 0) == 0 || ok.count(e) > 0;
}

glm::dmat4 local_matrix(const cgltf_node& n) {
    glm::dmat4 m(1.0);
    if (n.has_matrix) {
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r) m[c][r] = n.matrix[c * 4 + r];
        return m;
    }
    if (n.has_rotation) {
        const glm::dquat q(n.rotation[3], n.rotation[0], n.rotation[1], n.rotation[2]);
        if (glm::length(q) > 1e-12) m = glm::mat4_cast(glm::normalize(q));
    }
    if (n.has_scale)
        for (int c = 0; c < 3; ++c) m[c] *= (double)n.scale[c];
    if (n.has_translation) m[3] = glm::dvec4(n.translation[0], n.translation[1], n.translation[2], 1.0);
    return m;
}

const cgltf_accessor* attribute(const cgltf_primitive& p, cgltf_attribute_type type, int index = 0) {
    for (size_t i = 0; i < p.attributes_count; ++i)
        if (p.attributes[i].type == type && p.attributes[i].index == index) return p.attributes[i].data;
    return nullptr;
}

const cgltf_accessor* target_attribute(const cgltf_morph_target& t, cgltf_attribute_type type) {
    for (size_t i = 0; i < t.attributes_count; ++i)
        if (t.attributes[i].type == type) return t.attributes[i].data;
    return nullptr;
}

// Float xyz of a VEC3 accessor of any component type (normalized and
// sparse accessors included).
bool unpack_vec3(const cgltf_accessor* a, std::vector<float>* out) {
    if (!a || a->type != cgltf_type_vec3 || a->count == 0) return false;
    out->resize(a->count * 3);
    return cgltf_accessor_unpack_floats(a, out->data(), out->size()) == out->size();
}

// The image a texture shows: the core image, else an extension's.
const cgltf_image* image_of(const cgltf_texture_view& v) {
    if (!v.texture) return nullptr;
    if (v.texture->image) return v.texture->image;
    if (v.texture->has_webp && v.texture->webp_image) return v.texture->webp_image;
    if (v.texture->has_basisu && v.texture->basisu_image) return v.texture->basisu_image;
    return nullptr;
}

std::string image_label(const cgltf_data* data, const cgltf_image* img) {
    if (img->uri && std::strncmp(img->uri, "data:", 5) != 0) return img->uri;
    if (img->name && *img->name) return img->name;
    return "embedded image " + std::to_string(cgltf_image_index(data, img));
}

// Bytes of an image held in the file (a buffer view or a data URI); empty
// for an external file.
std::vector<uint8_t> embedded_image(const cgltf_options& opts, const cgltf_image* img) {
    std::vector<uint8_t> bytes;
    if (img->buffer_view) {
        const uint8_t* p = cgltf_buffer_view_data(img->buffer_view);
        if (p) bytes.assign(p, p + img->buffer_view->size);
        return bytes;
    }
    if (img->uri && std::strncmp(img->uri, "data:", 5) == 0) {
        const char* comma = std::strchr(img->uri, ',');
        if (!comma || comma - img->uri < 7 || std::strncmp(comma - 7, ";base64", 7) != 0) return bytes;
        const char* b64 = comma + 1;
        size_t n = std::strlen(b64);
        while (n > 0 && b64[n - 1] == '=') --n;
        const size_t size = n * 3 / 4;
        void* out = nullptr;
        if (size > 0 && cgltf_load_buffer_base64(&opts, size, b64, &out) == cgltf_result_success && out) {
            bytes.assign((const uint8_t*)out, (const uint8_t*)out + size);
            std::free(out);
        }
    }
    return bytes;
}

} // namespace

bool load_gltf(const std::string& path, ImportSoup* out, std::string* err) {
    auto fail = [&](const std::string& why) {
        if (err) *err = why;
        return false;
    };
    cgltf_options opts{};
    cgltf_data* raw = nullptr;
    cgltf_result r = cgltf_parse_file(&opts, path.c_str(), &raw);
    if (r != cgltf_result_success) return fail(std::string("glTF: ") + result_text(r));
    std::unique_ptr<cgltf_data, void (*)(cgltf_data*)> data(raw, cgltf_free);
    if (!data->asset.version || std::strncmp(data->asset.version, "2.", 2) != 0)
        return fail("Only glTF 2.0 is supported");
    for (size_t i = 0; i < data->extensions_required_count; ++i) {
        const std::string e = data->extensions_required[i];
        if (e == "KHR_draco_mesh_compression")
            return fail("glTF uses Draco mesh compression, which Carbon cannot decode");
        if (e == "EXT_meshopt_compression" || e == "KHR_meshopt_compression")
            return fail("glTF uses meshopt compression, which Carbon cannot decode");
        if (!extension_ok(e)) return fail("Required glTF extension unsupported: " + e);
    }
    r = cgltf_load_buffers(&opts, data.get(), path.c_str());
    if (r != cgltf_result_success) return fail(std::string("glTF: ") + result_text(r));
    // Bounds of every accessor and view, index ranges, a cycle-free hierarchy.
    r = cgltf_validate(data.get());
    if (r != cgltf_result_success) return fail(std::string("glTF: ") + result_text(r));
    cgltf_data* d = data.get();
    const size_t nn = d->nodes_count;

    // World matrices (glTF units and axes) of every node, each computed once
    // down its parent chain; iterative, so deep hierarchies cannot exhaust
    // the stack.
    std::vector<glm::dmat4> world(nn, glm::dmat4(1.0));
    {
        std::vector<uint8_t> done(nn, 0);
        std::vector<const cgltf_node*> chain;
        for (size_t i = 0; i < nn; ++i) {
            chain.clear();
            const cgltf_node* n = &d->nodes[i];
            while (n && !done[cgltf_node_index(d, n)] && chain.size() <= nn) {
                chain.push_back(n);
                n = n->parent;
            }
            glm::dmat4 m = n ? world[cgltf_node_index(d, n)] : glm::dmat4(1.0);
            for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
                m = m * local_matrix(**it);
                const size_t id = cgltf_node_index(d, *it);
                world[id] = m;
                done[id] = 1;
            }
        }
    }
    // The imported nodes: the default scene, else the first, else every
    // parentless node, depth first.
    std::vector<const cgltf_node*> order;
    {
        std::vector<const cgltf_node*> stack;
        const cgltf_scene* scene = d->scene ? d->scene : d->scenes_count ? &d->scenes[0] : nullptr;
        if (scene)
            for (size_t i = scene->nodes_count; i-- > 0;) stack.push_back(scene->nodes[i]);
        else
            for (size_t i = nn; i-- > 0;)
                if (!d->nodes[i].parent) stack.push_back(&d->nodes[i]);
        std::vector<uint8_t> seen(nn, 0);
        while (!stack.empty()) {
            const cgltf_node* n = stack.back();
            stack.pop_back();
            if (seen[cgltf_node_index(d, n)]++) continue;
            order.push_back(n);
            for (size_t c = n->children_count; c-- > 0;) stack.push_back(n->children[c]);
        }
    }

    // Materials the imported primitives use, built once each in first-use
    // order, so the table reads like the file.
    SoupBuilder soup;
    ImportNote& note = soup.note();
    std::vector<int> material_id(d->materials_count, -1);
    std::vector<const cgltf_material*> used;
    std::vector<uint8_t> seen(d->materials_count, 0);
    for (const cgltf_node* n : order)
        if (n->mesh)
            for (size_t p = 0; p < n->mesh->primitives_count; ++p) {
                const cgltf_material* m = n->mesh->primitives[p].material;
                if (m && !seen[cgltf_material_index(d, m)]++) used.push_back(m);
            }
    {
        // Decode every texture those materials read, a few at a time.
        std::map<const cgltf_image*, size_t> image_slot;
        std::vector<TextureSource> sources;
        const std::string dir = std::filesystem::path(path).parent_path().string();
        auto want = [&](const cgltf_texture_view& v) {
            const cgltf_image* img = image_of(v);
            if (!img || image_slot.count(img)) return;
            TextureSource s;
            s.bytes = embedded_image(opts, img);
            if (s.bytes.empty() && img->uri && std::strncmp(img->uri, "data:", 5) != 0)
                s.path = resolve_asset(dir, img->uri);
            image_slot[img] = sources.size();
            sources.push_back(std::move(s));
        };
        for (const cgltf_material* m : used) {
            want(m->pbr_metallic_roughness.base_color_texture);
            want(m->pbr_metallic_roughness.metallic_roughness_texture);
            want(m->pbr_specular_glossiness.diffuse_texture);
            want(m->pbr_specular_glossiness.specular_glossiness_texture);
            want(m->emissive_texture);
        }
        const std::vector<TextureMean> means = texture_means(sources);
        std::set<const cgltf_image*> reported, flattened;
        auto mean_of = [&](const cgltf_texture_view& v) -> const TextureMean* {
            const cgltf_image* img = image_of(v);
            if (!img) return nullptr;
            const TextureMean& t = means[image_slot[img]];
            if (!t.ok && reported.insert(img).second)
                note.missing_textures.push_back(image_label(d, img));
            if (t.ok) flattened.insert(img);
            return t.ok ? &t : nullptr;
        };
        for (const cgltf_material* m : used) {
            const size_t index = cgltf_material_index(d, m);
            ImportedMaterial im;
            im.name = m->name && *m->name ? m->name : "material " + std::to_string(index);
            glm::vec4 base(1.0f);
            float metallic = 1.0f, roughness = 1.0f;
            const cgltf_texture_view* base_view = nullptr;
            if (m->has_pbr_specular_glossiness) {
                // Legacy KHR_materials_pbrSpecularGlossiness: a dielectric
                // whose roughness is one minus the glossiness.
                const cgltf_pbr_specular_glossiness& sg = m->pbr_specular_glossiness;
                base = glm::make_vec4(sg.diffuse_factor);
                base_view = &sg.diffuse_texture;
                metallic = 0.0f;
                float gloss = sg.glossiness_factor;
                if (const TextureMean* t = mean_of(sg.specular_glossiness_texture)) gloss *= t->alpha;
                roughness = 1.0f - gloss;
            } else {
                // cgltf holds the defaults (1, 1, 1, 1 / 1 / 1) when absent.
                const cgltf_pbr_metallic_roughness& pbr = m->pbr_metallic_roughness;
                base = glm::make_vec4(pbr.base_color_factor);
                base_view = &pbr.base_color_texture;
                metallic = pbr.metallic_factor;
                roughness = pbr.roughness_factor;
                if (const TextureMean* t = mean_of(pbr.metallic_roughness_texture)) {
                    roughness *= t->data.y; // green: roughness
                    metallic *= t->data.z;  // blue: metalness
                }
            }
            if (base_view && base_view->texture) {
                const cgltf_image* img = image_of(*base_view);
                im.texture = img ? image_label(d, img) : std::string("texture");
                if (const TextureMean* t = mean_of(*base_view)) {
                    // glTF multiplies the factor by the (sRGB-decoded) texture.
                    base = glm::vec4(glm::vec3(base) * t->color, base.a * t->alpha);
                    im.texture_state = ImportedTexture::Flattened;
                } else {
                    im.texture_state = ImportedTexture::Missing;
                }
            }
            glm::vec3 emission = glm::make_vec3(m->emissive_factor);
            if (const TextureMean* t = mean_of(m->emissive_texture)) emission *= t->color;
            if (m->has_emissive_strength) emission *= m->emissive_strength.emissive_strength;
            if (m->unlit) {
                metallic = 0.0f;
                roughness = 1.0f;
            }
            float opacity = m->alpha_mode == cgltf_alpha_mode_opaque ? 1.0f : base.a;
            if (m->has_transmission) opacity *= 1.0f - m->transmission.transmission_factor;
            im.albedo = glm::clamp(glm::vec3(base), 0.0f, 1.0f);
            im.metallic = std::clamp(metallic, 0.0f, 1.0f);
            im.roughness = std::clamp(roughness, 0.0f, 1.0f);
            im.opacity = std::clamp(opacity, 0.0f, 1.0f);
            im.emission = glm::max(emission, 0.0f);
            material_id[index] = soup.material(im);
        }
        note.flattened = (int)flattened.size(); // every map read, colour or data
    }

    // Geometry: every primitive of every mesh node, in Carbon's frame.
    const glm::dmat4 frame = to_carbon_frame(1000.0, UpAxis::Y);
    std::vector<float> pos, tmp;
    std::vector<uint32_t> idx, tris;
    std::vector<glm::dmat4> joint;
    bool skipped_lines = false, skipped_singular = false, posed = false;
    for (const cgltf_node* node : order) {
        if (!node->mesh) continue;
        const size_t nid = cgltf_node_index(d, node);
        const cgltf_mesh& mesh = *node->mesh;
        // A skinned mesh is posed by its joints, not by its node.
        const cgltf_skin* skin = node->skin && node->skin->joints_count > 0 ? node->skin : nullptr;
        if (skin) {
            joint.assign(skin->joints_count, glm::dmat4(1.0));
            for (size_t j = 0; j < skin->joints_count; ++j) {
                float ibm[16];
                glm::dmat4 inv(1.0);
                if (skin->inverse_bind_matrices &&
                    cgltf_accessor_read_float(skin->inverse_bind_matrices, j, ibm, 16))
                    for (int c = 0; c < 4; ++c)
                        for (int rr = 0; rr < 4; ++rr) inv[c][rr] = ibm[c * 4 + rr];
                joint[j] = world[cgltf_node_index(d, skin->joints[j])] * inv;
            }
        }
        // EXT_mesh_gpu_instancing places one mesh many times.
        std::vector<glm::dmat4> instances{glm::dmat4(1.0)};
        if (node->has_mesh_gpu_instancing) {
            const cgltf_mesh_gpu_instancing& gi = node->mesh_gpu_instancing;
            const cgltf_accessor *t = nullptr, *q = nullptr, *s = nullptr;
            for (size_t i = 0; i < gi.attributes_count; ++i) {
                const std::string name = gi.attributes[i].name ? gi.attributes[i].name : "";
                if (name == "TRANSLATION") t = gi.attributes[i].data;
                else if (name == "ROTATION") q = gi.attributes[i].data;
                else if (name == "SCALE") s = gi.attributes[i].data;
            }
            const size_t n = t ? t->count : q ? q->count : s ? s->count : 0;
            if (n > 0) instances.assign(n, glm::dmat4(1.0));
            for (size_t i = 0; i < n; ++i) {
                float v[4] = {0, 0, 0, 1};
                glm::dmat4 m(1.0);
                if (q && cgltf_accessor_read_float(q, i, v, 4))
                    m = glm::mat4_cast(glm::normalize(glm::dquat(v[3], v[0], v[1], v[2])));
                if (s && cgltf_accessor_read_float(s, i, v, 3))
                    for (int c = 0; c < 3; ++c) m[c] *= (double)v[c];
                if (t && cgltf_accessor_read_float(t, i, v, 3)) m[3] = glm::dvec4(v[0], v[1], v[2], 1.0);
                instances[i] = m;
            }
        }
        // Morph weights: the node's, else the mesh's defaults.
        const float* weights = node->weights_count ? node->weights : mesh.weights;
        const size_t nweights = node->weights_count ? node->weights_count : mesh.weights_count;
        for (const glm::dmat4& inst : instances) {
            const glm::dmat4 placed = world[nid] * inst;
            if (!skin && std::abs(glm::determinant(glm::dmat3(placed))) < 1e-18) {
                skipped_singular = true;
                continue;
            }
            soup.begin_object(); // one object per node instance
            for (size_t p = 0; p < mesh.primitives_count; ++p) {
                const cgltf_primitive& prim = mesh.primitives[p];
                if (prim.type != cgltf_primitive_type_triangles &&
                    prim.type != cgltf_primitive_type_triangle_strip &&
                    prim.type != cgltf_primitive_type_triangle_fan) {
                    skipped_lines = true;
                    continue;
                }
                const cgltf_accessor* pa = attribute(prim, cgltf_attribute_type_position);
                if (!pa) continue;
                if (!unpack_vec3(pa, &pos)) {
                    if (prim.has_draco_mesh_compression)
                        return fail("glTF uses Draco mesh compression, which Carbon cannot decode");
                    return fail("glTF position accessor cannot be read");
                }
                const size_t nv = pa->count;
                for (size_t k = 0; k < prim.targets_count && k < nweights; ++k) {
                    if (weights[k] == 0.0f) continue;
                    if (!unpack_vec3(target_attribute(prim.targets[k], cgltf_attribute_type_position), &tmp) ||
                        tmp.size() != pos.size())
                        continue;
                    for (size_t i = 0; i < pos.size(); ++i) pos[i] += weights[k] * tmp[i];
                }
                glm::dmat4 xf = frame * placed;
                const cgltf_accessor* ja = attribute(prim, cgltf_attribute_type_joints, 0);
                const cgltf_accessor* wa = attribute(prim, cgltf_attribute_type_weights, 0);
                if (skin && ja && wa) {
                    // The authored pose: every vertex through its joints'
                    // world and inverse bind matrices (up to eight weights).
                    tmp.assign(nv * 3, 0.0f);
                    for (int set = 0; set < 2 && ja && wa; ++set) {
                        for (size_t i = 0; i < nv; ++i) {
                            cgltf_uint js[4] = {0, 0, 0, 0};
                            float ws[4] = {0, 0, 0, 0};
                            cgltf_accessor_read_uint(ja, i, js, 4);
                            cgltf_accessor_read_float(wa, i, ws, 4);
                            const glm::dvec4 v(pos[3 * i], pos[3 * i + 1], pos[3 * i + 2], 1.0);
                            for (int k = 0; k < 4; ++k) {
                                if (ws[k] == 0.0f || js[k] >= joint.size()) continue;
                                const glm::dvec3 q = glm::dvec3(joint[js[k]] * v) * (double)ws[k];
                                for (int c = 0; c < 3; ++c) tmp[3 * i + (size_t)c] += (float)q[c];
                            }
                        }
                        ja = attribute(prim, cgltf_attribute_type_joints, 1);
                        wa = attribute(prim, cgltf_attribute_type_weights, 1);
                    }
                    pos.swap(tmp);
                    xf = frame;
                    posed = true;
                }
                // Indices, then the triangle list of a strip or a fan.
                idx.resize(prim.indices ? prim.indices->count : nv);
                if (prim.indices) {
                    if (cgltf_accessor_unpack_indices(prim.indices, idx.data(), sizeof(uint32_t), idx.size()) !=
                        idx.size())
                        for (size_t i = 0; i < idx.size(); ++i)
                            idx[i] = (uint32_t)cgltf_accessor_read_index(prim.indices, i);
                } else {
                    for (size_t i = 0; i < nv; ++i) idx[i] = (uint32_t)i;
                }
                tris.clear();
                if (prim.type == cgltf_primitive_type_triangles) {
                    tris.assign(idx.begin(), idx.begin() + (long)(idx.size() / 3 * 3));
                } else if (prim.type == cgltf_primitive_type_triangle_strip) {
                    for (size_t i = 0; i + 2 < idx.size(); ++i) {
                        const size_t odd = i % 2;
                        tris.insert(tris.end(), {idx[i], idx[i + 1 + odd], idx[i + 2 - odd]});
                    }
                } else {
                    for (size_t i = 0; i + 2 < idx.size(); ++i)
                        tris.insert(tris.end(), {idx[i + 1], idx[i + 2], idx[0]});
                }
                const uint8_t mat =
                    prim.material ? (uint8_t)material_id[cgltf_material_index(d, prim.material)] : 0;
                std::string why;
                if (!soup.add(
                        xf, nv,
                        [&](size_t i) { return glm::dvec3(pos[3 * i], pos[3 * i + 1], pos[3 * i + 2]); },
                        tris.data(), tris.size() / 3, nullptr, mat, &why))
                    return fail(why);
            }
        }
    }
    if (soup.triangles() == 0) return fail("No static triangle geometry");
    if (skipped_lines) note.fact("POINTS AND LINES SKIPPED");
    if (skipped_singular) note.fact("ZERO-SCALE NODES SKIPPED");
    if (posed) note.fact("SKINNED MESHES IN THEIR AUTHORED POSE");
    if (d->animations_count > 0) note.fact("ANIMATION IGNORED");
    *out = soup.finish();
    return true;
}

} // namespace photon
