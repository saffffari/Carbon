#include "part_json.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>

namespace photon::sketch {

namespace {

using J = alu::JValue;

J num(double v) { return J::of(v); }
J vec3(const glm::dvec3& v) {
    J a = J::make_array();
    a.push(num(v.x));
    a.push(num(v.y));
    a.push(num(v.z));
    return a;
}

const char* kind_name(EntityKind k) {
    switch (k) {
        case EntityKind::Line: return "line";
        case EntityKind::Circle: return "circle";
        case EntityKind::Slot: return "slot";
        case EntityKind::Arc: return "arc";
        case EntityKind::Spline: return "spline";
    }
    return "line";
}

// Relations that store a number although they are not dimensions.
bool stores_value(RelationKind k) {
    return is_dimension(k) || k == RelationKind::Tangent || k == RelationKind::Fix;
}
const char* mode_name(FeatureMode m) {
    switch (m) {
        case FeatureMode::NewBody: return "new";
        case FeatureMode::Add: return "add";
        case FeatureMode::Cut: return "cut";
        case FeatureMode::Intersect: return "intersect";
    }
    return "new";
}
const char* plane_name(PlaneKind k) {
    switch (k) {
        case PlaneKind::Origin: return "origin";
        case PlaneKind::FeatureCap: return "cap";
        case PlaneKind::FeatureSide: return "side";
        case PlaneKind::Fixed: return "fixed";
    }
    return "origin";
}

} // namespace

alu::JValue sketch_to_json(const Sketch& s) {
    J o = J::make_object();
    J points = J::make_array();
    for (const Point& p : s.points) {
        if (p.id == kOrigin) continue;
        J row = J::make_array();
        row.push(num(p.id));
        row.push(num(p.p.x));
        row.push(num(p.p.y));
        points.push(std::move(row));
    }
    o.set("points", std::move(points));
    J entities = J::make_array();
    for (const Entity& e : s.entities) {
        J row = J::make_object();
        row.set("id", num(e.id));
        row.set("kind", J::of(kind_name(e.kind)));
        if (e.kind == EntityKind::Spline) {
            // Every fit point in order; a closed spline repeats its first.
            J pts = J::make_array();
            for (uint32_t p : e.pts) pts.push(num(p));
            row.set("pts", std::move(pts));
        } else {
            row.set("a", num(e.a));
            if (e.kind != EntityKind::Circle) row.set("b", num(e.b));
            if (e.kind == EntityKind::Arc) row.set("c", num(e.c)); // radius follows from a and c
        }
        if (e.kind == EntityKind::Circle) row.set("radius", num(e.size));
        if (e.kind == EntityKind::Slot) row.set("width", num(e.size));
        if (e.construction) row.set("construction", J::of(true));
        entities.push(std::move(row));
    }
    o.set("entities", std::move(entities));
    J relations = J::make_array();
    for (const Relation& r : s.relations) {
        J row = J::make_object();
        row.set("id", num(r.id));
        row.set("kind", J::of(relation_word(r.kind)));
        row.set("a", J::of(ref_label(s, r.a)));
        if (r.b.valid()) row.set("b", J::of(ref_label(s, r.b)));
        if (r.c.valid()) row.set("c", J::of(ref_label(s, r.c)));
        if (stores_value(r.kind)) row.set("value", num(r.value));
        if (r.kind == RelationKind::Fix || (r.kind == RelationKind::Tangent && r.value2 != 0.0))
            row.set("value2", num(r.value2));
        relations.push(std::move(row));
    }
    o.set("relations", std::move(relations));
    J next = J::make_array();
    next.push(num(s.next_point));
    next.push(num(s.next_entity));
    next.push(num(s.next_relation));
    o.set("next", std::move(next));
    return o;
}

namespace {

bool finite_number(const J* v, double* out) {
    if (!v || v->kind != J::Kind::Number || !std::isfinite(v->number)) return false;
    *out = v->number;
    return true;
}

bool id_number(const J* v, uint32_t* out) {
    double d = 0.0;
    if (!finite_number(v, &d) || d < 0.0 || d > 4294967294.0 || std::floor(d) != d)
        return false;
    *out = (uint32_t)d;
    return true;
}

bool read_vec3(const J* v, glm::dvec3* out) {
    if (!v || !v->is_array() || v->array.size() != 3) return false;
    for (int k = 0; k < 3; ++k)
        if (!finite_number(&v->array[(size_t)k], &(*out)[k])) return false;
    return true;
}

} // namespace

bool sketch_from_json(const alu::JValue& o, Sketch* out, std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    if (!o.is_object()) return fail("sketch must be an object");
    Sketch s;
    std::set<uint32_t> point_ids = {kOrigin}, entity_ids, relation_ids;
    const J* points = o.get("points");
    if (!points || !points->is_array() || points->array.size() > 100000)
        return fail("sketch.points must be an array");
    for (const J& row : points->array) {
        uint32_t id = 0;
        double x = 0.0, y = 0.0;
        if (!row.is_array() || row.array.size() != 3 || !id_number(&row.array[0], &id) ||
            !finite_number(&row.array[1], &x) || !finite_number(&row.array[2], &y))
            return fail("a sketch point must be [id, x, y]");
        if (id == kOrigin || !point_ids.insert(id).second) return fail("duplicate point id");
        s.points.push_back({id, {x, y}});
        s.next_point = std::max(s.next_point, id + 1);
    }
    const J* entities = o.get("entities");
    if (!entities || !entities->is_array() || entities->array.size() > 100000)
        return fail("sketch.entities must be an array");
    for (const J& row : entities->array) {
        if (!row.is_object()) return fail("a sketch entity must be an object");
        Entity e;
        const std::string kind = row.str("kind");
        if (kind == "line") e.kind = EntityKind::Line;
        else if (kind == "circle") e.kind = EntityKind::Circle;
        else if (kind == "slot") e.kind = EntityKind::Slot;
        else if (kind == "arc") e.kind = EntityKind::Arc;
        else if (kind == "spline") e.kind = EntityKind::Spline;
        else return fail("unknown entity kind \"" + kind + "\"");
        if (!id_number(row.get("id"), &e.id) || e.id == 0 || !entity_ids.insert(e.id).second)
            return fail("entity ids must be unique positive integers");
        if (e.kind == EntityKind::Spline) {
            const J* pts = row.get("pts");
            if (!pts || !pts->is_array() || pts->array.size() < 2 || pts->array.size() > 100000)
                return fail("a spline needs an array of at least two fit points");
            for (const J& p : pts->array) {
                uint32_t pid = 0;
                if (!id_number(&p, &pid) || !point_ids.count(pid))
                    return fail("spline names a missing point");
                if (!e.pts.empty() && e.pts.back() == pid)
                    return fail("spline repeats a fit point");
                e.pts.push_back(pid);
            }
            e.a = e.pts.front();
            e.b = e.pts.back();
            if (e.a == e.b && e.pts.size() < 4)
                return fail("a closed spline needs three distinct fit points");
        } else {
            if (!id_number(row.get("a"), &e.a) || !point_ids.count(e.a))
                return fail("entity names a missing point");
            if (e.kind != EntityKind::Circle) {
                if (!id_number(row.get("b"), &e.b) || !point_ids.count(e.b) || e.b == e.a)
                    return fail("entity names a missing second point");
            }
            if (e.kind == EntityKind::Arc) {
                if (!id_number(row.get("c"), &e.c) || !point_ids.count(e.c) || e.c == e.a ||
                    e.c == e.b)
                    return fail("arc names a missing centre");
                e.size = glm::length(s.at(e.a) - s.at(e.c)); // the solve below reconciles b
                if (!(e.size > 0.0)) return fail("arc radius must be positive");
            }
        }
        if (e.kind == EntityKind::Circle &&
            (!finite_number(row.get("radius"), &e.size) || !(e.size > 0.0)))
            return fail("circle radius must be positive");
        if (e.kind == EntityKind::Slot &&
            (!finite_number(row.get("width"), &e.size) || !(e.size > 0.0)))
            return fail("slot width must be positive");
        e.construction = row.flag("construction");
        s.entities.push_back(e);
        s.next_entity = std::max(s.next_entity, e.id + 1);
    }
    const J* relations = o.get("relations");
    if (!relations || !relations->is_array() || relations->array.size() > 100000)
        return fail("sketch.relations must be an array");
    for (const J& row : relations->array) {
        if (!row.is_object()) return fail("a relation must be an object");
        Relation r;
        if (!id_number(row.get("id"), &r.id) || r.id == 0 || !relation_ids.insert(r.id).second)
            return fail("relation ids must be unique positive integers");
        const std::string kind = row.str("kind");
        bool known = false;
        for (uint32_t k = 0; k <= (uint32_t)RelationKind::Collinear; ++k)
            if (kind == relation_word((RelationKind)k)) {
                r.kind = (RelationKind)k;
                known = true;
            }
        if (!known) return fail("unknown relation kind \"" + kind + "\"");
        if (!parse_ref(s, row.str("a"), &r.a)) return fail("relation names a missing entity");
        if (row.get("b") && !parse_ref(s, row.str("b"), &r.b))
            return fail("relation names a missing entity");
        if (row.get("c") && !parse_ref(s, row.str("c"), &r.c))
            return fail("relation names a missing entity");
        if (is_dimension(r.kind) && !finite_number(row.get("value"), &r.value))
            return fail("a dimension needs a finite value");
        if ((r.kind == RelationKind::Tangent || r.kind == RelationKind::Fix) &&
            ((row.get("value") && !finite_number(row.get("value"), &r.value)) ||
             (row.get("value2") && !finite_number(row.get("value2"), &r.value2))))
            return fail("relation " + std::to_string(r.id) + ": values must be finite");
        // Before arcs, a coincident between a point and a circle meant the
        // circle's centre; now it puts the point on the circle. A file solved
        // with the old meaning has the point at the centre, never on the rim:
        // name the centre point so it keeps meaning the same thing.
        if (r.kind == RelationKind::Coincident) {
            for (int side = 0; side < 2; ++side) {
                Ref& pt = side ? r.b : r.a;
                Ref& other = side ? r.a : r.b;
                const Entity* c = other.type == Ref::Type::Entity ? s.entity(other.id) : nullptr;
                if (pt.type != Ref::Type::Point || !c || c->kind != EntityKind::Circle) continue;
                if (glm::length(s.at(pt.id) - s.at(c->a)) < 0.5 * c->size && pt.id != c->a)
                    other = Ref::point(c->a);
            }
        }
        // A tangent written without its configuration takes it from the
        // stored geometry.
        if (r.kind == RelationKind::Tangent && r.value == 0.0) {
            Relation filled;
            if (!relation_for(s, RelationKind::Tangent, {r.a, r.b}, &filled))
                return fail("relation " + std::to_string(r.id) + ": tangent does not apply");
            r.value = filled.value;
            r.value2 = filled.value2;
        }
        std::string why;
        if (!s.check(r, &why)) return fail("relation " + std::to_string(r.id) + ": " + why);
        s.relations.push_back(r);
        s.next_relation = std::max(s.next_relation, r.id + 1);
    }
    if (const J* next = o.get("next")) {
        uint32_t np = 0, ne = 0, nr = 0;
        if (!next->is_array() || next->array.size() != 3 || !id_number(&next->array[0], &np) ||
            !id_number(&next->array[1], &ne) || !id_number(&next->array[2], &nr))
            return fail("sketch.next must be three ids");
        s.next_point = std::max(s.next_point, np);
        s.next_entity = std::max(s.next_entity, ne);
        s.next_relation = std::max(s.next_relation, nr);
    }
    // The stored geometry must be what its relations say; solve and compare.
    const SolveReport rep = s.solve();
    if (!rep.ok) return fail("sketch relations cannot be satisfied");
    *out = std::move(s);
    return true;
}

alu::JValue part_to_json(const Part& part) {
    J doc = J::make_object();
    doc.set("schema", J::of(kPartSchema));
    doc.set("units", J::of("mm"));
    doc.set("name", J::of(part.name));
    J features = J::make_array();
    for (const Feature& f : part.features) {
        J o = J::make_object();
        o.set("id", num(f.id));
        o.set("name", J::of(f.name));
        o.set("mode", J::of(mode_name(f.mode)));
        o.set("distance", num(f.distance));
        if (f.through) o.set("through", J::of(true));
        if (f.material >= 0) o.set("material", num(f.material));
        J plane = J::make_object();
        plane.set("kind", J::of(plane_name(f.plane.kind)));
        switch (f.plane.kind) {
            case PlaneKind::Origin:
                plane.set("axis", J::of(f.plane.axis == 0 ? "xy" : f.plane.axis == 1 ? "xz" : "yz"));
                break;
            case PlaneKind::FeatureCap:
                plane.set("feature", num(f.plane.feature));
                plane.set("end", J::of(f.plane.end));
                break;
            case PlaneKind::FeatureSide:
                plane.set("feature", num(f.plane.feature));
                plane.set("entity", num(f.plane.entity));
                break;
            case PlaneKind::Fixed:
                plane.set("origin", vec3(f.plane.fixed.origin));
                plane.set("x", vec3(f.plane.fixed.x));
                plane.set("normal", vec3(f.plane.fixed.z));
                break;
        }
        if (f.plane.flip) plane.set("flip", J::of(true));
        plane.set("offset", num(f.plane.offset));
        o.set("plane", std::move(plane));
        J targets = J::make_array();
        for (const BodyRef& b : f.targets) {
            J t = J::make_object();
            if (b.feature) t.set("feature", num(b.feature));
            else t.set("seed_solid", num(b.seed_solid));
            targets.push(std::move(t));
        }
        o.set("targets", std::move(targets));
        o.set("sketch", sketch_to_json(f.sketch));
        if (!f.fixed_loops.empty()) {
            J loops = J::make_array();
            for (const auto& loop : f.fixed_loops) {
                J l = J::make_array();
                for (const glm::dvec2& p : loop) {
                    J xy = J::make_array();
                    xy.push(num(p.x));
                    xy.push(num(p.y));
                    l.push(std::move(xy));
                }
                loops.push(std::move(l));
            }
            o.set("loops", std::move(loops));
        }
        features.push(std::move(o));
    }
    doc.set("features", std::move(features));
    return doc;
}

bool part_from_json(const alu::JValue& value, Part* out, std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    if (!value.is_object()) return fail("document must be an object");
    if (value.str("schema") != kPartSchema)
        return fail(std::string("schema must be ") + kPartSchema);
    if (value.str("units") != "mm") return fail("units must be mm");
    const J* features = value.get("features");
    if (!features || !features->is_array() || features->array.size() > 4096)
        return fail("features must be an array of at most 4096 entries");

    Part part;
    part.name = value.str("name");
    std::set<uint32_t> ids;
    for (const J& o : features->array) {
        if (!o.is_object()) return fail("a feature must be an object");
        Feature f;
        if (!id_number(o.get("id"), &f.id) || f.id == 0 || !ids.insert(f.id).second)
            return fail("feature ids must be unique positive integers");
        const std::string tag = "feature " + std::to_string(f.id) + ": ";
        f.name = o.str("name");
        if (f.name.size() > 256) return fail(tag + "name is too long");
        const std::string mode = o.str("mode");
        if (mode == "new") f.mode = FeatureMode::NewBody;
        else if (mode == "add") f.mode = FeatureMode::Add;
        else if (mode == "cut") f.mode = FeatureMode::Cut;
        else if (mode == "intersect") f.mode = FeatureMode::Intersect;
        else return fail(tag + "mode must be new, add, cut or intersect");
        if (!finite_number(o.get("distance"), &f.distance) || f.distance == 0.0)
            return fail(tag + "distance must be finite and non-zero");
        f.through = o.flag("through");
        if (o.get("material")) {
            double m = 0.0;
            if (!finite_number(o.get("material"), &m) || m < 0.0 || m > 255.0 ||
                std::floor(m) != m)
                return fail(tag + "material must be a preset id");
            f.material = (int)m;
        }

        const J* plane = o.get("plane");
        if (!plane || !plane->is_object()) return fail(tag + "plane is missing");
        const std::string kind = plane->str("kind");
        if (kind == "origin") {
            f.plane.kind = PlaneKind::Origin;
            const std::string axis = plane->str("axis");
            if (axis == "xy") f.plane.axis = 0;
            else if (axis == "xz") f.plane.axis = 1;
            else if (axis == "yz") f.plane.axis = 2;
            else return fail(tag + "origin plane axis must be xy, xz or yz");
        } else if (kind == "cap" || kind == "side") {
            f.plane.kind = kind == "cap" ? PlaneKind::FeatureCap : PlaneKind::FeatureSide;
            if (!id_number(plane->get("feature"), &f.plane.feature) ||
                !ids.count(f.plane.feature) || f.plane.feature == f.id)
                return fail(tag + "plane names a feature that is not earlier in the list");
            if (kind == "cap") f.plane.end = plane->flag("end", true);
            else if (!id_number(plane->get("entity"), &f.plane.entity))
                return fail(tag + "side plane needs a sketch line id");
        } else if (kind == "fixed") {
            f.plane.kind = PlaneKind::Fixed;
            if (!read_vec3(plane->get("origin"), &f.plane.fixed.origin) ||
                !read_vec3(plane->get("x"), &f.plane.fixed.x) ||
                !read_vec3(plane->get("normal"), &f.plane.fixed.z))
                return fail(tag + "fixed plane needs origin, x and normal");
        } else {
            return fail(tag + "plane kind must be origin, cap, side or fixed");
        }
        f.plane.flip = plane->flag("flip");
        if (plane->get("offset") && !finite_number(plane->get("offset"), &f.plane.offset))
            return fail(tag + "plane offset must be finite");

        if (const J* targets = o.get("targets")) {
            if (!targets->is_array() || targets->array.size() > 1024)
                return fail(tag + "targets must be an array");
            for (const J& t : targets->array) {
                BodyRef b;
                if (t.get("feature")) {
                    if (!id_number(t.get("feature"), &b.feature) || !ids.count(b.feature) ||
                        b.feature == f.id)
                        return fail(tag + "target names a feature that is not earlier");
                } else if (!id_number(t.get("seed_solid"), &b.seed_solid)) {
                    return fail(tag + "target needs feature or seed_solid");
                }
                f.targets.push_back(b);
            }
        }
        if (f.mode != FeatureMode::NewBody && f.targets.empty())
            return fail(tag + "add, cut and intersect need a target");

        const J* sketch = o.get("sketch");
        std::string why;
        if (!sketch || !sketch_from_json(*sketch, &f.sketch, &why))
            return fail(tag + (sketch ? why : "sketch is missing"));
        if (const J* loops = o.get("loops")) {
            if (!loops->is_array() || loops->array.size() > 256)
                return fail(tag + "loops must be an array of at most 256 loops");
            for (const J& l : loops->array) {
                if (!l.is_array() || l.array.size() < 3 || l.array.size() > 16384)
                    return fail(tag + "a loop needs 3 to 16384 points");
                std::vector<glm::dvec2> loop;
                for (const J& xy : l.array) {
                    glm::dvec2 p;
                    if (!xy.is_array() || xy.array.size() != 2 ||
                        !finite_number(&xy.array[0], &p.x) || !finite_number(&xy.array[1], &p.y))
                        return fail(tag + "a loop point must be [x, y]");
                    loop.push_back(p);
                }
                f.fixed_loops.push_back(std::move(loop));
            }
        }
        part.next_feature = std::max(part.next_feature, f.id + 1);
        part.features.push_back(std::move(f));
    }
    *out = std::move(part);
    return true;
}

bool save_part(const std::string& path, const Part& part, std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    if (path.empty()) return fail("choose an output path");
    std::error_code ec;
    if (std::filesystem::symlink_status(path, ec).type() != std::filesystem::file_type::not_found)
        return fail("output exists; choose a new file name");
    std::string text = alu::json_write(part_to_json(part));
    if (text.empty() || text.back() != '\n') text.push_back('\n'); // exactly one
    const std::string tmp = path + ".carbon-tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return fail("cannot write " + tmp);
        f.write(text.data(), (std::streamsize)text.size());
        f.flush();
        if (!f) {
            std::filesystem::remove(tmp, ec);
            return fail("short write on " + tmp);
        }
    }
    // A hard link refuses to replace a file another writer created meanwhile.
    std::filesystem::create_hard_link(tmp, path, ec);
    const bool ok = !ec;
    std::error_code ignore;
    std::filesystem::remove(tmp, ignore);
    if (!ok) return fail("cannot publish " + path + ": " + ec.message());
    return true;
}

bool load_part(const std::string& path, Part* out, std::string* error) {
    alu::JValue value;
    std::string why;
    if (!alu::json_load_file(path, &value, &why)) {
        if (error) *error = why;
        return false;
    }
    return part_from_json(value, out, error);
}

} // namespace photon::sketch
