#include "document.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>

namespace photon::cad {

std::string body_label(BodyKey k) {
    if (!k.valid()) return "-";
    std::string s = "B" + std::to_string(k.feature);
    if (k.piece) s += "." + std::to_string(k.piece);
    return s;
}

bool parse_body_label(const std::string& s, BodyKey* out) {
    if (s.size() < 2 || (s[0] != 'B' && s[0] != 'b')) return false;
    char* e = nullptr;
    const unsigned long f = std::strtoul(s.c_str() + 1, &e, 10);
    if (e == s.c_str() + 1 || f == 0) return false;
    unsigned long piece = 0;
    if (*e == '.') {
        const char* b = e + 1;
        piece = std::strtoul(b, &e, 10);
        if (e == b) return false;
    }
    if (*e) return false;
    out->feature = (uint32_t)f;
    out->piece = (uint32_t)piece;
    return true;
}

const char* op_word(Op op) {
    switch (op) {
        case Op::NewBody: return "NEW BODY";
        case Op::Join: return "JOIN";
        case Op::Cut: return "CUT";
        case Op::Intersect: return "INTERSECT";
    }
    return "?";
}

const char* extent_word(Extent e) {
    switch (e) {
        case Extent::Distance: return "DISTANCE";
        case Extent::Symmetric: return "SYMMETRIC";
        case Extent::TwoSides: return "TWO SIDES";
        case Extent::Through: return "THROUGH ALL";
    }
    return "?";
}

const char* primitive_word(PrimitiveKind k) {
    switch (k) {
        case PrimitiveKind::Box: return "BOX";
        case PrimitiveKind::Cylinder: return "CYLINDER";
        case PrimitiveKind::Sphere: return "SPHERE";
        case PrimitiveKind::Cone: return "CONE";
        case PrimitiveKind::Torus: return "TORUS";
    }
    return "?";
}

const char* curve_word(CurveKind k) {
    switch (k) {
        case CurveKind::Interpolate: return "CURVE";
        case CurveKind::ControlPoints: return "CONTROL CURVE";
        case CurveKind::Polyline: return "POLYLINE";
        case CurveKind::Circle: return "CIRCLE";
        case CurveKind::Arc: return "ARC";
        case CurveKind::Helix: return "HELIX";
    }
    return "?";
}

const char* surface_word(SurfaceKind k) {
    switch (k) {
        case SurfaceKind::Loft: return "LOFT SURFACE";
        case SurfaceKind::Sweep1: return "SWEEP1";
        case SurfaceKind::Sweep2: return "SWEEP2";
        case SurfaceKind::Revolve: return "REVOLVE SURFACE";
        case SurfaceKind::Extrude: return "EXTRUDE CURVE";
        case SurfaceKind::Planar: return "PLANAR SURFACE";
        case SurfaceKind::Patch: return "PATCH";
        case SurfaceKind::EdgeSurface: return "EDGE SURFACE";
        case SurfaceKind::Offset: return "OFFSET SURFACE";
    }
    return "?";
}

namespace {

template <class... Ts>
struct overloaded : Ts... {
    using Ts::operator()...;
};
template <class... Ts>
overloaded(Ts...) -> overloaded<Ts...>;

// Name stem for new features ("Extrude", "Fillet").
const char* stem(const FeatureData& d) {
    return std::visit(
        overloaded{
            [](const SketchF&) { return "Sketch"; },
            [](const ExtrudeF&) { return "Extrude"; },
            [](const RevolveF&) { return "Revolve"; },
            [](const SweepF&) { return "Sweep"; },
            [](const LoftF&) { return "Loft"; },
            [](const FilletF&) { return "Fillet"; },
            [](const ChamferF&) { return "Chamfer"; },
            [](const ShellF&) { return "Shell"; },
            [](const DraftF&) { return "Draft"; },
            [](const HoleF&) { return "Hole"; },
            [](const CombineF&) { return "Combine"; },
            [](const MirrorF&) { return "Mirror"; },
            [](const PatternF&) { return "Pattern"; },
            [](const MoveF&) { return "Move"; },
            [](const SplitF&) { return "Split"; },
            [](const DeleteFaceF&) { return "DeleteFace"; },
            [](const PressPullF&) { return "PressPull"; },
            [](const PrimitiveF& p) {
                switch (p.kind) {
                    case PrimitiveKind::Box: return "Box";
                    case PrimitiveKind::Cylinder: return "Cylinder";
                    case PrimitiveKind::Sphere: return "Sphere";
                    case PrimitiveKind::Cone: return "Cone";
                    case PrimitiveKind::Torus: return "Torus";
                }
                return "Primitive";
            },
            [](const DeleteBodyF&) { return "Delete"; },
            [](const ImportF&) { return "Import"; },
            [](const CurveF& c) {
                switch (c.kind) {
                    case CurveKind::Interpolate: return "Curve";
                    case CurveKind::ControlPoints: return "ControlCurve";
                    case CurveKind::Polyline: return "Polyline";
                    case CurveKind::Circle: return "Circle";
                    case CurveKind::Arc: return "Arc";
                    case CurveKind::Helix: return "Helix";
                }
                return "Curve";
            },
            [](const SurfaceF& s) {
                switch (s.kind) {
                    case SurfaceKind::Loft: return "LoftSurface";
                    case SurfaceKind::Sweep1: return "Sweep1";
                    case SurfaceKind::Sweep2: return "Sweep2";
                    case SurfaceKind::Revolve: return "RevolveSurface";
                    case SurfaceKind::Extrude: return "ExtrudeCurve";
                    case SurfaceKind::Planar: return "PlanarSurface";
                    case SurfaceKind::Patch: return "Patch";
                    case SurfaceKind::EdgeSurface: return "EdgeSurface";
                    case SurfaceKind::Offset: return "OffsetSurface";
                }
                return "Surface";
            },
            [](const JoinF&) { return "Join"; },
            [](const CapF&) { return "Cap"; },
            [](const ThickenF&) { return "Thicken"; },
        },
        d);
}

void add_face_bodies(const std::vector<FaceRef>& faces, std::vector<BodyKey>* out) {
    for (const FaceRef& f : faces) out->push_back(f.body);
}
void add_edge_bodies(const std::vector<EdgeRef>& edges, std::vector<BodyKey>* out) {
    for (const EdgeRef& e : edges) out->push_back(e.body);
}
void add_plane(const PlaneRef& p, std::vector<BodyKey>* out) {
    if (p.kind == PlaneKind::Face) out->push_back(p.face.body);
}
void add_axis(const AxisRef& a, std::vector<BodyKey>* out) {
    if (a.kind == AxisKind::Edge) out->push_back(a.edge.body);
}
void add_curve(const CurveRef& c, std::vector<BodyKey>* out) { add_edge_bodies(c.edges, out); }

} // namespace

const char* kind_word(const FeatureData& d) {
    return std::visit(
        overloaded{
            [](const SketchF&) { return "SKETCH"; },
            [](const ExtrudeF&) { return "EXTRUDE"; },
            [](const RevolveF&) { return "REVOLVE"; },
            [](const SweepF&) { return "SWEEP"; },
            [](const LoftF&) { return "LOFT"; },
            [](const FilletF&) { return "FILLET"; },
            [](const ChamferF&) { return "CHAMFER"; },
            [](const ShellF&) { return "SHELL"; },
            [](const DraftF&) { return "DRAFT"; },
            [](const HoleF&) { return "HOLE"; },
            [](const CombineF&) { return "COMBINE"; },
            [](const MirrorF&) { return "MIRROR"; },
            [](const PatternF&) { return "PATTERN"; },
            [](const MoveF&) { return "MOVE"; },
            [](const SplitF&) { return "SPLIT"; },
            [](const DeleteFaceF&) { return "DELETE FACE"; },
            [](const PressPullF&) { return "PRESS PULL"; },
            [](const PrimitiveF& p) { return primitive_word(p.kind); },
            [](const DeleteBodyF&) { return "DELETE"; },
            [](const ImportF&) { return "IMPORT"; },
            [](const CurveF& c) { return curve_word(c.kind); },
            [](const SurfaceF& s) { return surface_word(s.kind); },
            [](const JoinF&) { return "JOIN"; },
            [](const CapF&) { return "CAP"; },
            [](const ThickenF&) { return "THICKEN"; },
        },
        d);
}

const char* kind_key(const FeatureData& d) {
    return std::visit(
        overloaded{
            [](const SketchF&) { return "sketch"; },
            [](const ExtrudeF&) { return "extrude"; },
            [](const RevolveF&) { return "revolve"; },
            [](const SweepF&) { return "sweep"; },
            [](const LoftF&) { return "loft"; },
            [](const FilletF&) { return "fillet"; },
            [](const ChamferF&) { return "chamfer"; },
            [](const ShellF&) { return "shell"; },
            [](const DraftF&) { return "draft"; },
            [](const HoleF&) { return "hole"; },
            [](const CombineF&) { return "combine"; },
            [](const MirrorF&) { return "mirror"; },
            [](const PatternF&) { return "pattern"; },
            [](const MoveF&) { return "move"; },
            [](const SplitF&) { return "split"; },
            [](const DeleteFaceF&) { return "delete_face"; },
            [](const PressPullF&) { return "press_pull"; },
            [](const PrimitiveF&) { return "primitive"; },
            [](const DeleteBodyF&) { return "delete_body"; },
            [](const ImportF&) { return "import"; },
            [](const CurveF&) { return "curve"; },
            [](const SurfaceF&) { return "surface"; },
            [](const JoinF&) { return "join"; },
            [](const CapF&) { return "cap"; },
            [](const ThickenF&) { return "thicken"; },
        },
        d);
}

const Feature* Document::feature(uint32_t id) const {
    for (const Feature& f : features)
        if (f.id == id) return &f;
    return nullptr;
}

Feature* Document::feature(uint32_t id) {
    for (Feature& f : features)
        if (f.id == id) return &f;
    return nullptr;
}

int Document::index_of(uint32_t id) const {
    for (size_t k = 0; k < features.size(); ++k)
        if (features[k].id == id) return (int)k;
    return -1;
}

uint32_t Document::add(Feature f) {
    f.id = next_id++;
    if (f.name.empty()) {
        // Count existing features of the same stem for a friendly default name.
        const std::string s = stem(f.data);
        int n = 1;
        std::set<std::string> taken;
        for (const Feature& g : features) taken.insert(g.name);
        while (taken.count(s + std::to_string(n))) ++n;
        f.name = s + std::to_string(n);
    }
    const size_t at = std::min(marker, features.size());
    features.insert(features.begin() + (long)at, std::move(f));
    marker = at + 1;
    return features[at].id;
}

std::vector<uint32_t> Document::dependents(uint32_t id) const {
    std::vector<uint32_t> out;
    for (const Feature& f : features) {
        if (f.id == id) continue;
        bool uses = false;
        for (uint32_t g : input_features(f.data))
            if (g == id) uses = true;
        for (const BodyKey& b : input_bodies(f.data))
            if (b.feature == id) uses = true;
        if (uses) out.push_back(f.id);
    }
    return out;
}

bool Document::remove(uint32_t id, std::string* error) {
    const int at = index_of(id);
    if (at < 0) {
        if (error) *error = "NO SUCH FEATURE";
        return false;
    }
    for (uint32_t d : dependents(id)) {
        const Feature* g = feature(d);
        if (g && !g->suppressed) {
            if (error) *error = g->name + " USES " + features[(size_t)at].name;
            return false;
        }
    }
    features.erase(features.begin() + at);
    if (marker > (size_t)at) --marker;
    return true;
}

const BodyStyle* Document::style(BodyKey b) const {
    for (const BodyStyle& s : styles)
        if (s.body == b) return &s;
    return nullptr;
}

BodyStyle& Document::style_for(BodyKey b) {
    for (BodyStyle& s : styles)
        if (s.body == b) return s;
    styles.push_back({b, {}, -1, false});
    return styles.back();
}

const Parameter* Document::param(const std::string& name) const {
    for (const Parameter& p : params)
        if (p.name == name) return &p;
    return nullptr;
}

namespace {

template <class FD, class Fn>
void visit_exprs(FD& d, Fn&& fn) {
    std::visit(
        [&](auto& f) {
            using T = std::decay_t<decltype(f)>;
            if constexpr (std::is_same_v<T, SketchF>) {
                fn(f.plane.offset, Dim::Length, "offset");
            } else if constexpr (std::is_same_v<T, ExtrudeF>) {
                fn(f.distance, Dim::Length, "distance");
                fn(f.distance2, Dim::Length, "distance 2");
                fn(f.taper, Dim::Angle, "taper");
            } else if constexpr (std::is_same_v<T, RevolveF>) {
                fn(f.angle, Dim::Angle, "angle");
            } else if constexpr (std::is_same_v<T, FilletF>) {
                fn(f.radius, Dim::Length, "radius");
            } else if constexpr (std::is_same_v<T, ChamferF>) {
                fn(f.distance, Dim::Length, "distance");
            } else if constexpr (std::is_same_v<T, ShellF>) {
                fn(f.thickness, Dim::Length, "thickness");
            } else if constexpr (std::is_same_v<T, DraftF>) {
                fn(f.angle, Dim::Angle, "angle");
                fn(f.neutral.offset, Dim::Length, "plane offset");
            } else if constexpr (std::is_same_v<T, HoleF>) {
                fn(f.diameter, Dim::Length, "diameter");
                fn(f.depth, Dim::Length, "depth");
                fn(f.head_diameter, Dim::Length, "head diameter");
                fn(f.head_depth, Dim::Length, "head depth");
                fn(f.head_angle, Dim::Angle, "head angle");
            } else if constexpr (std::is_same_v<T, MirrorF>) {
                fn(f.plane.offset, Dim::Length, "plane offset");
            } else if constexpr (std::is_same_v<T, PatternF>) {
                fn(f.count, Dim::Count, "count");
                fn(f.spacing, Dim::Length, "spacing");
                fn(f.angle, Dim::Angle, "angle");
            } else if constexpr (std::is_same_v<T, SplitF>) {
                fn(f.plane.offset, Dim::Length, "plane offset");
            } else if constexpr (std::is_same_v<T, PressPullF>) {
                fn(f.distance, Dim::Length, "distance");
            } else if constexpr (std::is_same_v<T, PrimitiveF>) {
                switch (f.kind) {
                    case PrimitiveKind::Box:
                        fn(f.a, Dim::Length, "length");
                        fn(f.b, Dim::Length, "width");
                        fn(f.c, Dim::Length, "height");
                        break;
                    case PrimitiveKind::Cylinder:
                        fn(f.a, Dim::Length, "diameter");
                        fn(f.b, Dim::Length, "height");
                        break;
                    case PrimitiveKind::Sphere:
                        fn(f.a, Dim::Length, "diameter");
                        break;
                    case PrimitiveKind::Cone:
                        fn(f.a, Dim::Length, "base diameter");
                        fn(f.b, Dim::Length, "height");
                        fn(f.c, Dim::Length, "top diameter");
                        break;
                    case PrimitiveKind::Torus:
                        fn(f.a, Dim::Length, "ring diameter");
                        fn(f.b, Dim::Length, "tube diameter");
                        break;
                }
            } else if constexpr (std::is_same_v<T, CurveF>) {
                if (f.kind == CurveKind::Circle || f.kind == CurveKind::Helix)
                    fn(f.radius, Dim::Length, "radius");
                if (f.kind == CurveKind::Helix) {
                    fn(f.pitch, Dim::Length, "pitch");
                    fn(f.turns, Dim::Scalar, "turns");
                }
            } else if constexpr (std::is_same_v<T, SurfaceF>) {
                if (f.kind == SurfaceKind::Revolve) fn(f.angle, Dim::Angle, "angle");
                if (f.kind == SurfaceKind::Extrude || f.kind == SurfaceKind::Offset)
                    fn(f.distance, Dim::Length, "distance");
            } else if constexpr (std::is_same_v<T, ThickenF>) {
                fn(f.thickness, Dim::Length, "thickness");
            }
        },
        d);
}

} // namespace

void for_each_expr(FeatureData& d, const std::function<void(Expr&, Dim, const char*)>& fn) {
    visit_exprs(d, fn);
}

void for_each_expr(const FeatureData& d,
                   const std::function<void(const Expr&, Dim, const char*)>& fn) {
    visit_exprs(d, fn);
}

bool resolve(Document* doc, std::vector<std::pair<uint32_t, std::string>>* feature_errors,
             std::string* error) {
    if (!resolve_parameters(&doc->params, doc->unit_mm(), error)) return false;
    std::map<std::string, const Parameter*> by_name;
    for (const Parameter& p : doc->params) by_name[p.name] = &p;
    Lookup look = [&](const std::string& n, double* v, Dim* d) {
        auto it = by_name.find(n);
        if (it == by_name.end()) return false;
        *v = it->second->value;
        *d = it->second->dim;
        return true;
    };
    for (Feature& f : doc->features) {
        std::string first;
        for_each_expr(f.data, [&](Expr& e, Dim dim, const char* label) {
            if (e.text.empty()) return; // literal value, nothing to evaluate
            double v = 0.0;
            std::string why;
            if (eval(e.text, dim, doc->unit_mm(), look, &v, &why)) {
                e.value = v;
            } else if (first.empty()) {
                first = std::string(label) + ": " + why;
            }
        });
        if (!first.empty() && feature_errors) feature_errors->push_back({f.id, first});
    }
    return true;
}

std::vector<BodyKey> input_bodies(const FeatureData& d) {
    std::vector<BodyKey> out;
    std::visit(
        [&](const auto& f) {
            using T = std::decay_t<decltype(f)>;
            if constexpr (std::is_same_v<T, SketchF>) {
                add_plane(f.plane, &out);
            } else if constexpr (std::is_same_v<T, ExtrudeF> || std::is_same_v<T, LoftF> ||
                                 std::is_same_v<T, SweepF> || std::is_same_v<T, PrimitiveF>) {
                out.insert(out.end(), f.targets.begin(), f.targets.end());
                if constexpr (std::is_same_v<T, SweepF>) add_curve(f.path, &out);
            } else if constexpr (std::is_same_v<T, RevolveF>) {
                out.insert(out.end(), f.targets.begin(), f.targets.end());
                add_axis(f.axis, &out);
            } else if constexpr (std::is_same_v<T, FilletF> || std::is_same_v<T, ChamferF>) {
                add_edge_bodies(f.edges, &out);
            } else if constexpr (std::is_same_v<T, ShellF>) {
                out.push_back(f.body);
                add_face_bodies(f.faces, &out);
            } else if constexpr (std::is_same_v<T, DraftF>) {
                add_face_bodies(f.faces, &out);
                add_plane(f.neutral, &out);
            } else if constexpr (std::is_same_v<T, HoleF>) {
                out.push_back(f.face.body);
            } else if constexpr (std::is_same_v<T, CombineF>) {
                out.push_back(f.target);
                out.insert(out.end(), f.tools.begin(), f.tools.end());
            } else if constexpr (std::is_same_v<T, MirrorF>) {
                out.insert(out.end(), f.bodies.begin(), f.bodies.end());
                add_plane(f.plane, &out);
            } else if constexpr (std::is_same_v<T, PatternF>) {
                out.insert(out.end(), f.bodies.begin(), f.bodies.end());
                add_axis(f.axis, &out);
            } else if constexpr (std::is_same_v<T, MoveF> || std::is_same_v<T, DeleteBodyF> ||
                                 std::is_same_v<T, JoinF> || std::is_same_v<T, CapF>) {
                out.insert(out.end(), f.bodies.begin(), f.bodies.end());
            } else if constexpr (std::is_same_v<T, SplitF>) {
                out.push_back(f.body);
                add_plane(f.plane, &out);
            } else if constexpr (std::is_same_v<T, DeleteFaceF>) {
                add_face_bodies(f.faces, &out);
            } else if constexpr (std::is_same_v<T, PressPullF>) {
                out.push_back(f.face.body);
            } else if constexpr (std::is_same_v<T, SurfaceF>) {
                for (const CurveRef& c : f.curves) add_curve(c, &out);
                for (const CurveRef& c : f.rails) add_curve(c, &out);
                add_axis(f.axis, &out);
                if (f.body.valid()) out.push_back(f.body);
            } else if constexpr (std::is_same_v<T, ThickenF>) {
                out.push_back(f.body);
            }
        },
        d);
    out.erase(std::remove_if(out.begin(), out.end(), [](const BodyKey& b) { return !b.valid(); }),
              out.end());
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<uint32_t> input_features(const FeatureData& d) {
    std::vector<uint32_t> out;
    auto curve = [&](const CurveRef& c) {
        if (c.feature) out.push_back(c.feature);
    };
    auto axis = [&](const AxisRef& a) {
        if (a.kind == AxisKind::SketchLine && a.sketch) out.push_back(a.sketch);
    };
    std::visit(
        [&](const auto& f) {
            using T = std::decay_t<decltype(f)>;
            if constexpr (std::is_same_v<T, ExtrudeF>) {
                out.push_back(f.profile.sketch);
            } else if constexpr (std::is_same_v<T, RevolveF>) {
                out.push_back(f.profile.sketch);
                axis(f.axis);
            } else if constexpr (std::is_same_v<T, SweepF>) {
                out.push_back(f.profile.sketch);
                curve(f.path);
            } else if constexpr (std::is_same_v<T, LoftF>) {
                for (const ProfileRef& p : f.sections) out.push_back(p.sketch);
            } else if constexpr (std::is_same_v<T, PatternF>) {
                axis(f.axis);
            } else if constexpr (std::is_same_v<T, SurfaceF>) {
                for (const CurveRef& c : f.curves) curve(c);
                for (const CurveRef& c : f.rails) curve(c);
                axis(f.axis);
            }
        },
        d);
    out.erase(std::remove(out.begin(), out.end(), 0u), out.end());
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

} // namespace photon::cad
