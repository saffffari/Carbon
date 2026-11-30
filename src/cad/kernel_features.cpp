// Every timeline feature, evaluated with OpenCASCADE. Each one takes the
// state before it, builds its result through history-tracked algorithms so
// face names carry forward, validates it, and replaces the bodies it changed.
// Anything wrong throws a Refusal with a short status line.
#ifdef SIXP_HAS_OCCT
#include "kernel.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Defeaturing.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_GTransform.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepFilletAPI_MakeChamfer.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_DraftAngle.hxx>
#include <BRepOffsetAPI_MakeFilling.hxx>
#include <BRepOffsetAPI_MakeOffsetShape.hxx>
#include <BRepOffsetAPI_MakePipe.hxx>
#include <BRepOffsetAPI_MakePipeShell.hxx>
#include <BRepOffsetAPI_MakeThickSolid.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepPrimAPI_MakeTorus.hxx>
#include <BRepTools.hxx>
#include <BRepTools_History.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <GeomConvert.hxx>
#include <GeomFill_BSplineCurves.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_BSplineSurface.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <LocOpe_DPrism.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <ShapeFix_Shape.hxx>
#include <ShapeFix_Solid.hxx>
#include <ShapeUpgrade_UnifySameDomain.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Solid.hxx>
#include <gp_GTrsf.hxx>
#include <gp_Trsf.hxx>

#include <algorithm>
#include <cmath>
#include <set>
#include <sstream>

namespace photon::cad::kernel {

namespace {

constexpr double kPi = 3.14159265358979323846;

std::string fid(uint32_t id) { return "F" + std::to_string(id); }

bool before(const glm::dvec3& a, const glm::dvec3& b) {
    const double eps = 1e-6;
    for (int k = 0; k < 3; ++k) {
        if (a[k] < b[k] - eps) return true;
        if (a[k] > b[k] + eps) return false;
    }
    return false;
}

// Generated-name table: shapes a feature made, looked up by IsSame.
struct Gen {
    std::vector<std::pair<TopoDS_Shape, std::string>> rows;
    void add(const TopoDS_Shape& s, const std::string& name) {
        if (!s.IsNull()) rows.push_back({s, name});
    }
    void add_list(const TopTools_ListOfShape& l, const std::string& name) {
        for (TopTools_ListOfShape::Iterator it(l); it.More(); it.Next())
            if (it.Value().ShapeType() == TopAbs_FACE) add(it.Value(), name);
    }
    // Every face of `s` (a cap given as a face or a compound of faces).
    void add_faces(const TopoDS_Shape& s, const std::string& name) {
        if (s.IsNull()) return;
        for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) add(ex.Current(), name);
    }
    std::function<std::string(const TopoDS_Shape&)> fn() const {
        return [this](const TopoDS_Shape& f) -> std::string {
            for (const auto& [s, n] : rows)
                if (s.IsSame(f)) return n;
            return {};
        };
    }
};

History no_history() {
    static const TopTools_ListOfShape empty;
    History h;
    h.modified = [](const TopoDS_Shape&) -> const TopTools_ListOfShape& { return empty; };
    h.generated = h.modified;
    h.deleted = [](const TopoDS_Shape&) { return false; };
    return h;
}

double model_size(const TopoDS_Shape& s) {
    Bnd_Box b;
    BRepBndLib::Add(s, b, Standard_False);
    if (b.IsVoid()) return 1.0;
    return std::sqrt(b.SquareExtent());
}

void bounds(const TopoDS_Shape& s, glm::dvec3* lo, glm::dvec3* hi) {
    Bnd_Box b;
    BRepBndLib::Add(s, b, Standard_False);
    if (b.IsVoid()) {
        *lo = *hi = glm::dvec3(0.0);
        return;
    }
    b.Get(lo->x, lo->y, lo->z, hi->x, hi->y, hi->z);
}

bool boxes_meet(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    Bnd_Box ba, bb;
    BRepBndLib::Add(a, ba, Standard_False);
    BRepBndLib::Add(b, bb, Standard_False);
    ba.Enlarge(1e-6);
    bb.Enlarge(1e-6);
    return !ba.IsOut(bb);
}

double volume(const TopoDS_Shape& s) {
    GProp_GProps p;
    BRepGProp::VolumeProperties(s, p);
    return p.Mass();
}

int count_solids(const TopoDS_Shape& s) {
    int n = 0;
    for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) ++n;
    return n;
}

TopoDS_Compound compound(const std::vector<TopoDS_Shape>& shapes) {
    TopoDS_Compound c;
    BRep_Builder b;
    b.MakeCompound(c);
    for (const TopoDS_Shape& s : shapes) b.Add(c, s);
    return c;
}

// Names of the faces of `piece`, looked up in a named whole.
std::vector<std::string> names_in(const Named& whole, const TopoDS_Shape& piece) {
    TopTools_IndexedMapOfShape wf, pf;
    face_map(whole.shape, &wf);
    face_map(piece, &pf);
    std::vector<std::string> out((size_t)pf.Extent());
    for (int i = 1; i <= pf.Extent(); ++i) {
        const int k = wf.FindIndex(pf(i));
        out[(size_t)i - 1] = (k > 0 && (size_t)k <= whole.names.size()) ? whole.names[(size_t)k - 1]
                                                                          : "piece." + std::to_string(i);
    }
    make_unique(&out, pf);
    return out;
}

void unify(Body* b) {
    try {
        ShapeUpgrade_UnifySameDomain u(b->shape, Standard_True, Standard_True, Standard_False);
        u.Build();
        const TopoDS_Shape r = u.Shape();
        if (r.IsNull()) return;
        b->face_names = remap({named(*b)}, r, history_of(*u.History()), nullptr,
                              fid(b->modified_by) + ".merged");
        b->shape = r;
    } catch (const Standard_Failure&) {
        // unification is cosmetic; keep the un-merged result
    }
}

// A compound holding exactly one solid is that solid. Booleans return such
// compounds; offset and thick-solid algorithms quietly do nothing with them.
// Exploring the solid visits its faces in the same order, so names stay put.
TopoDS_Shape single_solid(const TopoDS_Shape& s) {
    if (s.IsNull() || s.ShapeType() != TopAbs_COMPOUND) return s;
    TopoDS_Iterator it(s);
    if (!it.More()) return s;
    const TopoDS_Shape first = it.Value();
    it.Next();
    if (it.More() || first.ShapeType() != TopAbs_SOLID) return s;
    return first;
}

// Mandatory validation. A fixable result is fixed (names follow the fix).
void validate(Body* b, const char* what) {
    if (b->shape.IsNull()) refuse(std::string(what) + " PRODUCED NOTHING");
    if (b->kind == BodyKind::Solid) b->shape = single_solid(b->shape);
    TopExp_Explorer any(b->shape, TopAbs_FACE);
    if (!any.More()) refuse(std::string(what) + " PRODUCED NOTHING");
    // An inside-out solid (negative volume) is valid topology but wrong
    // material: turn it the right way out before anything else reads it.
    if (b->kind == BodyKind::Solid) {
        TopExp_Explorer solid(b->shape, TopAbs_SOLID);
        if (solid.More() && volume(b->shape) < 0.0) b->shape.Reverse();
    }
    BRepCheck_Analyzer an(b->shape);
    if (an.IsValid()) return;
    ShapeFix_Shape fix(b->shape);
    fix.Perform();
    const TopoDS_Shape r = fix.Shape();
    BRepCheck_Analyzer an2(r);
    if (!an2.IsValid()) refuse(std::string(what) + " RESULT IS NOT A VALID SOLID");
    b->face_names = remap({named(*b)}, r, history_of(*fix.Context()->History()), nullptr,
                          fid(b->modified_by) + ".fixed");
    b->shape = r;
}

// The transform a document matrix describes: rigid or similarity as gp_Trsf,
// anything else (non-uniform scale) as a general transform.
bool similarity(const glm::dmat4& m, gp_Trsf* out) {
    const glm::dvec3 c0(m[0]), c1(m[1]), c2(m[2]);
    const double s0 = glm::length(c0), s1 = glm::length(c1), s2 = glm::length(c2);
    if (s0 < 1e-12) return false;
    if (std::fabs(s0 - s1) > 1e-9 * s0 || std::fabs(s0 - s2) > 1e-9 * s0) return false;
    if (std::fabs(glm::dot(c0, c1)) > 1e-9 * s0 * s0 || std::fabs(glm::dot(c0, c2)) > 1e-9 * s0 * s0 ||
        std::fabs(glm::dot(c1, c2)) > 1e-9 * s0 * s0)
        return false;
    out->SetValues(m[0][0], m[1][0], m[2][0], m[3][0], m[0][1], m[1][1], m[2][1], m[3][1], m[0][2], m[1][2],
                   m[2][2], m[3][2]);
    return true;
}

// Apply a transform to a named body: returns the moved body with names kept.
Body transformed(const Body& b, const gp_Trsf& t, const std::string& suffix = {}) {
    Body out = b;
    BRepBuilderAPI_Transform tr(b.shape, t, Standard_True, Standard_True); // mesh bodies keep their triangles
    if (!tr.IsDone()) refuse("TRANSFORM FAILED");
    out.shape = tr.Shape();
    out.face_names = remap({named(b)}, out.shape, history_of(tr), nullptr, "moved");
    if (!suffix.empty())
        for (auto& n : out.face_names) n += suffix;
    return out;
}

Body transformed(const Body& b, const glm::dmat4& m, const std::string& suffix = {}) {
    Body out = b;
    gp_Trsf t;
    if (similarity(m, &t)) {
        return transformed(b, t, suffix);
    } else {
        gp_GTrsf g;
        g.SetVectorialPart(gp_Mat(m[0][0], m[1][0], m[2][0], m[0][1], m[1][1], m[2][1], m[0][2], m[1][2], m[2][2]));
        g.SetTranslationPart(gp_XYZ(m[3][0], m[3][1], m[3][2]));
        BRepBuilderAPI_GTransform tr(b.shape, g, Standard_True);
        if (!tr.IsDone()) refuse("TRANSFORM FAILED");
        out.shape = tr.Shape();
        out.face_names = remap({named(b)}, out.shape, history_of(tr), nullptr, "moved");
    }
    if (!suffix.empty())
        for (auto& n : out.face_names) n += suffix;
    return out;
}

gp_Trsf rotation(const gp_Ax1& ax, double deg) {
    gp_Trsf t;
    t.SetRotation(ax, deg * kPi / 180.0);
    return t;
}

gp_Trsf translation(const glm::dvec3& d) {
    gp_Trsf t;
    t.SetTranslation(vec(d));
    return t;
}

// A named shape from parts that do not share faces (a compound).
Named merge_named(const std::vector<Named>& parts) {
    if (parts.size() == 1) return parts[0];
    std::vector<TopoDS_Shape> shapes;
    for (const Named& p : parts) shapes.push_back(p.shape);
    Named out;
    out.shape = compound(shapes);
    TopTools_IndexedMapOfShape all;
    face_map(out.shape, &all);
    out.names.assign((size_t)all.Extent(), std::string());
    for (const Named& p : parts) {
        TopTools_IndexedMapOfShape pf;
        face_map(p.shape, &pf);
        for (int i = 1; i <= pf.Extent(); ++i) {
            const int k = all.FindIndex(pf(i));
            if (k > 0 && (size_t)i <= p.names.size()) out.names[(size_t)k - 1] = p.names[(size_t)i - 1];
        }
    }
    make_unique(&out.names, all);
    return out;
}

const Body& need_body(const State& st, BodyKey k, const char* what) {
    const Body* b = st.body(k);
    if (!b) refuse(std::string(what) + " " + body_label(k) + " IS GONE");
    return *b;
}

TopoDS_Face need_face(const State& st, const FaceRef& ref, uint32_t* body_index = nullptr) {
    const Body& b = need_body(st, ref.body, "BODY");
    const int fi = resolve_face(b, ref);
    if (fi < 0) refuse("FACE " + ref.name + " IS GONE");
    TopTools_IndexedMapOfShape faces;
    face_map(b.shape, &faces);
    if (body_index) *body_index = (uint32_t)fi;
    return TopoDS::Face(faces(fi + 1));
}

TopoDS_Edge need_edge(const State& st, const EdgeRef& ref, std::string* name = nullptr) {
    const Body& b = need_body(st, ref.body, "BODY");
    TopTools_IndexedMapOfShape edges;
    const std::vector<std::string> names = edge_names(b, &edges);
    const int ei = resolve_edge(b, ref);
    if (ei < 0) refuse("EDGE " + ref.name + " IS GONE");
    if (name) *name = names[(size_t)ei];
    return TopoDS::Edge(edges(ei + 1));
}

// Outward plane of a planar face.
geom::PlaneFrame face_plane(const TopoDS_Face& face, const char* what) {
    BRepAdaptor_Surface s(face, Standard_False);
    if (s.GetType() != GeomAbs_Plane) refuse(std::string(what) + " FACE IS NOT FLAT");
    const gp_Pln p = s.Plane();
    glm::dvec3 n = v3(p.Axis().Direction());
    if (face.Orientation() == TopAbs_REVERSED) n = -n;
    return face_frame(v3(p.Location()), n);
}

void replace_body(State* st, const Body& b) {
    for (Body& x : st->bodies)
        if (x.key == b.key) {
            x = b;
            return;
        }
    st->bodies.push_back(b);
}

void remove_body(State* st, BodyKey k) {
    st->bodies.erase(std::remove_if(st->bodies.begin(), st->bodies.end(),
                                    [&](const Body& b) { return b.key == k; }),
                     st->bodies.end());
}

// New bodies from a named tool: touching solids fuse, separate ones become
// separate bodies {feature, k} in positional order.
std::vector<BodyKey> new_bodies(State* st, uint32_t feature, Named tool, BodyKind kind) {
    std::vector<BodyKey> made;
    if (kind == BodyKind::Solid && count_solids(tool.shape) > 1) {
        std::vector<TopoDS_Shape> solids;
        for (TopExp_Explorer ex(tool.shape, TopAbs_SOLID); ex.More(); ex.Next()) solids.push_back(ex.Current());
        TopTools_ListOfShape args, tools;
        args.Append(solids[0]);
        for (size_t i = 1; i < solids.size(); ++i) tools.Append(solids[i]);
        BRepAlgoAPI_Fuse fuse;
        fuse.SetArguments(args);
        fuse.SetTools(tools);
        fuse.SetNonDestructive(Standard_True);
        fuse.Build();
        if (!fuse.IsDone()) refuse("PROFILE PIECES DO NOT FUSE");
        Body tmp;
        tmp.shape = fuse.Shape();
        tmp.modified_by = feature;
        tmp.face_names = remap({tool}, tmp.shape, history_of(fuse), nullptr, fid(feature) + ".new");
        unify(&tmp);
        tool = named(tmp);
    }
    const std::vector<TopoDS_Shape> ps = pieces(tool.shape);
    for (size_t k = 0; k < ps.size(); ++k) {
        Body b;
        b.key = {feature, (uint32_t)k};
        b.shape = ps[k];
        b.face_names = names_in(tool, ps[k]);
        b.kind = kind;
        b.created_by = b.modified_by = feature;
        if (kind == BodyKind::Solid) validate(&b, "NEW BODY");
        replace_body(st, b);
        made.push_back(b.key);
    }
    if (made.empty()) refuse("FEATURE MADE NO BODY");
    return made;
}

// Apply a tool solid to the document by operation.
std::vector<BodyKey> apply_tool(State* st, uint32_t feature, const Named& tool, Op op,
                                const std::vector<BodyKey>& targets_in) {
    if (op == Op::NewBody) return new_bodies(st, feature, tool, BodyKind::Solid);
    std::vector<BodyKey> targets = targets_in;
    if (targets.empty()) {
        for (const Body& b : st->bodies)
            if (b.kind == BodyKind::Solid && boxes_meet(b.shape, tool.shape)) targets.push_back(b.key);
    }
    for (const BodyKey& k : targets) {
        const Body& b = need_body(*st, k, "TARGET");
        if (b.kind != BodyKind::Solid) refuse("TARGET " + body_label(k) + " IS A SURFACE");
    }
    if (targets.empty()) {
        if (op == Op::Join) return new_bodies(st, feature, tool, BodyKind::Solid);
        refuse(op == Op::Cut ? "CUT MISSES EVERYTHING" : "INTERSECT MEETS NOTHING");
    }
    std::vector<BodyKey> changed;
    if (op == Op::Join) {
        const Body& first = need_body(*st, targets[0], "TARGET");
        std::vector<Named> tools = {tool};
        for (size_t i = 1; i < targets.size(); ++i) tools.push_back(named(need_body(*st, targets[i], "TARGET")));
        Body r = boolean(first, tools, Op::Join, feature);
        validate(&r, "JOIN");
        for (size_t i = 1; i < targets.size(); ++i) remove_body(st, targets[i]);
        replace_body(st, r);
        changed.push_back(r.key);
        return changed;
    }
    for (const BodyKey& k : targets) {
        const Body& b = need_body(*st, k, "TARGET");
        const double v0 = volume(b.shape);
        Body r = boolean(b, {tool}, op, feature);
        TopExp_Explorer any(r.shape, TopAbs_FACE);
        if (!any.More()) {
            if (op == Op::Cut) refuse("CUT WOULD REMOVE ALL OF " + body_label(k));
            refuse("INTERSECTION WITH " + body_label(k) + " IS EMPTY");
        }
        const double v1 = volume(r.shape);
        if (op == Op::Cut && std::fabs(v1 - v0) <= 1e-9 * std::max(1.0, std::fabs(v0))) continue;
        validate(&r, op == Op::Cut ? "CUT" : "INTERSECT");
        replace_body(st, r);
        changed.push_back(r.key);
    }
    if (changed.empty()) refuse(op == Op::Cut ? "CUT MISSES EVERYTHING" : "INTERSECT CHANGES NOTHING");
    return changed;
}

// Span of `bodies` (or all solids) along a direction, for THROUGH ALL.
void span(const State& st, const std::vector<BodyKey>& keys, const geom::PlaneFrame& f, double* lo, double* hi) {
    *lo = 1e300;
    *hi = -1e300;
    auto take = [&](const Body& b) {
        glm::dvec3 a, c;
        bounds(b.shape, &a, &c);
        for (int i = 0; i < 8; ++i) {
            const glm::dvec3 p((i & 1) ? c.x : a.x, (i & 2) ? c.y : a.y, (i & 4) ? c.z : a.z);
            const double d = glm::dot(p - f.origin, f.z);
            *lo = std::min(*lo, d);
            *hi = std::max(*hi, d);
        }
    };
    if (keys.empty()) {
        for (const Body& b : st.bodies)
            if (b.kind == BodyKind::Solid) take(b);
    } else {
        for (const BodyKey& k : keys) take(need_body(st, k, "TARGET"));
    }
    if (*lo > *hi) refuse("THROUGH ALL HAS NOTHING TO GO THROUGH");
    const double m = 1e-3 * std::max(1.0, *hi - *lo) + 1e-3;
    *lo -= m;
    *hi += m;
}

// --- solids from profiles ----------------------------------------------------------

Named extrude_tool(const State& st, uint32_t id, const ExtrudeF& e) {
    ProfileFaces pf = profile_faces(st, e.profile);
    const geom::PlaneFrame& f = pf.frame;
    double a = 0.0, b = e.distance.value;
    switch (e.extent) {
        case Extent::Distance: a = 0.0; b = e.distance.value; break;
        case Extent::Symmetric: a = -0.5 * std::fabs(e.distance.value); b = 0.5 * std::fabs(e.distance.value); break;
        case Extent::TwoSides: a = -e.distance2.value; b = e.distance.value; break;
        case Extent::Through:
            if (e.op == Op::NewBody || e.op == Op::Join) refuse("THROUGH ALL CUTS OR INTERSECTS");
            span(st, e.targets, f, &a, &b);
            break;
    }
    if (!std::isfinite(a) || !std::isfinite(b) || std::fabs(b - a) < 1e-9) refuse("EXTRUDE DISTANCE IS ZERO");
    if (a > b) std::swap(a, b);
    const bool tapered = std::fabs(e.taper.value) > 1e-9;
    if (tapered && (e.extent != Extent::Distance)) refuse("TAPER WORKS WITH ONE DISTANCE");
    std::vector<TopoDS_Shape> solids;
    Gen gen;
    const std::string F = fid(id);
    const bool many = pf.faces.size() > 1;
    for (size_t i = 0; i < pf.faces.size(); ++i) {
        const TopoDS_Face& face = pf.faces[i];
        const std::string tag = many ? "." + pf.region_tags[i] : std::string();
        if (tapered) {
            const double h = e.distance.value;
            LocOpe_DPrism dp(face, h, -e.taper.value * kPi / 180.0);
            if (!dp.IsDone()) refuse("TAPERED EXTRUDE FAILED");
            for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
                const std::string l = label_of(pf.edge_labels, ex.Current());
                for (TopTools_ListOfShape::Iterator it(dp.Shapes(ex.Current())); it.More(); it.Next())
                    if (it.Value().ShapeType() == TopAbs_FACE) gen.add(it.Value(), F + ".side." + l);
            }
            gen.add_faces(dp.FirstShape(), F + ".start" + tag);
            gen.add_faces(dp.LastShape(), F + ".end" + tag);
            solids.push_back(dp.Shape());
            continue;
        }
        BRepPrimAPI_MakePrism prism(face, vec(f.z * (b - a)), Standard_False, Standard_True);
        if (!prism.IsDone()) refuse("EXTRUDE FAILED");
        for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
            const std::string l = label_of(pf.edge_labels, ex.Current());
            gen.add_list(prism.Generated(ex.Current()), F + ".side." + (l.empty() ? "edge" : l));
        }
        gen.add_faces(prism.FirstShape(face), F + ".start" + tag);
        gen.add_faces(prism.LastShape(face), F + ".end" + tag);
        solids.push_back(prism.Shape());
    }
    Named tool;
    tool.shape = solids.size() == 1 ? solids[0] : TopoDS_Shape(compound(solids));
    tool.names = remap({}, tool.shape, no_history(), gen.fn(), F + ".face");
    if (!tapered && std::fabs(a) > 1e-12) {
        Body tb;
        tb.shape = tool.shape;
        tb.face_names = tool.names;
        tb = transformed(tb, translation(f.z * a));
        tool = named(tb);
    }
    return tool;
}

Named revolve_tool(const State& st, uint32_t id, const RevolveF& r) {
    ProfileFaces pf = profile_faces(st, r.profile);
    gp_Ax1 ax = resolve_axis(st, r.axis);
    double ang = r.angle.value;
    if (!(std::fabs(ang) > 1e-9)) refuse("REVOLVE ANGLE IS ZERO");
    const bool full = std::fabs(ang) >= 360.0 - 1e-9;
    if (full) ang = 360.0;
    std::vector<TopoDS_Shape> solids;
    Gen gen;
    const std::string F = fid(id);
    for (size_t i = 0; i < pf.faces.size(); ++i) {
        const TopoDS_Face& face = pf.faces[i];
        BRepPrimAPI_MakeRevol rev(face, ax, ang * kPi / 180.0, Standard_False);
        if (!rev.IsDone()) refuse("REVOLVE FAILED — DOES THE PROFILE CROSS THE AXIS?");
        for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
            const std::string l = label_of(pf.edge_labels, ex.Current());
            gen.add_list(rev.Generated(ex.Current()), F + ".side." + (l.empty() ? "edge" : l));
        }
        if (!full) {
            gen.add_faces(rev.FirstShape(face), F + ".start");
            gen.add_faces(rev.LastShape(face), F + ".end");
        }
        solids.push_back(rev.Shape());
    }
    Named tool;
    tool.shape = solids.size() == 1 ? solids[0] : TopoDS_Shape(compound(solids));
    tool.names = remap({}, tool.shape, no_history(), gen.fn(), F + ".face");
    if (r.symmetric && !full) {
        Body tb;
        tb.shape = tool.shape;
        tb.face_names = tool.names;
        tb = transformed(tb, rotation(ax, -0.5 * ang));
        tool = named(tb);
    }
    return tool;
}

Named sweep_tool(const State& st, uint32_t id, const SweepF& s) {
    ProfileFaces pf = profile_faces(st, s.profile);
    TopoDS_Wire path = curve_wire(st, s.path);
    std::vector<TopoDS_Shape> solids;
    Gen gen;
    const std::string F = fid(id);
    for (const TopoDS_Face& face : pf.faces) {
        BRepOffsetAPI_MakePipe pipe(path, face);
        pipe.Build();
        if (!pipe.IsDone()) refuse("SWEEP FAILED");
        for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
            const std::string l = label_of(pf.edge_labels, ex.Current());
            gen.add_list(pipe.Generated(ex.Current()), F + ".side." + (l.empty() ? "edge" : l));
        }
        gen.add_faces(pipe.FirstShape(), F + ".start");
        gen.add_faces(pipe.LastShape(), F + ".end");
        solids.push_back(pipe.Shape());
    }
    Named tool;
    tool.shape = solids.size() == 1 ? solids[0] : TopoDS_Shape(compound(solids));
    tool.names = remap({}, tool.shape, no_history(), gen.fn(), F + ".face");
    return tool;
}

Named loft_tool(const State& st, uint32_t id, const LoftF& l) {
    if (l.sections.size() < 2) refuse("LOFT NEEDS TWO SECTIONS");
    BRepOffsetAPI_ThruSections ts(Standard_True, l.ruled ? Standard_True : Standard_False, 1e-6);
    ts.CheckCompatibility(Standard_True);
    std::vector<std::pair<TopoDS_Wire, std::vector<std::pair<TopoDS_Shape, std::string>>>> wires;
    for (const ProfileRef& p : l.sections) {
        ProfileFaces pf = profile_faces(st, p);
        if (pf.faces.size() != 1) refuse("EACH LOFT SECTION MUST BE ONE REGION");
        TopoDS_Wire w = BRepTools::OuterWire(pf.faces[0]);
        ts.AddWire(w);
        wires.push_back({w, pf.edge_labels});
    }
    ts.Build();
    if (!ts.IsDone()) refuse("LOFT FAILED — SECTIONS DO NOT MATCH");
    Gen gen;
    const std::string F = fid(id);
    for (size_t i = 0; i < wires.size(); ++i)
        for (TopExp_Explorer ex(wires[i].first, TopAbs_EDGE); ex.More(); ex.Next()) {
            const std::string lab = label_of(wires[i].second, ex.Current());
            try {
                gen.add_list(ts.Generated(ex.Current()), F + ".side." + std::to_string(i) + "." + lab);
            } catch (const Standard_Failure&) {
            }
        }
    gen.add_faces(ts.FirstShape(), F + ".start");
    gen.add_faces(ts.LastShape(), F + ".end");
    Named tool;
    tool.shape = ts.Shape();
    tool.names = remap({}, tool.shape, no_history(), gen.fn(), F + ".side");
    return tool;
}

Named primitive_tool(uint32_t id, const PrimitiveF& p) {
    const gp_Ax2 a = ax2(p.frame);
    const double A = p.a.value, B = p.b.value, C = p.c.value;
    TopoDS_Shape s;
    switch (p.kind) {
        case PrimitiveKind::Box:
            if (!(A > 0 && B > 0 && C > 0)) refuse("BOX SIZES MUST BE POSITIVE");
            s = BRepPrimAPI_MakeBox(a, A, B, C).Shape();
            break;
        case PrimitiveKind::Cylinder:
            if (!(A > 0 && B > 0)) refuse("CYLINDER SIZES MUST BE POSITIVE");
            s = BRepPrimAPI_MakeCylinder(a, 0.5 * A, B).Shape();
            break;
        case PrimitiveKind::Sphere:
            if (!(A > 0)) refuse("SPHERE DIAMETER MUST BE POSITIVE");
            s = BRepPrimAPI_MakeSphere(a, 0.5 * A).Shape();
            break;
        case PrimitiveKind::Cone:
            if (!(A >= 0 && B > 0 && C >= 0) || (A == 0 && C == 0)) refuse("CONE SIZES ARE INVALID");
            s = BRepPrimAPI_MakeCone(a, 0.5 * A, 0.5 * C, B).Shape();
            break;
        case PrimitiveKind::Torus:
            if (!(A > B && B > 0)) refuse("TORUS TUBE MUST BE SMALLER THAN THE RING");
            s = BRepPrimAPI_MakeTorus(a, 0.5 * A, 0.5 * B).Shape();
            break;
    }
    const std::string F = fid(id);
    Gen gen;
    for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face& face = TopoDS::Face(ex.Current());
        BRepAdaptor_Surface su(face, Standard_False);
        if (su.GetType() == GeomAbs_Plane) {
            glm::dvec3 n = v3(su.Plane().Axis().Direction());
            if (face.Orientation() == TopAbs_REVERSED) n = -n;
            const double dx = glm::dot(n, p.frame.x), dy = glm::dot(n, p.frame.y), dz = glm::dot(n, p.frame.z);
            std::string w;
            if (dz < -0.5) w = "bottom";
            else if (dz > 0.5) w = "top";
            else if (dx < -0.5) w = "left";
            else if (dx > 0.5) w = "right";
            else if (dy < -0.5) w = "front";
            else if (dy > 0.5) w = "back";
            else w = "flat";
            gen.add(face, F + "." + w);
        } else {
            gen.add(face, F + (su.GetType() == GeomAbs_Sphere || su.GetType() == GeomAbs_Torus ? ".surface" : ".side"));
        }
    }
    Named tool;
    tool.shape = s;
    tool.names = remap({}, s, no_history(), gen.fn(), F + ".face");
    return tool;
}

// --- modifications of existing bodies ------------------------------------------------

template <class Ref>
std::vector<std::pair<BodyKey, std::vector<Ref>>> by_body(const std::vector<Ref>& refs) {
    std::vector<std::pair<BodyKey, std::vector<Ref>>> out;
    for (const Ref& r : refs) {
        auto it = std::find_if(out.begin(), out.end(), [&](const auto& p) { return p.first == r.body; });
        if (it == out.end()) out.push_back({r.body, {r}});
        else it->second.push_back(r);
    }
    return out;
}

std::vector<BodyKey> fillet(State* st, uint32_t id, const FilletF& f) {
    if (f.edges.empty()) refuse("PICK EDGES TO FILLET");
    if (!(f.radius.value > 0.0)) refuse("FILLET RADIUS MUST BE POSITIVE");
    std::vector<BodyKey> changed;
    for (auto& [key, refs] : by_body(f.edges)) {
        const Body& b = need_body(*st, key, "FILLET BODY");
        BRepFilletAPI_MakeFillet mf(b.shape);
        std::vector<std::pair<TopoDS_Edge, std::string>> edges;
        for (const EdgeRef& r : refs) {
            std::string name;
            TopoDS_Edge e = need_edge(*st, r, &name);
            edges.push_back({e, name});
            mf.Add(f.radius.value, e);
        }
        try {
            mf.Build();
        } catch (const Standard_Failure& ex) {
            refuse("FILLET FAILED — RADIUS TOO LARGE?", ex.GetMessageString());
        }
        if (!mf.IsDone()) refuse("FILLET FAILED — RADIUS TOO LARGE?");
        Gen gen;
        const std::string F = fid(id);
        for (auto& [e, name] : edges) {
            gen.add_list(mf.Generated(e), F + ".fillet." + name);
            TopoDS_Vertex v0, v1;
            TopExp::Vertices(e, v0, v1);
            gen.add_list(mf.Generated(v0), F + ".corner");
            gen.add_list(mf.Generated(v1), F + ".corner");
        }
        Body r = b;
        r.shape = mf.Shape();
        r.modified_by = id;
        r.face_names = remap({named(b)}, r.shape, history_of(mf), gen.fn(), F + ".blend");
        validate(&r, "FILLET");
        replace_body(st, r);
        changed.push_back(key);
    }
    return changed;
}

std::vector<BodyKey> chamfer(State* st, uint32_t id, const ChamferF& c) {
    if (c.edges.empty()) refuse("PICK EDGES TO CHAMFER");
    if (!(c.distance.value > 0.0)) refuse("CHAMFER DISTANCE MUST BE POSITIVE");
    std::vector<BodyKey> changed;
    for (auto& [key, refs] : by_body(c.edges)) {
        const Body& b = need_body(*st, key, "CHAMFER BODY");
        BRepFilletAPI_MakeChamfer mc(b.shape);
        std::vector<std::pair<TopoDS_Edge, std::string>> edges;
        for (const EdgeRef& r : refs) {
            std::string name;
            TopoDS_Edge e = need_edge(*st, r, &name);
            edges.push_back({e, name});
            mc.Add(c.distance.value, e);
        }
        try {
            mc.Build();
        } catch (const Standard_Failure& ex) {
            refuse("CHAMFER FAILED — DISTANCE TOO LARGE?", ex.GetMessageString());
        }
        if (!mc.IsDone()) refuse("CHAMFER FAILED — DISTANCE TOO LARGE?");
        Gen gen;
        const std::string F = fid(id);
        for (auto& [e, name] : edges) gen.add_list(mc.Generated(e), F + ".chamfer." + name);
        Body r = b;
        r.shape = mc.Shape();
        r.modified_by = id;
        r.face_names = remap({named(b)}, r.shape, history_of(mc), gen.fn(), F + ".bevel");
        validate(&r, "CHAMFER");
        replace_body(st, r);
        changed.push_back(key);
    }
    return changed;
}

std::vector<BodyKey> shell(State* st, uint32_t id, const ShellF& s) {
    const Body& b = need_body(*st, s.body, "SHELL BODY");
    if (b.kind != BodyKind::Solid) refuse("SHELL NEEDS A SOLID");
    const double t = s.thickness.value;
    if (!(t > 0.0)) refuse("SHELL THICKNESS MUST BE POSITIVE");
    const std::string F = fid(id);
    Body r = b;
    r.modified_by = id;
    if (s.faces.empty()) {
        if (s.outward) refuse("PICK FACES TO OPEN, OR SHELL INWARD");
        BRepOffsetAPI_MakeOffsetShape off;
        off.PerformByJoin(single_solid(b.shape), -t, 1e-6);
        if (!off.IsDone()) refuse("SHELL FAILED — WALL TOO THICK?");
        Gen gen;
        TopTools_IndexedMapOfShape faces;
        face_map(b.shape, &faces);
        for (int i = 1; i <= faces.Extent(); ++i) {
            gen.add_list(off.Modified(faces(i)), F + ".inner." + b.face_names[(size_t)i - 1]);
            gen.add_list(off.Generated(faces(i)), F + ".inner." + b.face_names[(size_t)i - 1]);
        }
        Named inner;
        inner.shape = off.Shape();
        inner.names = remap({}, inner.shape, no_history(), gen.fn(), F + ".inner");
        r = boolean(b, {inner}, Op::Cut, id, false);
    } else {
        TopTools_ListOfShape open;
        for (const FaceRef& fr : s.faces) {
            if (!(fr.body == s.body)) refuse("SHELL FACES MUST BE ON ITS BODY");
            open.Append(need_face(*st, fr));
        }
        BRepOffsetAPI_MakeThickSolid mk;
        try {
            mk.MakeThickSolidByJoin(single_solid(b.shape), open, s.outward ? t : -t, 1e-6);
        } catch (const Standard_Failure& ex) {
            refuse("SHELL FAILED — WALL TOO THICK?", ex.GetMessageString());
        }
        if (!mk.IsDone()) refuse("SHELL FAILED — WALL TOO THICK?");
        Gen gen;
        TopTools_IndexedMapOfShape faces;
        face_map(b.shape, &faces);
        for (int i = 1; i <= faces.Extent(); ++i)
            gen.add_list(mk.Generated(faces(i)), F + ".inner." + b.face_names[(size_t)i - 1]);
        r.shape = mk.Shape();
        r.face_names = remap({named(b)}, r.shape, history_of(mk), gen.fn(), F + ".wall");
    }
    validate(&r, "SHELL");
    if (!s.faces.empty() && !s.outward &&
        std::fabs(volume(r.shape) - volume(b.shape)) <= 1e-9 * std::max(1.0, volume(b.shape))) {
        // OpenCASCADE's thick solid quietly does nothing when an opened face is
        // tangent to a blend (a fillet beside it). Same result, built in two
        // steps: hollow the body by its inward offset, then open each flat face
        // by cutting through the wall with a prism of its offset image.
        const TopoDS_Shape solid = single_solid(b.shape);
        BRepOffsetAPI_MakeOffsetShape off;
        off.PerformByJoin(solid, -t, 1e-6);
        if (!off.IsDone()) refuse("SHELL FAILED — WALL TOO THICK?");
        Gen gen;
        TopTools_IndexedMapOfShape faces;
        face_map(b.shape, &faces);
        for (int i = 1; i <= faces.Extent(); ++i) {
            gen.add_list(off.Modified(faces(i)), F + ".inner." + b.face_names[(size_t)i - 1]);
            gen.add_list(off.Generated(faces(i)), F + ".inner." + b.face_names[(size_t)i - 1]);
        }
        Named inner{off.Shape(), {}};
        inner.names = remap({}, inner.shape, no_history(), gen.fn(), F + ".inner");
        Body hollow = boolean(b, {inner}, Op::Cut, id, false);
        std::vector<Named> openings;
        for (const FaceRef& fr : s.faces) {
            const TopoDS_Face face = need_face(*st, fr);
            const geom::PlaneFrame fp = face_plane(face, "SHELL OPENING");
            TopoDS_Shape image;
            for (const TopTools_ListOfShape* l : {&off.Modified(face), &off.Generated(face)})
                for (TopTools_ListOfShape::Iterator it(*l); it.More() && image.IsNull(); it.Next())
                    if (it.Value().ShapeType() == TopAbs_FACE) image = it.Value();
            if (image.IsNull()) refuse("SHELL CANNOT OPEN " + fr.name);
            BRepPrimAPI_MakePrism prism(image, vec(fp.z * (t * 1.001 + 1e-6)), Standard_True);
            if (!prism.IsDone()) refuse("SHELL CANNOT OPEN " + fr.name);
            Gen pg;
            for (TopExp_Explorer ex(prism.Shape(), TopAbs_FACE); ex.More(); ex.Next())
                pg.add(ex.Current(), F + ".rim." + fr.name);
            Named pn{prism.Shape(), {}};
            pn.names = remap({}, pn.shape, no_history(), pg.fn(), F + ".rim");
            openings.push_back(pn);
        }
        r = boolean(hollow, openings, Op::Cut, id);
        r.modified_by = id;
        validate(&r, "SHELL");
    }
    if (std::fabs(volume(r.shape) - volume(b.shape)) <= 1e-9 * std::max(1.0, volume(b.shape)))
        refuse("SHELL CHANGED NOTHING");
    replace_body(st, r);
    return {r.key};
}

std::vector<BodyKey> draft(State* st, uint32_t id, const DraftF& d) {
    if (d.faces.empty()) refuse("PICK FACES TO DRAFT");
    geom::PlaneFrame np;
    std::string why;
    if (!resolve_plane(*st, d.neutral, &np, &why)) refuse(why);
    std::vector<BodyKey> changed;
    for (auto& [key, refs] : by_body(d.faces)) {
        const Body& b = need_body(*st, key, "DRAFT BODY");
        BRepOffsetAPI_DraftAngle da(b.shape);
        for (const FaceRef& fr : refs) {
            da.Add(need_face(*st, fr), dir(np.z), d.angle.value * kPi / 180.0, pln(np));
            if (!da.AddDone()) refuse("FACE " + fr.name + " CANNOT BE DRAFTED");
        }
        da.Build();
        if (!da.IsDone()) refuse("DRAFT FAILED");
        Body r = b;
        r.shape = da.Shape();
        r.modified_by = id;
        r.face_names = remap({named(b)}, r.shape, history_of(da), nullptr, fid(id) + ".draft");
        validate(&r, "DRAFT");
        replace_body(st, r);
        changed.push_back(key);
    }
    return changed;
}

std::vector<BodyKey> hole(State* st, uint32_t id, const HoleF& h) {
    if (h.points.empty()) refuse("PICK HOLE CENTRES");
    const double r = 0.5 * h.diameter.value;
    if (!(r > 0.0)) refuse("HOLE DIAMETER MUST BE POSITIVE");
    const Body b = need_body(*st, h.face.body, "HOLE BODY");
    const geom::PlaneFrame fp = face_plane(need_face(*st, h.face), "HOLE");
    const double size = model_size(b.shape);
    const double lift = 1e-3 * size + 1e-3; // start above the face: no coplanar cap
    const double depth = h.through ? 2.0 * size + 1.0 : h.depth.value;
    if (!(depth > 0.0)) refuse("HOLE DEPTH MUST BE POSITIVE");
    const std::string F = fid(id);
    // Name a tool primitive's faces: planar ones by height along the
    // drilling axis (upper / lower word), curved ones by one word.
    auto name_prim = [&](const TopoDS_Shape& s, const std::string& H, const char* upper,
                         const char* lower, const char* curved) {
        Named n{s, {}};
        TopTools_IndexedMapOfShape fm;
        face_map(s, &fm);
        double lo = 1e300;
        for (int i = 1; i <= fm.Extent(); ++i) {
            BRepAdaptor_Surface su(TopoDS::Face(fm(i)), Standard_False);
            if (su.GetType() == GeomAbs_Plane) lo = std::min(lo, glm::dot(shape_center(fm(i)), fp.z));
        }
        for (int i = 1; i <= fm.Extent(); ++i) {
            BRepAdaptor_Surface su(TopoDS::Face(fm(i)), Standard_False);
            if (su.GetType() != GeomAbs_Plane) {
                n.names.push_back(H + curved);
                continue;
            }
            const double hgt = glm::dot(shape_center(fm(i)), fp.z);
            n.names.push_back(H + (hgt <= lo + 1e-9 ? lower : upper));
        }
        make_unique(&n.names, fm);
        return n;
    };
    auto fuse_named = [&](const Named& a, const Named& c, const std::string& H) {
        BRepAlgoAPI_Fuse fu;
        TopTools_ListOfShape args, tools;
        args.Append(a.shape);
        tools.Append(c.shape);
        fu.SetArguments(args);
        fu.SetTools(tools);
        fu.SetNonDestructive(Standard_True);
        fu.Build();
        if (!fu.IsDone()) refuse("HOLE HEAD FAILED");
        Named out{fu.Shape(), {}};
        out.names = remap({a, c}, out.shape, history_of(fu), nullptr, H + ".part");
        return out;
    };
    std::vector<Named> tools;
    for (size_t k = 0; k < h.points.size(); ++k) {
        const glm::dvec3 c = h.points[k] - glm::dot(h.points[k] - fp.origin, fp.z) * fp.z;
        const std::string H = F + ".h" + std::to_string(k);
        const gp_Ax2 down(pnt(c + fp.z * lift), dir(-fp.z));
        Named tool = name_prim(BRepPrimAPI_MakeCylinder(down, r, depth + lift).Shape(), H, ".top", ".bottom", ".wall");
        if (h.head == HoleHead::Counterbore) {
            const double hr = 0.5 * h.head_diameter.value, hd = h.head_depth.value;
            if (!(hr > r) || !(hd > 0.0)) refuse("COUNTERBORE MUST BE WIDER THAN THE HOLE");
            Named cb = name_prim(BRepPrimAPI_MakeCylinder(down, hr, hd + lift).Shape(), H, ".top", ".floor", ".cbore");
            tool = fuse_named(tool, cb, H);
        } else if (h.head == HoleHead::Countersink) {
            const double hr = 0.5 * h.head_diameter.value;
            const double ang = h.head_angle.value * kPi / 180.0;
            if (!(hr > r) || !(ang > 0.0 && ang < kPi)) refuse("COUNTERSINK IS INVALID");
            const double hgt = (hr - r) / std::tan(0.5 * ang);
            Named cs = name_prim(
                BRepPrimAPI_MakeCone(down, hr + lift * std::tan(0.5 * ang), r, hgt + lift).Shape(), H, ".top",
                ".seat", ".csink");
            tool = fuse_named(tool, cs, H);
        }
        tools.push_back(tool);
    }
    return apply_tool(st, id, merge_named(tools), Op::Cut, {h.face.body});
}

std::vector<BodyKey> combine(State* st, uint32_t id, const CombineF& c) {
    if (c.tools.empty()) refuse("PICK TOOL BODIES");
    const Body& t = need_body(*st, c.target, "TARGET");
    std::vector<Named> tools;
    for (const BodyKey& k : c.tools) {
        if (k == c.target) refuse("A BODY CANNOT COMBINE WITH ITSELF");
        tools.push_back(named(need_body(*st, k, "TOOL")));
    }
    Body r = boolean(t, tools, c.op == Op::NewBody ? Op::Join : c.op, id);
    TopExp_Explorer any(r.shape, TopAbs_FACE);
    if (!any.More()) refuse("COMBINE LEAVES NOTHING");
    validate(&r, "COMBINE");
    if (!c.keep_tools)
        for (const BodyKey& k : c.tools) remove_body(st, k);
    replace_body(st, r);
    return {r.key};
}

// Copies of bodies under a list of transforms; joined into the original or
// added as new bodies {feature, k}.
std::vector<BodyKey> copies(State* st, uint32_t id, const std::vector<BodyKey>& keys,
                            const std::vector<gp_Trsf>& xf, bool join, const char* tag) {
    if (keys.empty()) refuse("PICK BODIES");
    std::vector<BodyKey> out;
    uint32_t piece = 0;
    for (const BodyKey& k : keys) {
        const Body src = need_body(*st, k, "BODY");
        std::vector<Body> made;
        for (size_t i = 0; i < xf.size(); ++i)
            made.push_back(transformed(src, xf[i], std::string("~") + tag + std::to_string(i + 1)));
        if (join) {
            std::vector<Named> tools;
            for (const Body& m : made) tools.push_back(named(m));
            Body r = boolean(src, tools, Op::Join, id);
            validate(&r, "PATTERN JOIN");
            replace_body(st, r);
            out.push_back(r.key);
        } else {
            for (Body& m : made) {
                m.key = {id, piece++};
                m.created_by = m.modified_by = id;
                for (auto& n : m.face_names) n = n.substr(0, n.rfind('~'));
                replace_body(st, m);
                out.push_back(m.key);
            }
        }
    }
    return out;
}

std::vector<BodyKey> split(State* st, uint32_t id, const SplitF& s) {
    const Body b = need_body(*st, s.body, "SPLIT BODY");
    geom::PlaneFrame f;
    std::string why;
    if (!resolve_plane(*st, s.plane, &f, &why)) refuse(why);
    const double S = 4.0 * model_size(b.shape) + 10.0;
    geom::PlaneFrame c = f;
    const glm::dvec3 center = shape_center(b.shape);
    c.origin = f.origin + (center - f.origin) - glm::dot(center - f.origin, f.z) * f.z;
    TopoDS_Face tool = BRepBuilderAPI_MakeFace(pln(c), -S, S, -S, S).Face();
    BRepAlgoAPI_Splitter sp;
    TopTools_ListOfShape args, tools;
    args.Append(b.shape);
    tools.Append(tool);
    sp.SetArguments(args);
    sp.SetTools(tools);
    sp.SetNonDestructive(Standard_True);
    sp.Build();
    if (!sp.IsDone()) refuse("SPLIT FAILED");
    const std::string F = fid(id);
    auto on_plane = [&](const TopoDS_Shape& face) -> std::string {
        BRepAdaptor_Surface su(TopoDS::Face(face), Standard_False);
        if (su.GetType() != GeomAbs_Plane) return {};
        const glm::dvec3 n = v3(su.Plane().Axis().Direction());
        const double d = glm::dot(v3(su.Plane().Location()) - f.origin, f.z);
        return (std::fabs(std::fabs(glm::dot(n, f.z)) - 1.0) < 1e-9 && std::fabs(d) < 1e-6) ? F + ".cut" : "";
    };
    Named whole{sp.Shape(), {}};
    whole.names = remap({named(b)}, whole.shape, history_of(sp), on_plane, F + ".cut");
    std::vector<TopoDS_Shape> ps = pieces(whole.shape);
    if (ps.size() < 2) refuse("PLANE DOES NOT SPLIT THE BODY");
    // The piece on the positive side keeps the body; the rest are new.
    size_t keep = 0;
    double best = -1e300;
    for (size_t i = 0; i < ps.size(); ++i) {
        const double d = glm::dot(shape_center(ps[i]) - f.origin, f.z);
        if (d > best) {
            best = d;
            keep = i;
        }
    }
    std::vector<BodyKey> out;
    uint32_t piece = 0;
    for (size_t i = 0; i < ps.size(); ++i) {
        Body r = b;
        r.shape = ps[i];
        r.face_names = names_in(whole, ps[i]);
        r.modified_by = id;
        if (i != keep) {
            r.key = {id, piece++};
            r.created_by = id;
        }
        validate(&r, "SPLIT");
        replace_body(st, r);
        out.push_back(r.key);
    }
    return out;
}

std::vector<BodyKey> delete_faces(State* st, uint32_t id, const DeleteFaceF& d) {
    if (d.faces.empty()) refuse("PICK FACES TO DELETE");
    std::vector<BodyKey> changed;
    for (auto& [key, refs] : by_body(d.faces)) {
        const Body& b = need_body(*st, key, "BODY");
        TopTools_ListOfShape faces;
        for (const FaceRef& fr : refs) faces.Append(need_face(*st, fr));
        BRepAlgoAPI_Defeaturing df;
        df.SetShape(b.shape);
        df.AddFacesToRemove(faces);
        df.SetRunParallel(Standard_True);
        df.SetToFillHistory(Standard_True);
        df.Build();
        if (!df.IsDone() || df.HasErrors()) refuse("CANNOT HEAL WITHOUT THOSE FACES");
        Body r = b;
        r.shape = df.Shape();
        r.modified_by = id;
        r.face_names = remap({named(b)}, r.shape, history_of(df), nullptr, fid(id) + ".healed");
        validate(&r, "DELETE FACE");
        replace_body(st, r);
        changed.push_back(key);
    }
    return changed;
}

std::vector<BodyKey> press_pull(State* st, uint32_t id, const PressPullF& p) {
    const double d = p.distance.value;
    if (!(std::fabs(d) > 1e-9)) refuse("PRESS PULL DISTANCE IS ZERO");
    const Body& b = need_body(*st, p.face.body, "BODY");
    uint32_t fi = 0;
    const TopoDS_Face face = need_face(*st, p.face, &fi);
    const geom::PlaneFrame fp = face_plane(face, "PRESS PULL");
    const std::string F = fid(id);
    const std::string face_name = b.face_names[fi];
    std::vector<std::string> enames = edge_names(b);
    TopTools_IndexedMapOfShape bedges;
    TopExp::MapShapes(b.shape, TopAbs_EDGE, bedges);
    BRepPrimAPI_MakePrism prism(face, vec(fp.z * d), Standard_True, Standard_True);
    if (!prism.IsDone()) refuse("PRESS PULL FAILED");
    Gen gen;
    for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
        const int k = bedges.FindIndex(ex.Current());
        const std::string en = k > 0 ? enames[(size_t)k - 1] : std::string("edge");
        gen.add_list(prism.Generated(ex.Current()), F + ".side." + en);
    }
    // The moved face keeps its own name: what was sketched on it follows.
    gen.add_faces(prism.LastShape(), face_name);
    gen.add_faces(prism.FirstShape(), F + ".base");
    Named tool{prism.Shape(), {}};
    tool.names = remap({}, tool.shape, no_history(), gen.fn(), F + ".face");
    Body r = boolean(b, {tool}, d > 0 ? Op::Join : Op::Cut, id);
    validate(&r, "PRESS PULL");
    replace_body(st, r);
    return {r.key};
}

std::vector<BodyKey> import_bodies(State* st, uint32_t id, const ImportF& im) {
    TopoDS_Shape shape;
    BRep_Builder builder;
    std::istringstream in(im.brep);
    try {
        BRepTools::Read(shape, in, builder);
    } catch (const Standard_Failure&) {
        refuse("IMPORTED GEOMETRY IS DAMAGED");
    }
    if (shape.IsNull()) refuse("IMPORTED GEOMETRY IS EMPTY");
    std::vector<BodyKey> out;
    uint32_t piece = 0;
    auto add = [&](const TopoDS_Shape& s, BodyKind kind) {
        Body b;
        b.key = {id, piece++};
        b.shape = s;
        b.kind = kind;
        b.created_by = b.modified_by = id;
        TopTools_IndexedMapOfShape faces;
        face_map(s, &faces);
        for (int i = 1; i <= faces.Extent(); ++i) b.face_names.push_back(fid(id) + ".f" + std::to_string(i - 1));
        replace_body(st, b);
        out.push_back(b.key);
    };
    std::vector<TopoDS_Shape> solids;
    for (TopExp_Explorer ex(shape, TopAbs_SOLID); ex.More(); ex.Next()) solids.push_back(ex.Current());
    for (const TopoDS_Shape& s : solids) add(s, BodyKind::Solid);
    std::vector<TopoDS_Shape> loose;
    for (TopExp_Explorer ex(shape, TopAbs_SHELL, TopAbs_SOLID); ex.More(); ex.Next()) loose.push_back(ex.Current());
    for (TopExp_Explorer ex(shape, TopAbs_FACE, TopAbs_SHELL); ex.More(); ex.Next()) loose.push_back(ex.Current());
    if (im.mesh) { // a mesh: each object / material group is its own body
        for (const TopoDS_Shape& f : loose) add(f, BodyKind::Surface);
    } else if (!loose.empty()) {
        add(loose.size() == 1 ? loose[0] : TopoDS_Shape(compound(loose)), BodyKind::Surface);
    }
    if (out.empty()) refuse("IMPORT HAS NO SOLIDS OR SURFACES");
    return out;
}

Handle(Geom_BSplineCurve) bspline_of(const TopoDS_Wire& w) {
    std::vector<TopoDS_Edge> es;
    for (TopExp_Explorer ex(w, TopAbs_EDGE); ex.More(); ex.Next()) es.push_back(TopoDS::Edge(ex.Current()));
    if (es.size() != 1) refuse("EDGE SURFACE CURVES MUST BE SINGLE CURVES");
    double t0 = 0, t1 = 0;
    Handle(Geom_Curve) c = BRep_Tool::Curve(es[0], t0, t1);
    if (c.IsNull()) refuse("CURVE HAS NO GEOMETRY");
    Handle(Geom_TrimmedCurve) tc = new Geom_TrimmedCurve(c, t0, t1);
    return GeomConvert::CurveToBSplineCurve(tc);
}

std::vector<BodyKey> surface(State* st, uint32_t id, const SurfaceF& s) {
    const std::string F = fid(id);
    TopoDS_Shape shape;
    Gen gen;
    std::vector<std::pair<TopoDS_Wire, std::vector<LabeledEdge>>> wires;
    for (const CurveRef& c : s.curves) {
        std::vector<LabeledEdge> labels;
        TopoDS_Wire w = curve_wire(*st, c, &labels);
        wires.push_back({w, labels});
    }
    switch (s.kind) {
        case SurfaceKind::Loft: {
            if (wires.size() < 2) refuse("LOFT NEEDS TWO CURVES");
            BRepOffsetAPI_ThruSections ts(Standard_False, s.ruled ? Standard_True : Standard_False, 1e-6);
            ts.CheckCompatibility(Standard_True);
            for (auto& w : wires) ts.AddWire(w.first);
            ts.Build();
            if (!ts.IsDone()) refuse("LOFT FAILED — CURVES DO NOT MATCH");
            shape = ts.Shape();
            break;
        }
        case SurfaceKind::Sweep1:
        case SurfaceKind::Sweep2: {
            const size_t need = s.kind == SurfaceKind::Sweep1 ? 1 : 2;
            if (s.rails.size() != need) refuse(need == 1 ? "SWEEP1 NEEDS ONE RAIL" : "SWEEP2 NEEDS TWO RAILS");
            if (wires.empty()) refuse("SWEEP NEEDS A PROFILE CURVE");
            BRepOffsetAPI_MakePipeShell ps(curve_wire(*st, s.rails[0]));
            if (need == 2) ps.SetMode(curve_wire(*st, s.rails[1]), Standard_True);
            for (auto& w : wires) ps.Add(w.first);
            ps.Build();
            if (!ps.IsDone()) refuse("SWEEP FAILED");
            shape = ps.Shape();
            break;
        }
        case SurfaceKind::Revolve: {
            if (wires.empty()) refuse("REVOLVE NEEDS A CURVE");
            const double ang = std::fabs(s.angle.value) >= 360.0 - 1e-9 ? 360.0 : s.angle.value;
            BRepPrimAPI_MakeRevol rev(wires[0].first, resolve_axis(*st, s.axis), ang * kPi / 180.0);
            if (!rev.IsDone()) refuse("REVOLVE FAILED");
            shape = rev.Shape();
            break;
        }
        case SurfaceKind::Extrude: {
            if (wires.empty()) refuse("EXTRUDE NEEDS A CURVE");
            const glm::dvec3 d = glm::normalize(s.direction) * s.distance.value;
            BRepPrimAPI_MakePrism pr(wires[0].first, vec(d));
            if (!pr.IsDone()) refuse("EXTRUDE FAILED");
            shape = pr.Shape();
            break;
        }
        case SurfaceKind::Planar: {
            if (wires.empty()) refuse("PLANAR SURFACE NEEDS A CLOSED CURVE");
            BRepBuilderAPI_MakeFace mf(wires[0].first, Standard_True);
            if (!mf.IsDone()) refuse("CURVE IS NOT CLOSED AND FLAT");
            for (size_t i = 1; i < wires.size(); ++i) mf.Add(wires[i].first);
            shape = mf.Face();
            break;
        }
        case SurfaceKind::Patch: {
            if (wires.empty()) refuse("PATCH NEEDS BOUNDARY CURVES");
            BRepOffsetAPI_MakeFilling fill;
            int n = 0;
            for (auto& w : wires)
                for (TopExp_Explorer ex(w.first, TopAbs_EDGE); ex.More(); ex.Next()) {
                    fill.Add(TopoDS::Edge(ex.Current()), GeomAbs_C0);
                    ++n;
                }
            if (n < 2) refuse("PATCH NEEDS A CLOSED BOUNDARY");
            fill.Build();
            if (!fill.IsDone()) refuse("PATCH FAILED — IS THE BOUNDARY CLOSED?");
            shape = fill.Shape();
            break;
        }
        case SurfaceKind::EdgeSurface: {
            if (wires.size() < 2 || wires.size() > 4) refuse("EDGE SURFACE TAKES 2 TO 4 CURVES");
            std::vector<Handle(Geom_BSplineCurve)> cs;
            for (auto& w : wires) cs.push_back(bspline_of(w.first));
            GeomFill_BSplineCurves fill;
            try {
                if (cs.size() == 2) fill.Init(cs[0], cs[1], GeomFill_CoonsStyle);
                else if (cs.size() == 3) fill.Init(cs[0], cs[1], cs[2], GeomFill_CoonsStyle);
                else fill.Init(cs[0], cs[1], cs[2], cs[3], GeomFill_CoonsStyle);
            } catch (const Standard_Failure&) {
                refuse("EDGE CURVES MUST MEET END TO END");
            }
            BRepBuilderAPI_MakeFace mf(fill.Surface(), 1e-6);
            if (!mf.IsDone()) refuse("EDGE SURFACE FAILED");
            shape = mf.Face();
            break;
        }
        case SurfaceKind::Offset: {
            const Body& b = need_body(*st, s.body, "OFFSET BODY");
            BRepOffsetAPI_MakeOffsetShape off;
            off.PerformBySimple(b.shape, s.distance.value);
            if (!off.IsDone()) refuse("OFFSET FAILED");
            shape = off.Shape();
            break;
        }
    }
    Named n{shape, {}};
    n.names = remap({}, shape, no_history(), gen.fn(), F + ".srf");
    Body b;
    b.key = {id, 0};
    b.shape = shape;
    b.face_names = n.names;
    b.kind = BodyKind::Surface;
    b.created_by = b.modified_by = id;
    replace_body(st, b);
    return {b.key};
}

// Sew bodies; a closed result becomes a solid.
Body sewn(const std::vector<const Body*>& bodies, uint32_t id, const std::vector<Named>& extra = {}) {
    double size = 1.0;
    for (const Body* b : bodies) size = std::max(size, model_size(b->shape));
    BRepBuilderAPI_Sewing sew(1e-6 * size + 1e-7);
    std::vector<Named> inputs;
    for (const Body* b : bodies) {
        sew.Add(b->shape);
        inputs.push_back(named(*b));
    }
    for (const Named& e : extra) {
        sew.Add(e.shape);
        inputs.push_back(e);
    }
    sew.Perform();
    TopoDS_Shape r = sew.SewedShape();
    if (r.IsNull()) refuse("JOIN FAILED");
    TopTools_ListOfShape scratch;
    History h;
    h.modified = [&sew, &scratch](const TopoDS_Shape& s) -> const TopTools_ListOfShape& {
        scratch.Clear();
        if (sew.IsModified(s)) scratch.Append(sew.Modified(s));
        return scratch;
    };
    h.deleted = [](const TopoDS_Shape&) { return false; };
    Body out = *bodies[0];
    out.modified_by = id;
    out.face_names = remap(inputs, r, h, nullptr, fid(id) + ".joined");
    out.shape = r;
    out.kind = BodyKind::Surface;
    // A single closed shell becomes a solid.
    std::vector<TopoDS_Shell> shells;
    for (TopExp_Explorer ex(r, TopAbs_SHELL); ex.More(); ex.Next()) shells.push_back(TopoDS::Shell(ex.Current()));
    if (shells.size() == 1 && BRep_Tool::IsClosed(shells[0])) {
        BRepBuilderAPI_MakeSolid ms(shells[0]);
        if (ms.IsDone()) {
            ShapeFix_Solid fix(ms.Solid());
            fix.Perform();
            const TopoDS_Shape solid = fix.Solid();
            if (!solid.IsNull() && volume(solid) > 0.0) {
                out.face_names = remap({named(out)}, solid, no_history(), nullptr, fid(id) + ".joined");
                out.shape = solid;
                out.kind = BodyKind::Solid;
            }
        }
    }
    return out;
}

std::vector<BodyKey> join(State* st, uint32_t id, const JoinF& j) {
    if (j.bodies.size() < 2) refuse("PICK TWO OR MORE SURFACES");
    std::vector<const Body*> bodies;
    for (const BodyKey& k : j.bodies) bodies.push_back(&need_body(*st, k, "BODY"));
    Body r = sewn(bodies, id);
    if (r.kind == BodyKind::Solid) validate(&r, "JOIN");
    for (size_t i = 1; i < j.bodies.size(); ++i) remove_body(st, j.bodies[i]);
    replace_body(st, r);
    return {r.key};
}

std::vector<BodyKey> cap(State* st, uint32_t id, const CapF& c) {
    if (c.bodies.empty()) refuse("PICK A SURFACE TO CAP");
    std::vector<BodyKey> out;
    for (const BodyKey& k : c.bodies) {
        const Body& b = need_body(*st, k, "BODY");
        ShapeAnalysis_FreeBounds fb(b.shape, 1e-6 * model_size(b.shape) + 1e-7, Standard_False, Standard_False);
        std::vector<Named> caps;
        int n = 0;
        for (TopExp_Explorer ex(fb.GetClosedWires(), TopAbs_WIRE); ex.More(); ex.Next()) {
            BRepBuilderAPI_MakeFace mf(TopoDS::Wire(ex.Current()), Standard_True);
            if (!mf.IsDone()) continue;
            caps.push_back({mf.Face(), {fid(id) + ".cap" + std::to_string(n++)}});
        }
        if (caps.empty()) refuse("NO FLAT OPENINGS TO CAP");
        Body r = sewn({&b}, id, caps);
        if (r.kind != BodyKind::Solid) refuse("CAPPED SURFACE IS STILL OPEN");
        validate(&r, "CAP");
        replace_body(st, r);
        out.push_back(r.key);
    }
    return out;
}

std::vector<BodyKey> thicken(State* st, uint32_t id, const ThickenF& t) {
    const Body& b = need_body(*st, t.body, "THICKEN BODY");
    const double th = t.thickness.value;
    if (!(std::fabs(th) > 1e-9)) refuse("THICKNESS IS ZERO");
    TopoDS_Shape base = b.shape;
    if (t.both) {
        BRepOffsetAPI_MakeOffsetShape off;
        off.PerformBySimple(base, -0.5 * th);
        if (!off.IsDone()) refuse("THICKEN FAILED");
        base = off.Shape();
    }
    BRepOffsetAPI_MakeThickSolid mk;
    mk.MakeThickSolidBySimple(base, th);
    if (!mk.IsDone()) refuse("THICKEN FAILED");
    Body r = b;
    r.shape = mk.Shape();
    r.kind = BodyKind::Solid;
    r.modified_by = id;
    r.face_names = remap({named(b)}, r.shape, t.both ? no_history() : history_of(mk), nullptr, fid(id) + ".thick");
    validate(&r, "THICKEN");
    replace_body(st, r);
    return {r.key};
}

template <class... Ts>
struct overloaded : Ts... {
    using Ts::operator()...;
};
template <class... Ts>
overloaded(Ts...) -> overloaded<Ts...>;

} // namespace

std::vector<TopoDS_Shape> pieces(const TopoDS_Shape& s) {
    std::vector<TopoDS_Shape> out;
    for (TopExp_Explorer ex(s, TopAbs_SOLID); ex.More(); ex.Next()) out.push_back(ex.Current());
    if (out.empty())
        for (TopExp_Explorer ex(s, TopAbs_SHELL); ex.More(); ex.Next()) out.push_back(ex.Current());
    if (out.empty())
        for (TopExp_Explorer ex(s, TopAbs_FACE); ex.More(); ex.Next()) out.push_back(ex.Current());
    std::vector<std::pair<glm::dvec3, TopoDS_Shape>> keyed;
    for (const TopoDS_Shape& p : out) keyed.push_back({shape_center(p), p});
    std::stable_sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return before(a.first, b.first); });
    out.clear();
    for (auto& [c, p] : keyed) out.push_back(p);
    return out;
}

TopoDS_Shape checked(const TopoDS_Shape& s, const char* what) {
    Body b;
    b.shape = s;
    TopTools_IndexedMapOfShape faces;
    face_map(s, &faces);
    b.face_names.assign((size_t)faces.Extent(), "x");
    validate(&b, what);
    return b.shape;
}

Body boolean(const Body& target, const std::vector<Named>& tools, Op op, uint32_t feature, bool merge) {
    TopTools_ListOfShape args, tls;
    args.Append(target.shape);
    for (const Named& t : tools) tls.Append(t.shape);
    std::unique_ptr<BRepAlgoAPI_BooleanOperation> alg;
    switch (op) {
        case Op::Join:
        case Op::NewBody: alg = std::make_unique<BRepAlgoAPI_Fuse>(); break;
        case Op::Cut: alg = std::make_unique<BRepAlgoAPI_Cut>(); break;
        case Op::Intersect: alg = std::make_unique<BRepAlgoAPI_Common>(); break;
    }
    alg->SetArguments(args);
    alg->SetTools(tls);
    alg->SetNonDestructive(Standard_True);
    alg->SetRunParallel(Standard_True);
    try {
        alg->Build();
    } catch (const Standard_Failure& ex) {
        refuse("BOOLEAN FAILED", ex.GetMessageString());
    }
    if (!alg->IsDone() || alg->HasErrors()) refuse("BOOLEAN FAILED");
    std::vector<Named> inputs = {named(target)};
    inputs.insert(inputs.end(), tools.begin(), tools.end());
    Body out = target;
    out.shape = alg->Shape();
    out.modified_by = feature;
    out.face_names = remap(inputs, out.shape, history_of(*alg), nullptr, fid(feature) + ".new");
    if (merge) unify(&out);
    return out;
}

std::vector<BodyKey> apply(State* st, const Feature& feature) {
    const uint32_t id = feature.id;
    return std::visit(
        overloaded{
            [&](const SketchF& s) -> std::vector<BodyKey> {
                st->sketches[id] = build_sketch(*st, s);
                return {};
            },
            [&](const ExtrudeF& e) { return apply_tool(st, id, extrude_tool(*st, id, e), e.op, e.targets); },
            [&](const RevolveF& r) { return apply_tool(st, id, revolve_tool(*st, id, r), r.op, r.targets); },
            [&](const SweepF& s) { return apply_tool(st, id, sweep_tool(*st, id, s), s.op, s.targets); },
            [&](const LoftF& l) { return apply_tool(st, id, loft_tool(*st, id, l), l.op, l.targets); },
            [&](const FilletF& f) { return fillet(st, id, f); },
            [&](const ChamferF& c) { return chamfer(st, id, c); },
            [&](const ShellF& s) { return shell(st, id, s); },
            [&](const DraftF& d) { return draft(st, id, d); },
            [&](const HoleF& h) { return hole(st, id, h); },
            [&](const CombineF& c) { return combine(st, id, c); },
            [&](const MirrorF& m) -> std::vector<BodyKey> {
                geom::PlaneFrame f;
                std::string why;
                if (!resolve_plane(*st, m.plane, &f, &why)) refuse(why);
                gp_Trsf t;
                t.SetMirror(gp_Ax2(pnt(f.origin), dir(f.z)));
                return copies(st, id, m.bodies, {t}, m.join, "m");
            },
            [&](const PatternF& p) -> std::vector<BodyKey> {
                const int n = (int)std::llround(p.count.value);
                if (n < 2) refuse("PATTERN COUNT MUST BE 2 OR MORE");
                if (n > 1000) refuse("PATTERN COUNT IS TOO LARGE");
                std::vector<gp_Trsf> xf;
                if (p.kind == PatternKind::Linear) {
                    if (glm::length(p.direction) < 1e-12) refuse("PATTERN DIRECTION IS ZERO");
                    const glm::dvec3 step = glm::normalize(p.direction) * p.spacing.value;
                    for (int i = 1; i < n; ++i) xf.push_back(translation(step * (double)i));
                } else {
                    const gp_Ax1 ax = resolve_axis(*st, p.axis);
                    const double total = p.angle.value;
                    const bool full = std::fabs(std::fabs(total) - 360.0) < 1e-9;
                    const double step = full ? total / n : total / (n - 1);
                    for (int i = 1; i < n; ++i) xf.push_back(rotation(ax, step * i));
                }
                return copies(st, id, p.bodies, xf, p.join, "p");
            },
            [&](const MoveF& m) -> std::vector<BodyKey> {
                if (m.bodies.empty()) refuse("PICK BODIES TO MOVE");
                if (m.copy) {
                    gp_Trsf t;
                    if (!similarity(m.matrix, &t)) refuse("A COPY CANNOT SCALE UNEVENLY");
                    return copies(st, id, m.bodies, {t}, false, "c");
                }
                std::vector<BodyKey> out;
                for (const BodyKey& k : m.bodies) {
                    Body r = transformed(need_body(*st, k, "BODY"), m.matrix);
                    r.modified_by = id;
                    replace_body(st, r);
                    out.push_back(k);
                }
                return out;
            },
            [&](const SplitF& s) { return split(st, id, s); },
            [&](const DeleteFaceF& d) { return delete_faces(st, id, d); },
            [&](const PressPullF& p) { return press_pull(st, id, p); },
            [&](const PrimitiveF& p) { return apply_tool(st, id, primitive_tool(id, p), p.op, p.targets); },
            [&](const DeleteBodyF& d) -> std::vector<BodyKey> {
                if (d.bodies.empty()) refuse("PICK BODIES TO DELETE");
                for (const BodyKey& k : d.bodies) {
                    need_body(*st, k, "BODY");
                    remove_body(st, k);
                }
                return {};
            },
            [&](const ImportF& im) { return import_bodies(st, id, im); },
            [&](const CurveF& c) -> std::vector<BodyKey> {
                st->curves[id] = build_curve(c);
                return {};
            },
            [&](const SurfaceF& s) { return surface(st, id, s); },
            [&](const JoinF& j) { return join(st, id, j); },
            [&](const CapF& c) { return cap(st, id, c); },
            [&](const ThickenF& t) { return thicken(st, id, t); },
        },
        feature.data);
}

} // namespace photon::cad::kernel

#endif // SIXP_HAS_OCCT
