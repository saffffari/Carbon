// COLLADA 1.4 / 1.5 import (.dae) through pugixml: the instanced visual
// scene's node hierarchy (matrix / translate / rotate / scale / lookat, in
// document order), instance_node, skin controllers in their bind shape,
// triangles / polylist / polygons / trifans / tristrips, and the
// profile_COMMON effects (lambert / phong / blinn / constant: diffuse colour
// or texture mean, emission, specular and shininess as roughness,
// transparent / transparency as opacity) bound through bind_material.
// <unit meter> (default one metre) and <up_axis> (default Y_UP) convert to
// Carbon's millimetres with +Z up.
#include "mesh_import.hpp"

#include <pugixml.hpp>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace photon {

namespace {

using XNode = pugi::xml_node;

// Whitespace-separated numbers, parsed in place.
template <class T>
void numbers(const char* s, std::vector<T>* out) {
    out->clear();
    if (!s) return;
    const char* end = s + std::strlen(s);
    while (s < end) {
        while (s < end && (unsigned char)*s <= ' ') ++s;
        if (s >= end) break;
        T v{};
        if (*s == '+') ++s;
        const auto [p, ec] = std::from_chars(s, end, v);
        if (ec != std::errc()) {
            // NaN / INF spellings and other junk: skip the token.
            while (s < end && (unsigned char)*s > ' ') ++s;
            out->push_back(T{});
            continue;
        }
        out->push_back(v);
        s = p;
    }
}

std::string strip_hash(const char* url) {
    if (!url) return {};
    return url[0] == '#' ? std::string(url + 1) : std::string(url);
}

const char* local_name(const char* n) {
    const char* c = std::strchr(n, ':');
    return c ? c + 1 : n;
}

XNode child(XNode n, const char* name) {
    for (XNode c = n.first_child(); c; c = c.next_sibling())
        if (std::strcmp(local_name(c.name()), name) == 0) return c;
    return {};
}

struct Effect {
    std::string model;          // lambert / phong / blinn / constant
    glm::vec4 diffuse{0.8f, 0.8f, 0.8f, 1.0f};
    glm::vec3 emission{0.0f};
    glm::vec3 specular{0.0f};
    bool has_specular = false;
    float shininess = -1.0f;
    std::string diffuse_image;  // resolved path; "" = none
    std::string diffuse_label;  // as the file names it
    std::string emission_image;
    float opacity = 1.0f;
};

struct Primitive {
    std::string symbol;            // material symbol
    std::vector<uint32_t> tris;    // indices into Geometry::pos
};

struct Geometry {
    bool parsed = false, ok = false;
    std::vector<double> pos;       // xyz
    std::vector<Primitive> prims;
};

struct Instance {
    glm::dmat4 world;
    XNode geometry;
    std::map<std::string, std::string> bind; // symbol -> material id
};

class Reader {
public:
    explicit Reader(const std::string& path) : path_(path), dir_(std::filesystem::path(path).parent_path().string()) {}

    bool run(ImportSoup* out, std::string* err) {
        auto fail = [&](const std::string& why) {
            if (err) *err = why;
            return false;
        };
        const pugi::xml_parse_result pr = doc_.load_file(path_.c_str(), pugi::parse_default, pugi::encoding_auto);
        if (!pr) return fail(std::string("COLLADA: ") + pr.description());
        XNode root = doc_.document_element();
        if (std::strcmp(local_name(root.name()), "COLLADA") != 0) return fail("Not a COLLADA document");
        index(root);

        // Units and axes of the document.
        double meter = 1.0; // the spec's default
        UpAxis up = UpAxis::Y;
        if (XNode asset = child(root, "asset")) {
            if (XNode unit = child(asset, "unit")) {
                const double m = unit.attribute("meter").as_double(1.0);
                if (std::isfinite(m) && m > 0.0) meter = m;
            }
            if (XNode axis = child(asset, "up_axis")) {
                const std::string a = axis.text().get();
                if (a.find("Z_UP") != std::string::npos) up = UpAxis::Z;
                else if (a.find("X_UP") != std::string::npos) up = UpAxis::X;
            }
        }
        frame_ = to_carbon_frame(meter * 1000.0, up);

        // The scene: the instanced visual scene, else the first one.
        XNode vs;
        if (XNode scene = child(root, "scene"))
            if (XNode ivs = child(scene, "instance_visual_scene")) vs = byid(ivs.attribute("url").value());
        if (!vs)
            if (XNode lib = child(root, "library_visual_scenes")) vs = child(lib, "visual_scene");
        if (!vs) return fail("COLLADA has no visual scene");
        for (XNode n = vs.first_child(); n; n = n.next_sibling())
            if (std::strcmp(local_name(n.name()), "node") == 0) walk(n, glm::dmat4(1.0), 0);

        // Materials the instances bind, built once each.
        std::vector<XNode> used;
        std::set<void*> seen;
        for (const Instance& in : instances_)
            for (const auto& [symbol, target] : in.bind) {
                (void)symbol;
                XNode m = byid(target.c_str());
                if (m && seen.insert(m.internal_object()).second) used.push_back(m);
            }
        // Primitives naming a material directly (no bind_material) too.
        for (const Instance& in : instances_)
            if (Geometry* g = geometry(in.geometry))
                for (const Primitive& p : g->prims)
                    if (!in.bind.count(p.symbol))
                        if (XNode m = material_named(p.symbol); m && seen.insert(m.internal_object()).second)
                            used.push_back(m);
        std::vector<Effect> effects;
        std::vector<TextureSource> sources;
        std::map<std::string, size_t> slot;
        for (XNode m : used) {
            effects.push_back(effect_of(m));
            for (const std::string* p : {&effects.back().diffuse_image, &effects.back().emission_image})
                if (!p->empty() && !slot.count(*p)) {
                    slot[*p] = sources.size();
                    sources.push_back({*p, {}});
                }
        }
        const std::vector<TextureMean> means = texture_means(sources);
        std::map<pugi::xml_node_struct*, uint8_t> material_id;
        std::set<std::string> reported, flattened;
        for (size_t i = 0; i < used.size(); ++i) {
            const Effect& e = effects[i];
            ImportedMaterial im;
            const char* name = used[i].attribute("name").value();
            im.name = *name ? name : used[i].attribute("id").value();
            glm::vec3 albedo = glm::vec3(e.diffuse);
            if (e.model == "constant") albedo = e.emission; // unlit: its colour is the emission
            if (!e.diffuse_image.empty()) {
                im.texture = e.diffuse_image;
                const TextureMean& t = means[slot[e.diffuse_image]];
                if (t.ok) {
                    albedo = t.color; // a diffuse map replaces the colour
                    im.texture_state = ImportedTexture::Flattened;
                    flattened.insert(e.diffuse_image);
                } else {
                    im.texture_state = ImportedTexture::Missing;
                    if (reported.insert(e.diffuse_label).second)
                        soup_.note().missing_textures.push_back(e.diffuse_label);
                }
            }
            glm::vec3 emission = e.model == "constant" ? glm::vec3(0.0f) : e.emission;
            if (!e.emission_image.empty() && means[slot[e.emission_image]].ok)
                emission = means[slot[e.emission_image]].color;
            im.albedo = glm::clamp(albedo, 0.0f, 1.0f);
            im.emission = glm::max(emission, 0.0f);
            // Roughness: no highlight (lambert, constant, black specular) is
            // fully rough; otherwise the Blinn-Phong exponent's equivalent.
            if (e.model == "lambert" || e.model == "constant" ||
                (e.has_specular && std::max({e.specular.x, e.specular.y, e.specular.z}) <= 1e-4f))
                im.roughness = 1.0f;
            else if (e.shininess >= 0.0f)
                im.roughness = std::clamp(std::sqrt(2.0f / (e.shininess + 2.0f)), 0.02f, 1.0f);
            im.metallic = 0.0f;
            im.opacity = std::clamp(e.opacity, 0.0f, 1.0f);
            material_id[used[i].internal_object()] = soup_.material(im);
        }
        soup_.note().flattened = (int)flattened.size();

        // Geometry, one object per node instance.
        size_t dropped = 0;
        std::vector<uint32_t> tris;
        std::vector<uint8_t> mats;
        for (const Instance& in : instances_) {
            Geometry* g = geometry(in.geometry);
            if (!g || !g->ok) continue;
            tris.clear();
            mats.clear();
            const size_t nv = g->pos.size() / 3;
            for (const Primitive& p : g->prims) {
                uint8_t mat = 0;
                XNode m;
                if (auto it = in.bind.find(p.symbol); it != in.bind.end()) m = byid(it->second.c_str());
                else m = material_named(p.symbol);
                if (m)
                    if (auto it = material_id.find(m.internal_object()); it != material_id.end()) mat = it->second;
                for (size_t t = 0; t + 2 < p.tris.size(); t += 3) {
                    if (p.tris[t] >= nv || p.tris[t + 1] >= nv || p.tris[t + 2] >= nv) {
                        ++dropped;
                        continue;
                    }
                    tris.insert(tris.end(), {p.tris[t], p.tris[t + 1], p.tris[t + 2]});
                    mats.push_back(mat);
                }
            }
            if (tris.empty()) continue;
            soup_.begin_object();
            std::string why;
            if (!soup_.add(
                    frame_ * in.world, nv,
                    [&](size_t i) { return glm::dvec3(g->pos[3 * i], g->pos[3 * i + 1], g->pos[3 * i + 2]); },
                    tris.data(), tris.size() / 3, mats.data(), 0, &why))
                return fail(why);
        }
        if (soup_.triangles() == 0) return fail("COLLADA has no triangle geometry in its scene");
        if (dropped) soup_.note().fact(std::to_string(dropped) + " TRIANGLES WITH BAD INDICES SKIPPED");
        if (lines_) soup_.note().fact("LINES SKIPPED");
        if (child(root, "library_animations")) soup_.note().fact("ANIMATION IGNORED");
        *out = soup_.finish();
        return true;
    }

private:
    void index(XNode n) {
        // Every element with an id, in one pass (an explicit stack: deep
        // documents must not exhaust the call stack).
        std::vector<XNode> stack{n};
        while (!stack.empty()) {
            XNode e = stack.back();
            stack.pop_back();
            if (const char* id = e.attribute("id").value(); *id) ids_.emplace(id, e);
            for (XNode c = e.first_child(); c; c = c.next_sibling())
                if (c.type() == pugi::node_element) stack.push_back(c);
        }
    }

    XNode byid(const char* url) const {
        const std::string id = strip_hash(url);
        auto it = ids_.find(id);
        return it == ids_.end() ? XNode() : it->second;
    }

    // A primitive's material symbol read as a material id or name, for
    // exporters that write no bind_material.
    XNode material_named(const std::string& symbol) {
        if (symbol.empty()) return {};
        if (auto it = named_.find(symbol); it != named_.end()) return it->second;
        XNode found;
        XNode m = byid(symbol.c_str());
        if (m && std::strcmp(local_name(m.name()), "material") == 0) found = m;
        else if (XNode lib = child(doc_.document_element(), "library_materials"))
            for (XNode c = lib.first_child(); c && !found; c = c.next_sibling())
                if (symbol == c.attribute("name").value()) found = c;
        named_[symbol] = found;
        return found;
    }

    static glm::dmat4 transform_of(XNode e, std::vector<double>& v) {
        const char* name = local_name(e.name());
        numbers(e.text().get(), &v);
        glm::dmat4 m(1.0);
        if (std::strcmp(name, "matrix") == 0 && v.size() >= 16) {
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c) m[c][r] = v[(size_t)(r * 4 + c)]; // row-major in the file
        } else if (std::strcmp(name, "translate") == 0 && v.size() >= 3) {
            m = glm::translate(m, glm::dvec3(v[0], v[1], v[2]));
        } else if (std::strcmp(name, "rotate") == 0 && v.size() >= 4) {
            const glm::dvec3 axis(v[0], v[1], v[2]);
            if (glm::length(axis) > 1e-12) m = glm::rotate(m, glm::radians(v[3]), glm::normalize(axis));
        } else if (std::strcmp(name, "scale") == 0 && v.size() >= 3) {
            m = glm::scale(m, glm::dvec3(v[0], v[1], v[2]));
        } else if (std::strcmp(name, "lookat") == 0 && v.size() >= 9) {
            const glm::dvec3 eye(v[0], v[1], v[2]), at(v[3], v[4], v[5]), up(v[6], v[7], v[8]);
            if (glm::length(at - eye) > 1e-12 && glm::length(glm::cross(at - eye, up)) > 1e-12)
                m = glm::inverse(glm::lookAt(eye, at, up));
        }
        return m;
    }

    static bool is_transform(const char* n) {
        return !std::strcmp(n, "matrix") || !std::strcmp(n, "translate") || !std::strcmp(n, "rotate") ||
               !std::strcmp(n, "scale") || !std::strcmp(n, "lookat") || !std::strcmp(n, "skew");
    }

    static std::map<std::string, std::string> bindings(XNode instance) {
        std::map<std::string, std::string> out;
        if (XNode bm = child(instance, "bind_material"))
            if (XNode tc = child(bm, "technique_common"))
                for (XNode im = tc.first_child(); im; im = im.next_sibling())
                    if (std::strcmp(local_name(im.name()), "instance_material") == 0)
                        out[im.attribute("symbol").value()] = strip_hash(im.attribute("target").value());
        return out;
    }

    void walk(XNode node, const glm::dmat4& parent, int depth) {
        if (depth > 256 || !active_.insert(node.internal_object()).second) return; // cycles
        glm::dmat4 world = parent;
        std::vector<double> v;
        for (XNode c = node.first_child(); c; c = c.next_sibling())
            if (is_transform(local_name(c.name()))) world = world * transform_of(c, v);
        for (XNode c = node.first_child(); c; c = c.next_sibling()) {
            const char* name = local_name(c.name());
            if (!std::strcmp(name, "instance_geometry")) {
                if (XNode g = byid(c.attribute("url").value()))
                    instances_.push_back({world, g, bindings(c)});
            } else if (!std::strcmp(name, "instance_controller")) {
                // A skin in its bind shape, a morph as its base mesh.
                XNode ctrl = byid(c.attribute("url").value());
                glm::dmat4 bind_shape(1.0);
                XNode geom;
                for (int hop = 0; ctrl && hop < 8 && !geom; ++hop) {
                    XNode skin = child(ctrl, "skin"), morph = child(ctrl, "morph");
                    XNode src = skin ? skin : morph;
                    if (!src) break;
                    if (skin)
                        if (XNode bsm = child(skin, "bind_shape_matrix"))
                            bind_shape = transform_of_matrix(bsm, v) * bind_shape;
                    XNode target = byid(src.attribute("source").value());
                    if (target && std::strcmp(local_name(target.name()), "geometry") == 0) geom = target;
                    else ctrl = target;
                }
                if (geom) instances_.push_back({world * bind_shape, geom, bindings(c)});
            } else if (!std::strcmp(name, "instance_node")) {
                if (XNode n = byid(c.attribute("url").value())) walk(n, world, depth + 1);
            } else if (!std::strcmp(name, "node")) {
                walk(c, world, depth + 1);
            }
        }
        active_.erase(node.internal_object());
    }

    static glm::dmat4 transform_of_matrix(XNode e, std::vector<double>& v) {
        numbers(e.text().get(), &v);
        glm::dmat4 m(1.0);
        if (v.size() >= 16)
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c) m[c][r] = v[(size_t)(r * 4 + c)];
        return m;
    }

    // Positions of a <source>: its float_array through the accessor's
    // stride and offset, the first three params as xyz.
    bool source_positions(XNode src, std::vector<double>* out) {
        out->clear();
        XNode arr = child(src, "float_array");
        XNode acc;
        if (XNode tc = child(src, "technique_common")) acc = child(tc, "accessor");
        if (!arr && acc) {
            XNode a = byid(acc.attribute("source").value());
            if (a && std::strcmp(local_name(a.name()), "float_array") == 0) arr = a;
        }
        if (!arr) return false;
        std::vector<double> data;
        numbers(arr.text().get(), &data);
        size_t stride = 3, offset = 0, count = data.size() / 3;
        if (acc) {
            stride = std::max<size_t>(1, acc.attribute("stride").as_ullong(1));
            offset = acc.attribute("offset").as_ullong(0);
            count = acc.attribute("count").as_ullong(0);
            if (count == 0 && stride) count = (data.size() - std::min(offset, data.size())) / stride;
        }
        if (stride < 3) return false;
        count = std::min(count, offset < data.size() ? (data.size() - offset) / stride : 0);
        out->resize(count * 3);
        for (size_t i = 0; i < count; ++i)
            for (size_t k = 0; k < 3; ++k) (*out)[3 * i + k] = data[offset + i * stride + k];
        return true;
    }

    Geometry* geometry(XNode g) {
        if (!g) return nullptr;
        Geometry& geo = geometries_[g.internal_object()];
        if (geo.parsed) return &geo;
        geo.parsed = true;
        XNode mesh = child(g, "mesh");
        if (!mesh) mesh = child(g, "convex_mesh");
        if (!mesh) return &geo;
        // Positions by source id, appended as primitives first use them.
        std::map<std::string, uint32_t> base;
        auto positions_of = [&](const std::string& source_id, uint32_t* out_base) {
            if (auto it = base.find(source_id); it != base.end()) {
                *out_base = it->second;
                return true;
            }
            XNode src = byid(source_id.c_str());
            std::vector<double> p;
            if (!src || !source_positions(src, &p)) return false;
            *out_base = (uint32_t)(geo.pos.size() / 3);
            base[source_id] = *out_base;
            geo.pos.insert(geo.pos.end(), p.begin(), p.end());
            return true;
        };
        std::vector<uint32_t> ints, counts;
        for (XNode prim = mesh.first_child(); prim; prim = prim.next_sibling()) {
            const char* kind = local_name(prim.name());
            const bool tri = !std::strcmp(kind, "triangles"), poly = !std::strcmp(kind, "polylist"),
                       polygons = !std::strcmp(kind, "polygons"), fans = !std::strcmp(kind, "trifans"),
                       strips = !std::strcmp(kind, "tristrips");
            if (!std::strcmp(kind, "lines") || !std::strcmp(kind, "linestrips")) lines_ = true;
            if (!(tri || poly || polygons || fans || strips)) continue;
            // The vertex stride in <p> and where the position index sits.
            size_t stride = 0, voff = 0;
            std::string pos_source;
            for (XNode in = prim.first_child(); in; in = in.next_sibling()) {
                if (std::strcmp(local_name(in.name()), "input") != 0) continue;
                const size_t off = in.attribute("offset").as_ullong(0);
                stride = std::max(stride, off + 1);
                const std::string sem = in.attribute("semantic").value();
                if (sem == "VERTEX") {
                    voff = off;
                    XNode verts = byid(in.attribute("source").value());
                    for (XNode vi = verts.first_child(); vi; vi = vi.next_sibling())
                        if (std::strcmp(local_name(vi.name()), "input") == 0 &&
                            std::string(vi.attribute("semantic").value()) == "POSITION")
                            pos_source = strip_hash(vi.attribute("source").value());
                } else if (sem == "POSITION" && pos_source.empty()) {
                    voff = off;
                    pos_source = strip_hash(in.attribute("source").value());
                }
            }
            uint32_t pbase = 0;
            if (stride == 0 || pos_source.empty() || !positions_of(pos_source, &pbase)) continue;
            Primitive out;
            out.symbol = prim.attribute("material").value();
            auto corner = [&](size_t c) { return pbase + ints[c * stride + voff]; };
            auto add_polygon = [&](size_t first, size_t n) {
                for (size_t k = 2; k < n; ++k) // fan, like OBJ faces
                    out.tris.insert(out.tris.end(), {corner(first), corner(first + k - 1), corner(first + k)});
            };
            if (tri || poly) {
                numbers(child(prim, "p").text().get(), &ints);
                const size_t corners = ints.size() / stride;
                if (tri) {
                    for (size_t c = 0; c + 3 <= corners; c += 3) add_polygon(c, 3);
                } else {
                    numbers(child(prim, "vcount").text().get(), &counts);
                    size_t c = 0;
                    for (uint32_t n : counts) {
                        if (c + n > corners) break;
                        add_polygon(c, n);
                        c += n;
                    }
                }
            } else {
                // One <p> per polygon, fan or strip (<ph>: its outer <p>).
                for (XNode p = prim.first_child(); p; p = p.next_sibling()) {
                    const char* pn = local_name(p.name());
                    XNode list = !std::strcmp(pn, "p") ? p : !std::strcmp(pn, "ph") ? child(p, "p") : XNode();
                    if (!list) continue;
                    numbers(list.text().get(), &ints);
                    const size_t n = ints.size() / stride;
                    if (polygons || fans) add_polygon(0, n);
                    else
                        for (size_t k = 0; k + 2 < n; ++k) {
                            const bool odd = k % 2;
                            out.tris.insert(out.tris.end(),
                                            {corner(k), corner(k + 1 + odd), corner(k + 2 - odd)});
                        }
                }
            }
            if (!out.tris.empty()) geo.prims.push_back(std::move(out));
        }
        geo.ok = !geo.prims.empty();
        return &geo;
    }

    // An image's file, resolved beside the document.
    std::string image_path(XNode image, std::string* label) {
        XNode init = child(image, "init_from");
        if (!init) return {};
        std::string ref = init.text().get();
        if (XNode r = child(init, "ref")) ref = r.text().get(); // COLLADA 1.5
        ref.erase(0, ref.find_first_not_of(" \t\r\n"));
        ref.erase(ref.find_last_not_of(" \t\r\n") + 1);
        if (ref.empty()) return {};
        *label = ref;
        return resolve_asset(dir_, ref);
    }

    // A <texture texture="..."> reference: a sampler newparam (through its
    // surface), or an image id directly.
    std::string texture_path(XNode tex, XNode profile, std::string* label) {
        const std::string ref = tex.attribute("texture").value();
        std::map<std::string, XNode> params;
        for (XNode scope : {profile, child(profile, "technique")})
            for (XNode np = scope.first_child(); np; np = np.next_sibling())
                if (std::strcmp(local_name(np.name()), "newparam") == 0)
                    params[np.attribute("sid").value()] = np;
        std::string name = ref;
        for (int hop = 0; hop < 4; ++hop) {
            auto it = params.find(name);
            if (it == params.end()) break;
            XNode np = it->second;
            if (XNode s = child(np, "sampler2D")) {
                if (XNode src = child(s, "source")) name = src.text().get();
                else if (XNode ii = child(s, "instance_image")) name = strip_hash(ii.attribute("url").value());
                else break;
            } else if (XNode surf = child(np, "surface")) {
                if (XNode init = child(surf, "init_from")) name = init.text().get();
                else break;
            } else {
                break;
            }
        }
        XNode image = byid(name.c_str());
        if (!image || std::strcmp(local_name(image.name()), "image") != 0) return {};
        return image_path(image, label);
    }

    static bool color_of(XNode slot, glm::vec4* out) {
        XNode c = child(slot, "color");
        if (!c) return false;
        std::vector<float> v;
        numbers(c.text().get(), &v);
        if (v.size() < 3) return false;
        *out = glm::vec4(v[0], v[1], v[2], v.size() > 3 ? v[3] : 1.0f);
        return true;
    }

    static bool float_of(XNode slot, float* out) {
        XNode f = child(slot, "float");
        if (!f) return false;
        *out = f.text().as_float(*out);
        return std::isfinite(*out);
    }

    Effect effect_of(XNode material) {
        Effect e;
        XNode ie = child(material, "instance_effect");
        XNode effect = ie ? byid(ie.attribute("url").value()) : XNode();
        XNode profile = effect ? child(effect, "profile_COMMON") : XNode();
        XNode technique = profile ? child(profile, "technique") : XNode();
        XNode shader;
        for (const char* m : {"phong", "blinn", "lambert", "constant"})
            if ((shader = child(technique, m))) {
                e.model = m;
                break;
            }
        if (!shader) return e;
        glm::vec4 c;
        if (XNode d = child(shader, "diffuse")) {
            if (color_of(d, &c)) e.diffuse = c;
            if (XNode t = child(d, "texture")) e.diffuse_image = texture_path(t, profile, &e.diffuse_label);
        }
        if (XNode em = child(shader, "emission")) {
            if (color_of(em, &c)) e.emission = glm::vec3(c);
            std::string label;
            if (XNode t = child(em, "texture")) e.emission_image = texture_path(t, profile, &label);
        }
        if (XNode sp = child(shader, "specular"))
            if (color_of(sp, &c)) {
                e.specular = glm::vec3(c);
                e.has_specular = true;
            }
        if (XNode sh = child(shader, "shininess")) float_of(sh, &e.shininess);
        // Opacity from <transparent> (its opaque mode) and <transparency>.
        float transparency = 1.0f;
        if (XNode tr = child(shader, "transparency")) float_of(tr, &transparency);
        if (XNode tp = child(shader, "transparent")) {
            glm::vec4 t(0.0f, 0.0f, 0.0f, 1.0f);
            color_of(tp, &t);
            const std::string mode = tp.attribute("opaque").as_string("A_ONE");
            const float lum = 0.2126f * t.r + 0.7152f * t.g + 0.0722f * t.b;
            if (mode == "RGB_ZERO") e.opacity = 1.0f - lum * transparency;
            else if (mode == "RGB_ONE") e.opacity = lum * transparency;
            else if (mode == "A_ZERO") e.opacity = 1.0f - t.a * transparency;
            else e.opacity = t.a * transparency;
        }
        return e;
    }

    std::string path_, dir_;
    pugi::xml_document doc_;
    std::unordered_map<std::string, XNode> ids_;
    std::unordered_map<std::string, XNode> named_;
    std::set<void*> active_;
    std::vector<Instance> instances_;
    std::unordered_map<void*, Geometry> geometries_;
    glm::dmat4 frame_{1.0};
    SoupBuilder soup_;
    bool lines_ = false;
};

} // namespace

bool load_collada(const std::string& path, ImportSoup* out, std::string* err) {
    Reader r(path);
    return r.run(out, err);
}

} // namespace photon
