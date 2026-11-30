// 3MF import (.3mf) through miniz (the package) and pugixml (the model):
// mesh objects, components (including production-extension parts in other
// model files of the package), build items with their transforms, and the
// materials extension's property groups: basematerials (named materials),
// colorgroup colours (per vertex, averaged per triangle and binned through
// the colour palette), texture2dgroup (the texture's mean) and
// compositematerials (blended base colours). The model's unit attribute
// (micron .. meter, default millimeter) converts exactly; 3MF is +Z up.
#include "mesh_import.hpp"

#include <miniz.h>
#include <pugixml.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace photon {

namespace {

using XNode = pugi::xml_node;

const char* local_name(const char* n) {
    const char* c = std::strchr(n, ':');
    return c ? c + 1 : n;
}

bool named(XNode n, const char* name) { return std::strcmp(local_name(n.name()), name) == 0; }

XNode child(XNode n, const char* name) {
    for (XNode c = n.first_child(); c; c = c.next_sibling())
        if (named(c, name)) return c;
    return {};
}

// An attribute by local name (namespace prefixes vary between writers).
pugi::xml_attribute attr(XNode n, const char* name) {
    for (pugi::xml_attribute a = n.first_attribute(); a; a = a.next_attribute())
        if (std::strcmp(local_name(a.name()), name) == 0) return a;
    return {};
}

// "#RRGGBB" or "#RRGGBBAA" (sRGB) -> linear rgb + alpha.
bool parse_color(const char* s, glm::vec4* out) {
    if (!s || s[0] != '#') return false;
    const size_t n = std::strlen(s + 1);
    if (n != 6 && n != 8) return false;
    unsigned v[4] = {0, 0, 0, 255};
    for (size_t i = 0; i < n / 2; ++i) {
        char hex[3] = {s[1 + 2 * i], s[2 + 2 * i], 0};
        char* end = nullptr;
        v[i] = (unsigned)std::strtoul(hex, &end, 16);
        if (end != hex + 2) return false;
    }
    *out = glm::vec4(srgb8_to_linear((uint8_t)v[0]), srgb8_to_linear((uint8_t)v[1]),
                     srgb8_to_linear((uint8_t)v[2]), v[3] / 255.0f);
    return true;
}

// 3MF transforms are 3 x 4, row vectors: "m00 m01 m02 m10 ... m30 m31 m32";
// each triple is one column of the column-vector matrix.
glm::dmat4 parse_transform(const char* s) {
    glm::dmat4 m(1.0);
    if (!s || !*s) return m;
    double v[12];
    int n = 0;
    const char* p = s;
    while (n < 12) {
        char* end = nullptr;
        const double x = std::strtod(p, &end);
        if (end == p) break;
        v[n++] = x;
        p = end;
    }
    if (n != 12) return m;
    for (int j = 0; j < 4; ++j) m[j] = glm::dvec4(v[3 * j], v[3 * j + 1], v[3 * j + 2], j == 3 ? 1.0 : 0.0);
    return m;
}

class Package {
public:
    ~Package() {
        if (open_) mz_zip_reader_end(&zip_);
    }
    bool open(const std::string& path) {
        std::memset(&zip_, 0, sizeof zip_);
        open_ = mz_zip_reader_init_file(&zip_, path.c_str(), 0);
        return open_;
    }
    bool read(std::string name, std::string* out) {
        while (!name.empty() && name.front() == '/') name.erase(0, 1);
        const int index = mz_zip_reader_locate_file(&zip_, name.c_str(), nullptr, 0);
        if (index < 0) return false;
        size_t size = 0;
        void* p = mz_zip_reader_extract_to_heap(&zip_, (mz_uint)index, &size, 0);
        if (!p) return false;
        out->assign(static_cast<const char*>(p), size);
        mz_free(p);
        return true;
    }

private:
    mz_zip_archive zip_{};
    bool open_ = false;
};

struct Object {
    std::string name;
    std::vector<double> pos;     // xyz
    std::vector<uint32_t> tris;
    std::vector<int32_t> pid, p1, p2, p3; // per triangle; -1 = unset
    int32_t obj_pid = -1, obj_pindex = -1;
    struct Component {
        std::string part; // the model part; "" = this one
        uint32_t id = 0;
        glm::dmat4 xf{1.0};
    };
    std::vector<Component> components;
    // Per triangle: a material id, or kBin | palette bin.
    std::vector<uint32_t> token;
    bool tokens_done = false;
};

constexpr uint32_t kBin = 0x80000000u;

struct Part {
    pugi::xml_document doc;
    std::string unit;
    std::map<uint32_t, Object> objects;
    std::map<uint32_t, std::vector<std::pair<std::string, glm::vec4>>> bases; // name, linear rgba
    std::map<uint32_t, std::vector<glm::vec4>> colors;
    std::map<uint32_t, std::string> texture_paths;  // texture2d id -> package path
    std::map<uint32_t, uint32_t> texture_groups;    // texture2dgroup id -> texture2d id
    struct Composite {
        uint32_t base = 0;
        std::vector<uint32_t> indices;
        std::vector<std::vector<double>> mixes;
    };
    std::map<uint32_t, Composite> composites;
    std::map<uint32_t, std::vector<uint32_t>> multis; // multiproperties id -> pids
    std::map<uint32_t, std::vector<std::vector<uint32_t>>> multi_indices;
};

class Reader {
public:
    bool run(const std::string& path, ImportSoup* out, std::string* err) {
        auto fail = [&](const std::string& why) {
            if (err) *err = why;
            return false;
        };
        if (!pkg_.open(path)) return fail("3MF: not a readable package");
        // The root model part from the package relationships.
        std::string root = "3D/3dmodel.model", rels;
        if (pkg_.read("_rels/.rels", &rels)) {
            pugi::xml_document rd;
            if (rd.load_buffer(rels.data(), rels.size()))
                for (XNode r = rd.document_element().first_child(); r; r = r.next_sibling())
                    if (std::string(r.attribute("Type").value()).find("/3dmodel") != std::string::npos) {
                        root = r.attribute("Target").value();
                        break;
                    }
        }
        Part* main = part(root);
        if (!main) return fail("3MF: model part " + root + " not found or not XML");
        double mm = 1.0;
        if (!main->unit.empty()) {
            mm = mm_per_unit_named(main->unit);
            if (mm <= 0.0) return fail("3MF: unknown unit " + main->unit);
        }
        const glm::dmat4 frame = to_carbon_frame(mm, UpAxis::Z);

        // The build: each item an object instance; no build, every object.
        struct Item {
            std::string part;
            uint32_t id;
            glm::dmat4 xf;
        };
        std::vector<Item> items;
        if (XNode build = child(main->doc.document_element(), "build")) {
            for (XNode it = build.first_child(); it; it = it.next_sibling())
                if (named(it, "item"))
                    items.push_back({attr(it, "path").value(), attr(it, "objectid").as_uint(),
                                     parse_transform(attr(it, "transform").value())});
        }
        if (items.empty())
            for (const auto& [id, obj] : main->objects)
                if (!obj.tris.empty()) items.push_back({"", id, glm::dmat4(1.0)});

        // First pass: every reachable object's triangle properties to
        // material tokens (named materials interned, colours binned).
        for (const Item& it : items) visit(it.part.empty() ? root : it.part, it.id, glm::dmat4(1.0), 0, nullptr);
        const std::vector<uint8_t> bin_ids = palette_.resolve(soup_.table(), &soup_.note().folded);

        // Second pass: the geometry, one object per build item.
        for (const Item& it : items) {
            soup_.begin_object();
            Emit e{frame * it.xf, &bin_ids, {}, {}};
            if (!visit(it.part.empty() ? root : it.part, it.id, glm::dmat4(1.0), 0, &e)) return fail(e.err);
        }
        if (soup_.triangles() == 0) return fail("3MF has no mesh in its build");
        *out = soup_.finish();
        return true;
    }

private:
    struct Emit {
        glm::dmat4 frame;
        const std::vector<uint8_t>* bins;
        std::string err;
        std::vector<uint8_t> mats;
    };

    Part* part(std::string name) {
        while (!name.empty() && name.front() == '/') name.erase(0, 1);
        if (auto it = parts_.find(name); it != parts_.end()) return it->second.get();
        auto p = std::make_unique<Part>();
        std::string xml;
        Part* raw = nullptr;
        if (pkg_.read(name, &xml) && p->doc.load_buffer(xml.data(), xml.size())) {
            raw = p.get();
            parse(*raw, name);
        }
        parts_[name] = raw ? std::move(p) : nullptr;
        return raw;
    }

    void parse(Part& p, const std::string& name) {
        XNode model = p.doc.document_element();
        p.unit = model.attribute("unit").value();
        XNode res = child(model, "resources");
        for (XNode r = res.first_child(); r; r = r.next_sibling()) {
            const uint32_t id = attr(r, "id").as_uint();
            if (named(r, "basematerials")) {
                auto& v = p.bases[id];
                for (XNode b = r.first_child(); b; b = b.next_sibling()) {
                    glm::vec4 c(0.8f, 0.8f, 0.8f, 1.0f);
                    parse_color(attr(b, "displaycolor").value(), &c);
                    v.push_back({attr(b, "name").value(), c});
                }
            } else if (named(r, "colorgroup")) {
                auto& v = p.colors[id];
                for (XNode c = r.first_child(); c; c = c.next_sibling()) {
                    glm::vec4 col(0.8f, 0.8f, 0.8f, 1.0f);
                    parse_color(attr(c, "color").value(), &col);
                    v.push_back(col);
                }
            } else if (named(r, "texture2d")) {
                p.texture_paths[id] = attr(r, "path").value();
            } else if (named(r, "texture2dgroup")) {
                p.texture_groups[id] = attr(r, "texid").as_uint();
            } else if (named(r, "compositematerials")) {
                Part::Composite& c = p.composites[id];
                c.base = attr(r, "matid").as_uint();
                for (const char* s = attr(r, "matindices").value(); *s;) {
                    char* end = nullptr;
                    const unsigned long v = std::strtoul(s, &end, 10);
                    if (end == s) break;
                    c.indices.push_back((uint32_t)v);
                    s = end;
                }
                for (XNode m = r.first_child(); m; m = m.next_sibling()) {
                    std::vector<double> mix;
                    for (const char* s = attr(m, "values").value(); *s;) {
                        char* end = nullptr;
                        const double v = std::strtod(s, &end);
                        if (end == s) break;
                        mix.push_back(v);
                        s = end;
                    }
                    c.mixes.push_back(std::move(mix));
                }
            } else if (named(r, "multiproperties")) {
                auto& pids = p.multis[id];
                for (const char* s = attr(r, "pids").value(); *s;) {
                    char* end = nullptr;
                    const unsigned long v = std::strtoul(s, &end, 10);
                    if (end == s) break;
                    pids.push_back((uint32_t)v);
                    s = end;
                }
                auto& rows = p.multi_indices[id];
                for (XNode m = r.first_child(); m; m = m.next_sibling()) {
                    std::vector<uint32_t> row;
                    for (const char* s = attr(m, "pindices").value(); *s;) {
                        char* end = nullptr;
                        const unsigned long v = std::strtoul(s, &end, 10);
                        if (end == s) break;
                        row.push_back((uint32_t)v);
                        s = end;
                    }
                    rows.push_back(std::move(row));
                }
            } else if (named(r, "object")) {
                Object& o = p.objects[id];
                o.name = attr(r, "name").value();
                o.obj_pid = attr(r, "pid") ? attr(r, "pid").as_int(-1) : -1;
                o.obj_pindex = attr(r, "pindex") ? attr(r, "pindex").as_int(-1) : -1;
                if (XNode mesh = child(r, "mesh")) {
                    for (XNode v = child(child(mesh, "vertices"), "vertex"); v; v = v.next_sibling()) {
                        o.pos.push_back(attr(v, "x").as_double());
                        o.pos.push_back(attr(v, "y").as_double());
                        o.pos.push_back(attr(v, "z").as_double());
                    }
                    for (XNode t = child(child(mesh, "triangles"), "triangle"); t; t = t.next_sibling()) {
                        o.tris.push_back(attr(t, "v1").as_uint());
                        o.tris.push_back(attr(t, "v2").as_uint());
                        o.tris.push_back(attr(t, "v3").as_uint());
                        auto opt = [&](const char* a) {
                            pugi::xml_attribute x = attr(t, a);
                            return x ? x.as_int(-1) : -1;
                        };
                        o.pid.push_back(opt("pid"));
                        o.p1.push_back(opt("p1"));
                        o.p2.push_back(opt("p2"));
                        o.p3.push_back(opt("p3"));
                    }
                }
                if (XNode comps = child(r, "components"))
                    for (XNode c = comps.first_child(); c; c = c.next_sibling())
                        if (named(c, "component"))
                            o.components.push_back({attr(c, "path").value(), attr(c, "objectid").as_uint(),
                                                    parse_transform(attr(c, "transform").value())});
            }
        }
        (void)name;
    }

    // The colour of one property (pid, index) of a part, for colour groups
    // and composites; false when the group holds no colour.
    bool color_of(Part& p, uint32_t pid, int32_t index, glm::vec4* out) {
        if (index < 0) return false;
        if (auto it = p.colors.find(pid); it != p.colors.end()) {
            if ((size_t)index >= it->second.size()) return false;
            *out = it->second[(size_t)index];
            return true;
        }
        if (auto it = p.bases.find(pid); it != p.bases.end()) {
            if ((size_t)index >= it->second.size()) return false;
            *out = it->second[(size_t)index].second;
            return true;
        }
        if (auto it = p.composites.find(pid); it != p.composites.end()) {
            const Part::Composite& c = it->second;
            auto base = p.bases.find(c.base);
            if (base == p.bases.end() || (size_t)index >= c.mixes.size()) return false;
            glm::dvec4 sum(0.0);
            double w = 0.0;
            for (size_t k = 0; k < c.mixes[(size_t)index].size() && k < c.indices.size(); ++k) {
                if (c.indices[k] >= base->second.size()) continue;
                sum += glm::dvec4(base->second[c.indices[k]].second) * c.mixes[(size_t)index][k];
                w += c.mixes[(size_t)index][k];
            }
            if (w <= 0.0) return false;
            *out = glm::vec4(sum / w);
            return true;
        }
        if (auto it = p.multis.find(pid); it != p.multis.end()) {
            // Multiproperties: the first layer that has a colour.
            const auto& rows = p.multi_indices[pid];
            if ((size_t)index >= rows.size()) return false;
            for (size_t k = 0; k < it->second.size() && k < rows[(size_t)index].size(); ++k)
                if (color_of(p, it->second[k], (int32_t)rows[(size_t)index][k], out)) return true;
        }
        return false;
    }

    // Material tokens of an object's triangles.
    void tokens(Part& p, const std::string& part_name, Object& o) {
        if (o.tokens_done) return;
        o.tokens_done = true;
        const size_t nt = o.tris.size() / 3;
        o.token.assign(nt, 0);
        for (size_t t = 0; t < nt; ++t) {
            const int32_t pid = o.pid[t] >= 0 ? o.pid[t] : o.obj_pid;
            if (pid < 0) continue;
            const int32_t i1 = o.p1[t] >= 0 ? o.p1[t] : o.obj_pindex;
            if (auto b = p.bases.find((uint32_t)pid); b != p.bases.end()) {
                if (i1 < 0 || (size_t)i1 >= b->second.size()) continue;
                const std::string key = part_name + "#" + std::to_string(pid) + "#" + std::to_string(i1);
                auto it = base_ids_.find(key);
                if (it == base_ids_.end()) {
                    ImportedMaterial m;
                    m.name = b->second[(size_t)i1].first.empty() ? "material " + std::to_string(i1)
                                                                  : b->second[(size_t)i1].first;
                    m.albedo = glm::clamp(glm::vec3(b->second[(size_t)i1].second), 0.0f, 1.0f);
                    m.opacity = b->second[(size_t)i1].second.a;
                    it = base_ids_.emplace(key, soup_.material(m)).first;
                }
                o.token[t] = it->second;
                continue;
            }
            if (auto g = p.texture_groups.find((uint32_t)pid); g != p.texture_groups.end()) {
                const std::string key = part_name + "#tex" + std::to_string(pid);
                auto it = base_ids_.find(key);
                if (it == base_ids_.end()) {
                    ImportedMaterial m;
                    const std::string tex = p.texture_paths[g->second];
                    m.name = "texture " + tex;
                    m.texture = tex;
                    std::string bytes;
                    TextureMean mean;
                    if (pkg_.read(tex, &bytes)) mean = texture_mean_memory(bytes.data(), bytes.size());
                    if (mean.ok) {
                        m.albedo = mean.color;
                        m.texture_state = ImportedTexture::Flattened;
                        ++soup_.note().flattened;
                    } else {
                        m.texture_state = ImportedTexture::Missing;
                        soup_.note().missing_textures.push_back(tex);
                    }
                    it = base_ids_.emplace(key, soup_.material(m)).first;
                }
                o.token[t] = it->second;
                continue;
            }
            // Colours: the corners' mean, binned.
            glm::vec4 c1, c2, c3;
            if (!color_of(p, (uint32_t)pid, i1, &c1)) continue;
            const int32_t i2 = o.p2[t] >= 0 ? o.p2[t] : i1, i3 = o.p3[t] >= 0 ? o.p3[t] : i1;
            if (!color_of(p, (uint32_t)pid, i2, &c2)) c2 = c1;
            if (!color_of(p, (uint32_t)pid, i3, &c3)) c3 = c1;
            o.token[t] = kBin | palette_.add(glm::vec3(c1 + c2 + c3) / 3.0f);
        }
    }

    // Walk an object and its components; with `emit`, add the geometry.
    bool visit(const std::string& part_name, uint32_t id, const glm::dmat4& xf, int depth, Emit* emit) {
        if (depth > 32) return true; // component cycles
        Part* p = part(part_name);
        if (!p) {
            if (emit) emit->err = "3MF: model part " + part_name + " not found";
            return !emit;
        }
        auto it = p->objects.find(id);
        if (it == p->objects.end()) return true;
        Object& o = it->second;
        std::string clean = part_name;
        while (!clean.empty() && clean.front() == '/') clean.erase(0, 1);
        if (!emit) {
            tokens(*p, clean, o);
        } else if (!o.tris.empty()) {
            tokens(*p, clean, o);
            emit->mats.resize(o.token.size());
            for (size_t t = 0; t < o.token.size(); ++t) {
                const uint32_t tok = o.token[t];
                emit->mats[t] = (tok & kBin) ? (*emit->bins)[tok & ~kBin] : (uint8_t)tok;
            }
            const size_t nv = o.pos.size() / 3;
            std::string why;
            if (!soup_.add(
                    emit->frame * xf, nv,
                    [&](size_t i) { return glm::dvec3(o.pos[3 * i], o.pos[3 * i + 1], o.pos[3 * i + 2]); },
                    o.tris.data(), o.tris.size() / 3, emit->mats.data(), 0, &why)) {
                emit->err = "3MF: " + why;
                return false;
            }
        }
        // Components may name objects of another model part (production
        // extension); their transform maps them into this object.
        const std::vector<Object::Component> comps = o.components;
        for (const Object::Component& c : comps)
            if (!visit(c.part.empty() ? clean : c.part, c.id, xf * c.xf, depth + 1, emit)) return false;
        return true;
    }

    Package pkg_;
    std::map<std::string, std::unique_ptr<Part>> parts_;
    std::unordered_map<std::string, uint8_t> base_ids_;
    ColorPalette palette_;
    SoupBuilder soup_;
};

} // namespace

bool load_3mf(const std::string& path, ImportSoup* out, std::string* err) {
    Reader r;
    return r.run(path, out, err);
}

} // namespace photon
