#include "document_json.hpp"

#include "../sketch/part_json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace photon::cad {

namespace {

using J = alu::JValue;

J num(double v) { return J::of(v); }

J vec(const glm::dvec3& v) {
    J a = J::make_array();
    a.push(num(v.x));
    a.push(num(v.y));
    a.push(num(v.z));
    return a;
}

J vec2(const glm::dvec2& v) {
    J a = J::make_array();
    a.push(num(v.x));
    a.push(num(v.y));
    return a;
}

J expr(const Expr& e) {
    if (e.text.empty() || e.literal()) return num(e.value);
    J o = J::make_object();
    o.set("expr", J::of(e.text));
    o.set("value", num(e.value));
    return o;
}

J frame(const geom::PlaneFrame& f) {
    J o = J::make_object();
    o.set("origin", vec(f.origin));
    o.set("x", vec(f.x));
    o.set("y", vec(f.y));
    o.set("z", vec(f.z));
    return o;
}

J body(BodyKey b) { return J::of(body_label(b)); }

J bodies(const std::vector<BodyKey>& v) {
    J a = J::make_array();
    for (const BodyKey& b : v) a.push(body(b));
    return a;
}

J face(const FaceRef& f) {
    J o = J::make_object();
    o.set("body", body(f.body));
    o.set("name", J::of(f.name));
    o.set("point", vec(f.point));
    o.set("normal", vec(f.normal));
    return o;
}

J faces(const std::vector<FaceRef>& v) {
    J a = J::make_array();
    for (const FaceRef& f : v) a.push(face(f));
    return a;
}

J edge(const EdgeRef& e) {
    J o = J::make_object();
    o.set("body", body(e.body));
    o.set("name", J::of(e.name));
    o.set("point", vec(e.point));
    return o;
}

J edges(const std::vector<EdgeRef>& v) {
    J a = J::make_array();
    for (const EdgeRef& e : v) a.push(edge(e));
    return a;
}

const char* plane_kind(PlaneKind k) {
    switch (k) {
        case PlaneKind::XY: return "xy";
        case PlaneKind::XZ: return "xz";
        case PlaneKind::YZ: return "yz";
        case PlaneKind::Face: return "face";
        case PlaneKind::Fixed: return "fixed";
    }
    return "xy";
}

J plane(const PlaneRef& p) {
    J o = J::make_object();
    o.set("kind", J::of(plane_kind(p.kind)));
    if (p.kind == PlaneKind::Face) o.set("face", face(p.face));
    if (p.kind == PlaneKind::Fixed) o.set("frame", frame(p.fixed));
    if (p.offset.value != 0.0 || !p.offset.text.empty()) o.set("offset", expr(p.offset));
    if (p.flip) o.set("flip", J::of(true));
    return o;
}

const char* axis_kind(AxisKind k) {
    switch (k) {
        case AxisKind::X: return "x";
        case AxisKind::Y: return "y";
        case AxisKind::Z: return "z";
        case AxisKind::SketchLine: return "sketch_line";
        case AxisKind::Edge: return "edge";
        case AxisKind::Fixed: return "fixed";
    }
    return "z";
}

J axis(const AxisRef& a) {
    J o = J::make_object();
    o.set("kind", J::of(axis_kind(a.kind)));
    if (a.kind == AxisKind::SketchLine) {
        o.set("sketch", num(a.sketch));
        o.set("entity", num(a.entity));
    }
    if (a.kind == AxisKind::Edge) o.set("edge", edge(a.edge));
    if (a.kind == AxisKind::Fixed) {
        o.set("origin", vec(a.origin));
        o.set("dir", vec(a.dir));
    }
    if (a.flip) o.set("flip", J::of(true));
    return o;
}

J profile(const ProfileRef& p) {
    J o = J::make_object();
    o.set("sketch", num(p.sketch));
    if (!p.picks.empty()) {
        J a = J::make_array();
        for (const glm::dvec2& q : p.picks) a.push(vec2(q));
        o.set("picks", std::move(a));
    }
    return o;
}

J curve_ref(const CurveRef& c) {
    J o = J::make_object();
    if (c.feature) o.set("feature", num(c.feature));
    if (c.entity) o.set("entity", num(c.entity));
    if (!c.edges.empty()) o.set("edges", edges(c.edges));
    return o;
}

J curve_refs(const std::vector<CurveRef>& v) {
    J a = J::make_array();
    for (const CurveRef& c : v) a.push(curve_ref(c));
    return a;
}

J points3(const std::vector<glm::dvec3>& v) {
    J a = J::make_array();
    for (const glm::dvec3& p : v) a.push(vec(p));
    return a;
}

J loops(const std::vector<std::vector<glm::dvec2>>& v) {
    J a = J::make_array();
    for (const auto& loop : v) {
        J l = J::make_array();
        for (const glm::dvec2& p : loop) l.push(vec2(p));
        a.push(std::move(l));
    }
    return a;
}

J matrix(const glm::dmat4& m) {
    J a = J::make_array();
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) a.push(num(m[c][r]));
    return a;
}

const char* op_key(Op op) {
    switch (op) {
        case Op::NewBody: return "new";
        case Op::Join: return "join";
        case Op::Cut: return "cut";
        case Op::Intersect: return "intersect";
    }
    return "new";
}

// --- reading ------------------------------------------------------------------

struct Reader {
    std::string err;
    bool fail(const std::string& why) {
        if (err.empty()) err = why;
        return false;
    }

    bool number(const J* v, double* out, const char* what) {
        if (!v || v->kind != J::Kind::Number || !std::isfinite(v->number))
            return fail(std::string(what) + " must be a finite number");
        *out = v->number;
        return true;
    }
    bool id(const J* v, uint32_t* out, const char* what) {
        double d = 0.0;
        if (!number(v, &d, what)) return false;
        if (d < 0.0 || d > 4294967294.0 || std::floor(d) != d)
            return fail(std::string(what) + " must be a whole number");
        *out = (uint32_t)d;
        return true;
    }
    bool vec3(const J* v, glm::dvec3* out, const char* what) {
        if (!v || !v->is_array() || v->array.size() != 3)
            return fail(std::string(what) + " must be [x, y, z]");
        for (int k = 0; k < 3; ++k)
            if (!number(&v->array[(size_t)k], &(*out)[k], what)) return false;
        return true;
    }
    bool vec2(const J* v, glm::dvec2* out, const char* what) {
        if (!v || !v->is_array() || v->array.size() != 2)
            return fail(std::string(what) + " must be [x, y]");
        for (int k = 0; k < 2; ++k)
            if (!number(&v->array[(size_t)k], &(*out)[k], what)) return false;
        return true;
    }
    // Missing means "keep the default".
    bool expr(const J* v, Expr* out, const char* what) {
        if (!v) return true;
        if (v->kind == J::Kind::Number) {
            if (!std::isfinite(v->number)) return fail(std::string(what) + " is not finite");
            *out = Expr(v->number);
            return true;
        }
        if (v->kind == J::Kind::String) {
            out->text = v->string;
            out->value = 0.0;
            return true;
        }
        if (v->is_object()) {
            const J* t = v->get("expr");
            if (!t || t->kind != J::Kind::String) return fail(std::string(what) + ".expr must be text");
            out->text = t->string;
            out->value = v->num("value", 0.0);
            return true;
        }
        return fail(std::string(what) + " must be a number or an expression");
    }
    bool frame(const J* v, geom::PlaneFrame* out, const char* what) {
        if (!v || !v->is_object()) return fail(std::string(what) + " must be a frame");
        geom::PlaneFrame f;
        if (!vec3(v->get("origin"), &f.origin, what) || !vec3(v->get("x"), &f.x, what) ||
            !vec3(v->get("y"), &f.y, what) || !vec3(v->get("z"), &f.z, what))
            return false;
        const double lx = glm::length(f.x), ly = glm::length(f.y), lz = glm::length(f.z);
        if (std::fabs(lx - 1.0) > 1e-6 || std::fabs(ly - 1.0) > 1e-6 || std::fabs(lz - 1.0) > 1e-6 ||
            std::fabs(glm::dot(f.x, f.y)) > 1e-6 || std::fabs(glm::dot(f.x, f.z)) > 1e-6)
            return fail(std::string(what) + " must be orthonormal");
        *out = f;
        return true;
    }
    bool body(const J* v, BodyKey* out, const char* what) {
        if (!v || v->kind != J::Kind::String || !parse_body_label(v->string, out))
            return fail(std::string(what) + " must name a body (\"B3\")");
        return true;
    }
    bool bodies(const J* v, std::vector<BodyKey>* out, const char* what) {
        out->clear();
        if (!v) return true;
        if (!v->is_array()) return fail(std::string(what) + " must be a list of bodies");
        for (const J& b : v->array) {
            BodyKey k;
            if (!body(&b, &k, what)) return false;
            out->push_back(k);
        }
        return true;
    }
    bool face(const J* v, FaceRef* out, const char* what) {
        if (!v || !v->is_object()) return fail(std::string(what) + " must be a face reference");
        if (!body(v->get("body"), &out->body, what)) return false;
        out->name = v->str("name");
        if (out->name.empty()) return fail(std::string(what) + " needs a face name");
        if (v->get("point") && !vec3(v->get("point"), &out->point, what)) return false;
        if (v->get("normal") && !vec3(v->get("normal"), &out->normal, what)) return false;
        return true;
    }
    bool faces(const J* v, std::vector<FaceRef>* out, const char* what) {
        out->clear();
        if (!v) return true;
        if (!v->is_array()) return fail(std::string(what) + " must be a list of faces");
        for (const J& f : v->array) {
            FaceRef r;
            if (!face(&f, &r, what)) return false;
            out->push_back(r);
        }
        return true;
    }
    bool edge(const J* v, EdgeRef* out, const char* what) {
        if (!v || !v->is_object()) return fail(std::string(what) + " must be an edge reference");
        if (!body(v->get("body"), &out->body, what)) return false;
        out->name = v->str("name");
        if (out->name.empty()) return fail(std::string(what) + " needs an edge name");
        if (v->get("point") && !vec3(v->get("point"), &out->point, what)) return false;
        return true;
    }
    bool edges(const J* v, std::vector<EdgeRef>* out, const char* what) {
        out->clear();
        if (!v) return true;
        if (!v->is_array()) return fail(std::string(what) + " must be a list of edges");
        for (const J& e : v->array) {
            EdgeRef r;
            if (!edge(&e, &r, what)) return false;
            out->push_back(r);
        }
        return true;
    }
    bool plane(const J* v, PlaneRef* out, const char* what) {
        if (!v) return true;
        if (!v->is_object()) return fail(std::string(what) + " must be a plane");
        const std::string k = v->str("kind", "xy");
        if (k == "xy") out->kind = PlaneKind::XY;
        else if (k == "xz") out->kind = PlaneKind::XZ;
        else if (k == "yz") out->kind = PlaneKind::YZ;
        else if (k == "face") out->kind = PlaneKind::Face;
        else if (k == "fixed") out->kind = PlaneKind::Fixed;
        else return fail(std::string(what) + ": unknown plane kind " + k);
        if (out->kind == PlaneKind::Face && !face(v->get("face"), &out->face, what)) return false;
        if (out->kind == PlaneKind::Fixed && !frame(v->get("frame"), &out->fixed, what)) return false;
        if (!expr(v->get("offset"), &out->offset, what)) return false;
        out->flip = v->flag("flip");
        return true;
    }
    bool axis(const J* v, AxisRef* out, const char* what) {
        if (!v) return true;
        if (!v->is_object()) return fail(std::string(what) + " must be an axis");
        const std::string k = v->str("kind", "z");
        if (k == "x") out->kind = AxisKind::X;
        else if (k == "y") out->kind = AxisKind::Y;
        else if (k == "z") out->kind = AxisKind::Z;
        else if (k == "sketch_line") out->kind = AxisKind::SketchLine;
        else if (k == "edge") out->kind = AxisKind::Edge;
        else if (k == "fixed") out->kind = AxisKind::Fixed;
        else return fail(std::string(what) + ": unknown axis kind " + k);
        if (out->kind == AxisKind::SketchLine &&
            (!id(v->get("sketch"), &out->sketch, what) || !id(v->get("entity"), &out->entity, what)))
            return false;
        if (out->kind == AxisKind::Edge && !edge(v->get("edge"), &out->edge, what)) return false;
        if (out->kind == AxisKind::Fixed &&
            (!vec3(v->get("origin"), &out->origin, what) || !vec3(v->get("dir"), &out->dir, what)))
            return false;
        if (out->kind == AxisKind::Fixed && glm::length(out->dir) < 1e-12)
            return fail(std::string(what) + ": axis direction is zero");
        out->flip = v->flag("flip");
        return true;
    }
    bool profile(const J* v, ProfileRef* out, const char* what) {
        if (!v || !v->is_object()) return fail(std::string(what) + " must be a profile");
        if (!id(v->get("sketch"), &out->sketch, what)) return false;
        out->picks.clear();
        if (const J* picks = v->get("picks")) {
            if (!picks->is_array()) return fail(std::string(what) + ".picks must be a list");
            for (const J& p : picks->array) {
                glm::dvec2 q;
                if (!vec2(&p, &q, what)) return false;
                out->picks.push_back(q);
            }
        }
        return true;
    }
    bool curve_ref(const J* v, CurveRef* out, const char* what) {
        if (!v || !v->is_object()) return fail(std::string(what) + " must be a curve reference");
        if (v->get("feature") && !id(v->get("feature"), &out->feature, what)) return false;
        if (v->get("entity") && !id(v->get("entity"), &out->entity, what)) return false;
        if (!edges(v->get("edges"), &out->edges, what)) return false;
        if (!out->feature && out->edges.empty()) return fail(std::string(what) + " names no curve");
        return true;
    }
    bool curve_refs(const J* v, std::vector<CurveRef>* out, const char* what) {
        out->clear();
        if (!v) return true;
        if (!v->is_array()) return fail(std::string(what) + " must be a list");
        for (const J& c : v->array) {
            CurveRef r;
            if (!curve_ref(&c, &r, what)) return false;
            out->push_back(r);
        }
        return true;
    }
    bool points3(const J* v, std::vector<glm::dvec3>* out, const char* what) {
        out->clear();
        if (!v) return true;
        if (!v->is_array() || v->array.size() > 100000) return fail(std::string(what) + " must be a list");
        for (const J& p : v->array) {
            glm::dvec3 q;
            if (!vec3(&p, &q, what)) return false;
            out->push_back(q);
        }
        return true;
    }
    bool loops(const J* v, std::vector<std::vector<glm::dvec2>>* out, const char* what) {
        out->clear();
        if (!v) return true;
        if (!v->is_array()) return fail(std::string(what) + " must be a list of loops");
        for (const J& l : v->array) {
            if (!l.is_array() || l.array.size() < 3) return fail(std::string(what) + ": a loop needs 3 points");
            std::vector<glm::dvec2> loop;
            for (const J& p : l.array) {
                glm::dvec2 q;
                if (!vec2(&p, &q, what)) return false;
                loop.push_back(q);
            }
            out->push_back(std::move(loop));
        }
        return true;
    }
    bool matrix(const J* v, glm::dmat4* out, const char* what) {
        if (!v || !v->is_array() || v->array.size() != 16)
            return fail(std::string(what) + " must be 16 numbers");
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                if (!number(&v->array[(size_t)(c * 4 + r)], &(*out)[c][r], what)) return false;
        return true;
    }
    bool op(const J* v, Op* out, const char* what) {
        if (!v) return true;
        if (v->kind != J::Kind::String) return fail(std::string(what) + " must be text");
        const std::string& s = v->string;
        if (s == "new") *out = Op::NewBody;
        else if (s == "join") *out = Op::Join;
        else if (s == "cut") *out = Op::Cut;
        else if (s == "intersect") *out = Op::Intersect;
        else return fail(std::string(what) + ": unknown operation " + s);
        return true;
    }
    template <class E>
    bool enumv(const J* v, E* out, uint32_t max, const char* what) {
        if (!v) return true;
        uint32_t k = 0;
        if (!id(v, &k, what)) return false;
        if (k > max) return fail(std::string(what) + " is out of range");
        *out = (E)k;
        return true;
    }
};

} // namespace

J feature_to_json(const Feature& f) {
    J o = J::make_object();
    o.set("id", num(f.id));
    o.set("kind", J::of(kind_key(f.data)));
    o.set("name", J::of(f.name));
    if (f.suppressed) o.set("suppressed", J::of(true));
    std::visit(
        [&](const auto& d) {
            using T = std::decay_t<decltype(d)>;
            if constexpr (std::is_same_v<T, SketchF>) {
                o.set("plane", plane(d.plane));
                o.set("sketch", sketch::sketch_to_json(d.sketch));
                if (!d.fixed_loops.empty()) o.set("fixed_loops", loops(d.fixed_loops));
            } else if constexpr (std::is_same_v<T, ExtrudeF>) {
                o.set("profile", profile(d.profile));
                o.set("extent", num((double)d.extent));
                o.set("distance", expr(d.distance));
                if (d.extent == Extent::TwoSides) o.set("distance2", expr(d.distance2));
                if (d.taper.value != 0.0 || !d.taper.text.empty()) o.set("taper", expr(d.taper));
                o.set("op", J::of(op_key(d.op)));
                if (!d.targets.empty()) o.set("targets", bodies(d.targets));
            } else if constexpr (std::is_same_v<T, RevolveF>) {
                o.set("profile", profile(d.profile));
                o.set("axis", axis(d.axis));
                o.set("angle", expr(d.angle));
                if (d.symmetric) o.set("symmetric", J::of(true));
                o.set("op", J::of(op_key(d.op)));
                if (!d.targets.empty()) o.set("targets", bodies(d.targets));
            } else if constexpr (std::is_same_v<T, SweepF>) {
                o.set("profile", profile(d.profile));
                o.set("path", curve_ref(d.path));
                o.set("op", J::of(op_key(d.op)));
                if (!d.targets.empty()) o.set("targets", bodies(d.targets));
            } else if constexpr (std::is_same_v<T, LoftF>) {
                J a = J::make_array();
                for (const ProfileRef& p : d.sections) a.push(profile(p));
                o.set("sections", std::move(a));
                if (d.ruled) o.set("ruled", J::of(true));
                o.set("op", J::of(op_key(d.op)));
                if (!d.targets.empty()) o.set("targets", bodies(d.targets));
            } else if constexpr (std::is_same_v<T, FilletF>) {
                o.set("edges", edges(d.edges));
                o.set("radius", expr(d.radius));
            } else if constexpr (std::is_same_v<T, ChamferF>) {
                o.set("edges", edges(d.edges));
                o.set("distance", expr(d.distance));
            } else if constexpr (std::is_same_v<T, ShellF>) {
                o.set("body", body(d.body));
                o.set("faces", faces(d.faces));
                o.set("thickness", expr(d.thickness));
                if (d.outward) o.set("outward", J::of(true));
            } else if constexpr (std::is_same_v<T, DraftF>) {
                o.set("faces", faces(d.faces));
                o.set("neutral", plane(d.neutral));
                o.set("angle", expr(d.angle));
            } else if constexpr (std::is_same_v<T, HoleF>) {
                o.set("face", face(d.face));
                o.set("points", points3(d.points));
                o.set("diameter", expr(d.diameter));
                o.set("depth", expr(d.depth));
                o.set("through", J::of(d.through));
                o.set("head", num((double)d.head));
                if (d.head != HoleHead::Simple) {
                    o.set("head_diameter", expr(d.head_diameter));
                    o.set("head_depth", expr(d.head_depth));
                    o.set("head_angle", expr(d.head_angle));
                }
                if (!d.thread.empty()) o.set("thread", J::of(d.thread));
            } else if constexpr (std::is_same_v<T, CombineF>) {
                o.set("target", body(d.target));
                o.set("tools", bodies(d.tools));
                o.set("op", J::of(op_key(d.op)));
                if (d.keep_tools) o.set("keep_tools", J::of(true));
            } else if constexpr (std::is_same_v<T, MirrorF>) {
                o.set("bodies", bodies(d.bodies));
                o.set("plane", plane(d.plane));
                if (d.join) o.set("join", J::of(true));
            } else if constexpr (std::is_same_v<T, PatternF>) {
                o.set("bodies", bodies(d.bodies));
                o.set("pattern", num((double)d.kind));
                o.set("count", expr(d.count));
                if (d.kind == PatternKind::Linear) {
                    o.set("direction", vec(d.direction));
                    o.set("spacing", expr(d.spacing));
                } else {
                    o.set("axis", axis(d.axis));
                    o.set("angle", expr(d.angle));
                }
                if (d.join) o.set("join", J::of(true));
            } else if constexpr (std::is_same_v<T, MoveF>) {
                o.set("bodies", bodies(d.bodies));
                o.set("matrix", matrix(d.matrix));
                if (d.copy) o.set("copy", J::of(true));
            } else if constexpr (std::is_same_v<T, SplitF>) {
                o.set("body", body(d.body));
                o.set("plane", plane(d.plane));
            } else if constexpr (std::is_same_v<T, DeleteFaceF>) {
                o.set("faces", faces(d.faces));
            } else if constexpr (std::is_same_v<T, PressPullF>) {
                o.set("face", face(d.face));
                o.set("distance", expr(d.distance));
            } else if constexpr (std::is_same_v<T, PrimitiveF>) {
                o.set("primitive", num((double)d.kind));
                o.set("frame", frame(d.frame));
                o.set("a", expr(d.a));
                o.set("b", expr(d.b));
                o.set("c", expr(d.c));
                o.set("op", J::of(op_key(d.op)));
                if (!d.targets.empty()) o.set("targets", bodies(d.targets));
            } else if constexpr (std::is_same_v<T, DeleteBodyF>) {
                o.set("bodies", bodies(d.bodies));
            } else if constexpr (std::is_same_v<T, ImportF>) {
                o.set("source", J::of(d.source));
                o.set("brep", J::of(d.brep));
                if (d.mesh) o.set("mesh", J::of(true));
            } else if constexpr (std::is_same_v<T, CurveF>) {
                o.set("curve", num((double)d.kind));
                o.set("points", points3(d.points));
                if (d.closed) o.set("closed", J::of(true));
                o.set("degree", num(d.degree));
                if (d.kind == CurveKind::Circle || d.kind == CurveKind::Helix) {
                    o.set("frame", frame(d.frame));
                    o.set("radius", expr(d.radius));
                }
                if (d.kind == CurveKind::Helix) {
                    o.set("pitch", expr(d.pitch));
                    o.set("turns", expr(d.turns));
                }
            } else if constexpr (std::is_same_v<T, SurfaceF>) {
                o.set("surface", num((double)d.kind));
                o.set("curves", curve_refs(d.curves));
                if (!d.rails.empty()) o.set("rails", curve_refs(d.rails));
                if (d.kind == SurfaceKind::Revolve) {
                    o.set("axis", axis(d.axis));
                    o.set("angle", expr(d.angle));
                }
                if (d.kind == SurfaceKind::Extrude) {
                    o.set("direction", vec(d.direction));
                    o.set("distance", expr(d.distance));
                }
                if (d.kind == SurfaceKind::Offset) {
                    o.set("body", body(d.body));
                    o.set("distance", expr(d.distance));
                }
                if (d.ruled) o.set("ruled", J::of(true));
            } else if constexpr (std::is_same_v<T, JoinF> || std::is_same_v<T, CapF>) {
                o.set("bodies", bodies(d.bodies));
            } else if constexpr (std::is_same_v<T, ThickenF>) {
                o.set("body", body(d.body));
                o.set("thickness", expr(d.thickness));
                if (d.both) o.set("both", J::of(true));
            }
        },
        f.data);
    return o;
}

bool feature_from_json(const J& o, Feature* out, std::string* error) {
    Reader r;
    auto done = [&](bool ok) {
        if (!ok && error) *error = r.err.empty() ? "bad feature" : r.err;
        return ok;
    };
    if (!o.is_object()) return done(r.fail("a feature must be an object"));
    Feature f;
    if (!r.id(o.get("id"), &f.id, "feature id") || f.id == 0) return done(r.fail("feature id must be positive"));
    f.name = o.str("name");
    f.suppressed = o.flag("suppressed");
    const std::string kind = o.str("kind");
    bool ok = true;
    if (kind == "sketch") {
        SketchF d;
        ok = r.plane(o.get("plane"), &d.plane, "sketch plane") &&
             r.loops(o.get("fixed_loops"), &d.fixed_loops, "fixed loops");
        if (ok) {
            const J* s = o.get("sketch");
            std::string why;
            if (!s || !sketch::sketch_from_json(*s, &d.sketch, &why)) ok = r.fail("sketch: " + why);
        }
        f.data = std::move(d);
    } else if (kind == "extrude") {
        ExtrudeF d;
        ok = r.profile(o.get("profile"), &d.profile, "profile") &&
             r.enumv(o.get("extent"), &d.extent, 3, "extent") &&
             r.expr(o.get("distance"), &d.distance, "distance") &&
             r.expr(o.get("distance2"), &d.distance2, "distance2") &&
             r.expr(o.get("taper"), &d.taper, "taper") && r.op(o.get("op"), &d.op, "op") &&
             r.bodies(o.get("targets"), &d.targets, "targets");
        f.data = std::move(d);
    } else if (kind == "revolve") {
        RevolveF d;
        ok = r.profile(o.get("profile"), &d.profile, "profile") &&
             r.axis(o.get("axis"), &d.axis, "axis") && r.expr(o.get("angle"), &d.angle, "angle") &&
             r.op(o.get("op"), &d.op, "op") && r.bodies(o.get("targets"), &d.targets, "targets");
        d.symmetric = o.flag("symmetric");
        f.data = std::move(d);
    } else if (kind == "sweep") {
        SweepF d;
        ok = r.profile(o.get("profile"), &d.profile, "profile") &&
             r.curve_ref(o.get("path"), &d.path, "path") && r.op(o.get("op"), &d.op, "op") &&
             r.bodies(o.get("targets"), &d.targets, "targets");
        f.data = std::move(d);
    } else if (kind == "loft") {
        LoftF d;
        const J* s = o.get("sections");
        if (!s || !s->is_array() || s->array.size() < 2) ok = r.fail("a loft needs two sections");
        for (size_t k = 0; ok && s && k < s->array.size(); ++k) {
            ProfileRef p;
            ok = r.profile(&s->array[k], &p, "loft section");
            d.sections.push_back(p);
        }
        d.ruled = o.flag("ruled");
        ok = ok && r.op(o.get("op"), &d.op, "op") && r.bodies(o.get("targets"), &d.targets, "targets");
        f.data = std::move(d);
    } else if (kind == "fillet") {
        FilletF d;
        ok = r.edges(o.get("edges"), &d.edges, "fillet edges") &&
             r.expr(o.get("radius"), &d.radius, "radius");
        f.data = std::move(d);
    } else if (kind == "chamfer") {
        ChamferF d;
        ok = r.edges(o.get("edges"), &d.edges, "chamfer edges") &&
             r.expr(o.get("distance"), &d.distance, "distance");
        f.data = std::move(d);
    } else if (kind == "shell") {
        ShellF d;
        ok = r.body(o.get("body"), &d.body, "shell body") && r.faces(o.get("faces"), &d.faces, "faces") &&
             r.expr(o.get("thickness"), &d.thickness, "thickness");
        d.outward = o.flag("outward");
        f.data = std::move(d);
    } else if (kind == "draft") {
        DraftF d;
        ok = r.faces(o.get("faces"), &d.faces, "faces") &&
             r.plane(o.get("neutral"), &d.neutral, "neutral plane") &&
             r.expr(o.get("angle"), &d.angle, "angle");
        f.data = std::move(d);
    } else if (kind == "hole") {
        HoleF d;
        ok = r.face(o.get("face"), &d.face, "hole face") && r.points3(o.get("points"), &d.points, "points") &&
             r.expr(o.get("diameter"), &d.diameter, "diameter") && r.expr(o.get("depth"), &d.depth, "depth") &&
             r.enumv(o.get("head"), &d.head, 2, "head") &&
             r.expr(o.get("head_diameter"), &d.head_diameter, "head diameter") &&
             r.expr(o.get("head_depth"), &d.head_depth, "head depth") &&
             r.expr(o.get("head_angle"), &d.head_angle, "head angle");
        d.through = o.flag("through", true);
        d.thread = o.str("thread");
        f.data = std::move(d);
    } else if (kind == "combine") {
        CombineF d;
        ok = r.body(o.get("target"), &d.target, "target") && r.bodies(o.get("tools"), &d.tools, "tools") &&
             r.op(o.get("op"), &d.op, "op");
        d.keep_tools = o.flag("keep_tools");
        f.data = std::move(d);
    } else if (kind == "mirror") {
        MirrorF d;
        ok = r.bodies(o.get("bodies"), &d.bodies, "bodies") && r.plane(o.get("plane"), &d.plane, "plane");
        d.join = o.flag("join");
        f.data = std::move(d);
    } else if (kind == "pattern") {
        PatternF d;
        ok = r.bodies(o.get("bodies"), &d.bodies, "bodies") &&
             r.enumv(o.get("pattern"), &d.kind, 1, "pattern kind") && r.expr(o.get("count"), &d.count, "count") &&
             r.expr(o.get("spacing"), &d.spacing, "spacing") && r.axis(o.get("axis"), &d.axis, "axis") &&
             r.expr(o.get("angle"), &d.angle, "angle");
        if (ok && o.get("direction")) ok = r.vec3(o.get("direction"), &d.direction, "direction");
        d.join = o.flag("join");
        f.data = std::move(d);
    } else if (kind == "move") {
        MoveF d;
        ok = r.bodies(o.get("bodies"), &d.bodies, "bodies") && r.matrix(o.get("matrix"), &d.matrix, "matrix");
        d.copy = o.flag("copy");
        f.data = std::move(d);
    } else if (kind == "split") {
        SplitF d;
        ok = r.body(o.get("body"), &d.body, "split body") && r.plane(o.get("plane"), &d.plane, "plane");
        f.data = std::move(d);
    } else if (kind == "delete_face") {
        DeleteFaceF d;
        ok = r.faces(o.get("faces"), &d.faces, "faces");
        f.data = std::move(d);
    } else if (kind == "press_pull") {
        PressPullF d;
        ok = r.face(o.get("face"), &d.face, "face") && r.expr(o.get("distance"), &d.distance, "distance");
        f.data = std::move(d);
    } else if (kind == "primitive") {
        PrimitiveF d;
        ok = r.enumv(o.get("primitive"), &d.kind, 4, "primitive") && r.frame(o.get("frame"), &d.frame, "frame") &&
             r.expr(o.get("a"), &d.a, "a") && r.expr(o.get("b"), &d.b, "b") && r.expr(o.get("c"), &d.c, "c") &&
             r.op(o.get("op"), &d.op, "op") && r.bodies(o.get("targets"), &d.targets, "targets");
        f.data = std::move(d);
    } else if (kind == "delete_body") {
        DeleteBodyF d;
        ok = r.bodies(o.get("bodies"), &d.bodies, "bodies");
        f.data = std::move(d);
    } else if (kind == "import") {
        ImportF d;
        d.source = o.str("source");
        d.brep = o.str("brep");
        d.mesh = o.flag("mesh");
        if (d.brep.empty()) ok = r.fail("an import needs its BREP text");
        f.data = std::move(d);
    } else if (kind == "curve") {
        CurveF d;
        double deg = 3.0;
        ok = r.enumv(o.get("curve"), &d.kind, 5, "curve kind") && r.points3(o.get("points"), &d.points, "points") &&
             r.expr(o.get("radius"), &d.radius, "radius") && r.expr(o.get("pitch"), &d.pitch, "pitch") &&
             r.expr(o.get("turns"), &d.turns, "turns");
        if (ok && o.get("degree")) ok = r.number(o.get("degree"), &deg, "degree");
        if (ok && (deg < 1.0 || deg > 9.0)) ok = r.fail("curve degree must be 1..9");
        d.degree = (int)deg;
        if (ok && o.get("frame")) ok = r.frame(o.get("frame"), &d.frame, "frame");
        d.closed = o.flag("closed");
        f.data = std::move(d);
    } else if (kind == "surface") {
        SurfaceF d;
        ok = r.enumv(o.get("surface"), &d.kind, 8, "surface kind") &&
             r.curve_refs(o.get("curves"), &d.curves, "curves") && r.curve_refs(o.get("rails"), &d.rails, "rails") &&
             r.axis(o.get("axis"), &d.axis, "axis") && r.expr(o.get("angle"), &d.angle, "angle") &&
             r.expr(o.get("distance"), &d.distance, "distance");
        if (ok && o.get("direction")) ok = r.vec3(o.get("direction"), &d.direction, "direction");
        if (ok && o.get("body")) ok = r.body(o.get("body"), &d.body, "body");
        d.ruled = o.flag("ruled");
        f.data = std::move(d);
    } else if (kind == "join") {
        JoinF d;
        ok = r.bodies(o.get("bodies"), &d.bodies, "bodies");
        f.data = std::move(d);
    } else if (kind == "cap") {
        CapF d;
        ok = r.bodies(o.get("bodies"), &d.bodies, "bodies");
        f.data = std::move(d);
    } else if (kind == "thicken") {
        ThickenF d;
        ok = r.body(o.get("body"), &d.body, "body") && r.expr(o.get("thickness"), &d.thickness, "thickness");
        d.both = o.flag("both");
        f.data = std::move(d);
    } else {
        ok = r.fail("unknown feature kind \"" + kind + "\"");
    }
    if (!ok) return done(false);
    *out = std::move(f);
    return done(true);
}

J document_to_json(const Document& doc) {
    J o = J::make_object();
    o.set("schema", J::of(kDocumentSchema));
    o.set("name", J::of(doc.name));
    o.set("units", J::of(doc.units == 1 ? "in" : (doc.units == 2 ? "m" : "mm")));
    J params = J::make_array();
    for (const Parameter& p : doc.params) {
        J row = J::make_object();
        row.set("name", J::of(p.name));
        row.set("expr", J::of(p.expr));
        row.set("dim", J::of(p.dim == Dim::Angle ? "angle"
                             : p.dim == Dim::Count ? "count"
                             : p.dim == Dim::Scalar ? "scalar"
                                                    : "length"));
        if (!p.comment.empty()) row.set("comment", J::of(p.comment));
        params.push(std::move(row));
    }
    o.set("parameters", std::move(params));
    J features = J::make_array();
    for (const Feature& f : doc.features) features.push(feature_to_json(f));
    o.set("features", std::move(features));
    o.set("marker", num((double)std::min(doc.marker, doc.features.size())));
    o.set("next_id", num(doc.next_id));
    J styles = J::make_array();
    for (const BodyStyle& s : doc.styles) {
        if (s.name.empty() && s.material < 0 && !s.hidden) continue;
        J row = J::make_object();
        row.set("body", body(s.body));
        if (!s.name.empty()) row.set("name", J::of(s.name));
        if (s.material >= 0) row.set("material", num(s.material));
        if (s.hidden) row.set("hidden", J::of(true));
        styles.push(std::move(row));
    }
    o.set("bodies", std::move(styles));
    if (!doc.materials.empty()) {
        J mats = J::make_array();
        for (const ImportedMaterial& m : doc.materials) {
            J row = J::make_object();
            auto rgb = [&](const glm::vec3& v) {
                J a = J::make_array();
                for (int k = 0; k < 3; ++k) a.push(num(v[k]));
                return a;
            };
            row.set("name", J::of(m.name));
            row.set("albedo", rgb(m.albedo)); // linear
            row.set("roughness", num(m.roughness));
            row.set("metallic", num(m.metallic));
            if (m.opacity < 1.0f) row.set("opacity", num(m.opacity));
            if (m.emission != glm::vec3(0.0f)) row.set("emission", rgb(m.emission));
            if (!m.texture.empty()) row.set("texture", J::of(m.texture)); // provenance; albedo already averages it
            if (m.texture_state != ImportedTexture::None) row.set("texture_state", num((double)m.texture_state));
            mats.push(std::move(row));
        }
        o.set("materials", std::move(mats));
    }
    return o;
}

bool document_from_json(const J& o, Document* out, std::string* error) {
    Reader r;
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    if (!o.is_object()) return fail("document must be an object");
    if (o.str("schema") != kDocumentSchema) return fail("not a " + std::string(kDocumentSchema) + " document");
    Document doc;
    doc.name = o.str("name");
    const std::string units = o.str("units", "mm");
    if (units == "mm") doc.units = 0;
    else if (units == "in") doc.units = 1;
    else if (units == "m") doc.units = 2;
    else return fail("unknown units " + units);
    if (const J* params = o.get("parameters")) {
        if (!params->is_array()) return fail("parameters must be a list");
        for (const J& row : params->array) {
            Parameter p;
            p.name = row.str("name");
            p.expr = row.str("expr");
            const std::string dim = row.str("dim", "length");
            p.dim = dim == "angle" ? Dim::Angle : dim == "count" ? Dim::Count : dim == "scalar" ? Dim::Scalar : Dim::Length;
            p.comment = row.str("comment");
            if (!valid_name(p.name)) return fail("bad parameter name \"" + p.name + "\"");
            doc.params.push_back(p);
        }
    }
    const J* features = o.get("features");
    if (!features || !features->is_array()) return fail("features must be a list");
    std::set<uint32_t> ids;
    uint32_t max_id = 0;
    for (const J& row : features->array) {
        Feature f;
        std::string why;
        if (!feature_from_json(row, &f, &why)) return fail("feature: " + why);
        if (!ids.insert(f.id).second) return fail("duplicate feature id " + std::to_string(f.id));
        max_id = std::max(max_id, f.id);
        doc.features.push_back(std::move(f));
    }
    // Inputs must name earlier features: a timeline never refers forward.
    std::set<uint32_t> seen;
    for (const Feature& f : doc.features) {
        for (uint32_t g : input_features(f.data))
            if (!seen.count(g)) return fail(f.name + " reads a feature that is not before it");
        for (const BodyKey& b : input_bodies(f.data))
            if (!seen.count(b.feature)) return fail(f.name + " uses a body that is not made before it");
        seen.insert(f.id);
    }
    double marker = (double)doc.features.size();
    if (o.get("marker") && !r.number(o.get("marker"), &marker, "marker")) return fail(r.err);
    if (marker < 0 || marker > (double)doc.features.size() || std::floor(marker) != marker)
        return fail("marker is out of range");
    doc.marker = (size_t)marker;
    double next = (double)max_id + 1;
    if (o.get("next_id") && !r.number(o.get("next_id"), &next, "next_id")) return fail(r.err);
    doc.next_id = (uint32_t)std::max<double>(next, max_id + 1);
    if (const J* styles = o.get("bodies")) {
        if (!styles->is_array()) return fail("bodies must be a list");
        for (const J& row : styles->array) {
            BodyStyle s;
            if (!r.body(row.get("body"), &s.body, "body style")) return fail(r.err);
            s.name = row.str("name");
            s.material = (int)row.num("material", -1);
            s.hidden = row.flag("hidden");
            doc.styles.push_back(s);
        }
    }
    if (const J* mats = o.get("materials")) {
        if (!mats->is_array()) return fail("materials must be a list");
        for (const J& row : mats->array) {
            ImportedMaterial m;
            m.name = row.str("name");
            auto rgb = [&](const char* key, glm::vec3* v) {
                const J* a = row.get(key);
                if (!a || !a->is_array() || a->array.size() != 3) return;
                for (int k = 0; k < 3; ++k) (*v)[k] = (float)a->array[k].number;
            };
            rgb("albedo", &m.albedo);
            rgb("emission", &m.emission);
            m.roughness = (float)row.num("roughness", m.roughness);
            m.metallic = (float)row.num("metallic", m.metallic);
            m.opacity = (float)row.num("opacity", 1.0);
            m.texture = row.str("texture");
            m.texture_state = (ImportedTexture)std::clamp((int)row.num("texture_state", 0), 0, 2);
            doc.materials.push_back(std::move(m));
        }
    }
    std::vector<std::pair<uint32_t, std::string>> feature_errors;
    std::string why;
    if (!resolve(&doc, &feature_errors, &why)) return fail("parameters: " + why);
    *out = std::move(doc);
    return true;
}

bool save_document(const std::string& path, const Document& doc, bool replace, std::string* error) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!replace && fs::exists(path, ec)) {
        if (error) *error = "FILE EXISTS";
        return false;
    }
    const std::string text = alu::json_write(document_to_json(doc));
    const std::string tmp = path + ".tmp-carbon";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            if (error) *error = "CANNOT WRITE " + path;
            return false;
        }
        f.write(text.data(), (std::streamsize)text.size());
        if (!f) {
            if (error) *error = "WRITE FAILED";
            return false;
        }
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(tmp, ec);
        if (error) *error = "CANNOT REPLACE " + path;
        return false;
    }
    return true;
}

bool load_document(const std::string& path, Document* out, std::string* error) {
    alu::JValue v;
    std::string why;
    if (!alu::json_load_file(path, &v, &why)) {
        if (error) *error = why;
        return false;
    }
    return document_from_json(v, out, error);
}

} // namespace photon::cad
