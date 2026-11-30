// Sketches, planes, axes and curves as exact geometry. A sketch becomes real
// edges on its plane (lines, circles, slot arcs, arcs as exact circle arcs,
// splines as the sketch's own cubic B-splines) that share vertices where
// their points coincide, so profiles chain by topology, not by tolerance.
#ifdef SIXP_HAS_OCCT
#include "kernel.hpp"

#include <BOPTools_AlgoTools3D.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepLib.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GCE2d_MakeSegment.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <Geom2d_TrimmedCurve.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_Circle.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <IntTools_Context.hxx>
#include <NCollection_DataMap.hxx>
#include <ShapeFix_Face.hxx>
#include <Standard_Failure.hxx>
#include <TColStd_Array1OfInteger.hxx>
#include <TColStd_Array1OfReal.hxx>
#include <TColgp_Array1OfPnt.hxx>
#include <TColgp_HArray1OfPnt.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Circ.hxx>
#include <gp_Lin2d.hxx>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace photon::cad::kernel {

namespace {

constexpr double kPi = 3.14159265358979323846;

geom::PlaneFrame flipped(geom::PlaneFrame f) {
    f.z = -f.z;
    f.y = glm::cross(f.z, f.x);
    return f;
}

// Polyline of an edge in plane coordinates (for containment tests).
std::vector<glm::dvec2> sample2(const TopoDS_Edge& e, const geom::PlaneFrame& f) {
    std::vector<glm::dvec2> out;
    BRepAdaptor_Curve c(e);
    const double t0 = c.FirstParameter(), t1 = c.LastParameter();
    int n = 2;
    if (c.GetType() != GeomAbs_Line) n = 48;
    for (int i = 0; i < n; ++i) {
        const double t = t0 + (t1 - t0) * (double)i / (double)(n - 1);
        out.push_back(f.to_plane(v3(c.Value(t))));
    }
    if (e.Orientation() == TopAbs_REVERSED) std::reverse(out.begin(), out.end());
    return out;
}

bool inside(const std::vector<glm::dvec2>& poly, const glm::dvec2& p) {
    bool in = false;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++) {
        const glm::dvec2 a = poly[i], b = poly[j];
        if (((a.y > p.y) != (b.y > p.y)) && (p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x))
            in = !in;
    }
    return in;
}

double signed_area(const std::vector<glm::dvec2>& poly) {
    double a = 0.0;
    for (size_t i = 0, j = poly.size() - 1; i < poly.size(); j = i++)
        a += (poly[j].x * poly[i].y - poly[i].x * poly[j].y);
    return 0.5 * a;
}

bool segments_cross(glm::dvec2 a, glm::dvec2 b, glm::dvec2 c, glm::dvec2 d, double eps) {
    auto cross = [](glm::dvec2 u, glm::dvec2 v) { return u.x * v.y - u.y * v.x; };
    const double d1 = cross(b - a, c - a), d2 = cross(b - a, d - a);
    const double d3 = cross(d - c, a - c), d4 = cross(d - c, b - c);
    return ((d1 > eps && d2 < -eps) || (d1 < -eps && d2 > eps)) &&
           ((d3 > eps && d4 < -eps) || (d3 < -eps && d4 > eps));
}

bool polygons_cross(const std::vector<glm::dvec2>& p, const std::vector<glm::dvec2>& q, double eps) {
    for (size_t i = 0; i + 1 < p.size(); ++i)
        for (size_t j = 0; j + 1 < q.size(); ++j)
            if (segments_cross(p[i], p[i + 1], q[j], q[j + 1], eps)) return true;
    return false;
}

struct Loop {
    TopoDS_Wire wire;
    std::vector<glm::dvec2> poly;
    double area = 0.0;
    std::vector<std::string> labels;
};

using LabelMap = NCollection_DataMap<TopoDS_Shape, int, TopTools_ShapeMapHasher>;

TopoDS_Wire wire_of(const std::vector<TopoDS_Edge>& edges) {
    BRepBuilderAPI_MakeWire mw;
    TopTools_ListOfShape l;
    for (const TopoDS_Edge& e : edges) l.Append(e);
    mw.Add(l);
    if (!mw.IsDone()) refuse("PROFILE DOES NOT CONNECT");
    return mw.Wire();
}

std::string min_label(const std::vector<std::string>& labels) {
    std::string best;
    for (const std::string& l : labels)
        if (best.empty() || l < best) best = l;
    return best;
}

} // namespace

geom::PlaneFrame origin_frame(PlaneKind k) {
    geom::PlaneFrame f;
    if (k == PlaneKind::XZ) {
        f.y = {0.0, 0.0, 1.0};
        f.z = {0.0, -1.0, 0.0};
    } else if (k == PlaneKind::YZ) {
        f.x = {0.0, 1.0, 0.0};
        f.y = {0.0, 0.0, 1.0};
        f.z = {1.0, 0.0, 0.0};
    }
    return f;
}

geom::PlaneFrame face_frame(const glm::dvec3& origin, const glm::dvec3& normal) {
    geom::PlaneFrame f;
    f.origin = origin;
    f.z = glm::normalize(normal);
    if (std::fabs(f.z.z) >= 0.9) {
        const glm::dvec3 X(1.0, 0.0, 0.0);
        f.x = glm::normalize(X - glm::dot(X, f.z) * f.z);
    } else {
        f.x = glm::normalize(glm::cross(glm::dvec3(0.0, 0.0, 1.0), f.z));
    }
    f.y = glm::cross(f.z, f.x);
    return f;
}

bool resolve_plane(const State& st, const PlaneRef& ref, geom::PlaneFrame* out, std::string* error) {
    auto fail = [&](const std::string& why) {
        if (error) *error = why;
        return false;
    };
    geom::PlaneFrame f;
    switch (ref.kind) {
        case PlaneKind::XY:
        case PlaneKind::XZ:
        case PlaneKind::YZ:
            f = origin_frame(ref.kind);
            break;
        case PlaneKind::Fixed:
            f = ref.fixed;
            break;
        case PlaneKind::Face: {
            const Body* b = st.body(ref.face.body);
            if (!b) return fail("PLANE BODY " + body_label(ref.face.body) + " IS GONE");
            const int fi = resolve_face(*b, ref.face);
            if (fi < 0) return fail("PLANE FACE " + ref.face.name + " IS GONE");
            TopTools_IndexedMapOfShape faces;
            face_map(b->shape, &faces);
            const TopoDS_Face& face = TopoDS::Face(faces(fi + 1));
            BRepAdaptor_Surface s(face, Standard_False);
            if (s.GetType() != GeomAbs_Plane) return fail("FACE " + ref.face.name + " IS NOT FLAT");
            const gp_Pln p = s.Plane();
            glm::dvec3 n = v3(p.Axis().Direction());
            if (face.Orientation() == TopAbs_REVERSED) n = -n;
            const glm::dvec3 o = v3(p.Location());
            // Origin: the world origin projected onto the plane, so a sketch
            // on a face that slides sideways keeps its coordinates.
            f = face_frame(glm::dot(o, n) * n, n);
            break;
        }
    }
    if (ref.flip) f = flipped(f);
    if (!std::isfinite(ref.offset.value)) return fail("PLANE OFFSET MUST BE FINITE");
    f.origin += f.z * ref.offset.value;
    *out = f;
    return true;
}

SketchGeo build_sketch(const State& st, const SketchF& sk) {
    SketchGeo g;
    std::string why;
    if (!resolve_plane(st, sk.plane, &g.frame, &why)) refuse(why);
    const geom::PlaneFrame& f = g.frame;
    const sketch::Sketch& s = sk.sketch;
    const double tol = std::max(1e-9, 1e-9 * std::max(1.0, s.extent()));

    // One vertex per distinct point position, shared by every line or slot
    // end there, so chains are topology.
    std::vector<std::pair<glm::dvec2, TopoDS_Vertex>> verts;
    auto vertex_at = [&](const glm::dvec2& p) -> TopoDS_Vertex {
        for (auto& [q, v] : verts)
            if (glm::length(q - p) <= tol) return v;
        TopoDS_Vertex v = BRepBuilderAPI_MakeVertex(pnt(f.to_world(p))).Vertex();
        verts.push_back({p, v});
        return v;
    };
    auto line = [&](const glm::dvec2& a, const glm::dvec2& b) -> TopoDS_Edge {
        if (glm::length(b - a) <= tol) return TopoDS_Edge();
        BRepBuilderAPI_MakeEdge me(vertex_at(a), vertex_at(b));
        return me.IsDone() ? me.Edge() : TopoDS_Edge();
    };
    auto arc3 = [&](const glm::dvec2& a, const glm::dvec2& m, const glm::dvec2& b) -> TopoDS_Edge {
        GC_MakeArcOfCircle mk(pnt(f.to_world(a)), pnt(f.to_world(m)), pnt(f.to_world(b)));
        if (!mk.IsDone()) return TopoDS_Edge();
        BRepBuilderAPI_MakeEdge me(mk.Value(), vertex_at(a), vertex_at(b));
        return me.IsDone() ? me.Edge() : TopoDS_Edge();
    };
    auto push = [&](bool construction, const TopoDS_Edge& e, const std::string& label) {
        if (e.IsNull()) return;
        (construction ? g.construction : g.edges).push_back({e, label});
    };

    for (const sketch::Entity& e : s.entities) {
        switch (e.kind) {
            case sketch::EntityKind::Line: {
                push(e.construction, line(s.at(e.a), s.at(e.b)), "L" + std::to_string(e.id));
                break;
            }
            case sketch::EntityKind::Circle: {
                if (!(e.size > tol)) break;
                const glm::dvec2 c = s.at(e.a);
                gp_Circ circ(gp_Ax2(pnt(f.to_world(c)), dir(f.z), dir(f.x)), e.size);
                BRepBuilderAPI_MakeEdge me(circ);
                if (me.IsDone()) push(e.construction, me.Edge(), "C" + std::to_string(e.id));
                break;
            }
            case sketch::EntityKind::Slot: {
                const glm::dvec2 a = s.at(e.a), b = s.at(e.b);
                const double r = 0.5 * e.size;
                if (!(r > tol)) break;
                const std::string base = "S" + std::to_string(e.id);
                const glm::dvec2 d = b - a;
                const double len = glm::length(d);
                if (len <= tol) {
                    gp_Circ circ(gp_Ax2(pnt(f.to_world(a)), dir(f.z), dir(f.x)), r);
                    BRepBuilderAPI_MakeEdge me(circ);
                    if (me.IsDone()) push(e.construction, me.Edge(), base + ".0");
                    break;
                }
                const glm::dvec2 u = d / len, n(-u.y, u.x);
                const glm::dvec2 a1 = a + n * r, a2 = a - n * r, b1 = b + n * r, b2 = b - n * r;
                push(e.construction, line(a2, b2), base + ".0");
                push(e.construction, arc3(b2, b + u * r, b1), base + ".1");
                push(e.construction, line(b1, a1), base + ".2");
                push(e.construction, arc3(a1, a - u * r, a2), base + ".3");
                break;
            }
            case sketch::EntityKind::Arc: {
                // An exact circle arc, counter-clockwise in the plane from a to
                // b. Its ends are the shared vertices; the centre is put on the
                // perpendicular bisector of the two vertex points (it moves by
                // no more than the solver tolerance) so both lie exactly on it.
                const TopoDS_Vertex va = vertex_at(s.at(e.a)), vb = vertex_at(s.at(e.b));
                if (va.IsSame(vb)) break;
                const glm::dvec2 a = f.to_plane(v3(BRep_Tool::Pnt(va)));
                const glm::dvec2 b = f.to_plane(v3(BRep_Tool::Pnt(vb)));
                const glm::dvec2 chord = b - a;
                if (glm::length(chord) <= tol) break;
                const glm::dvec2 m = 0.5 * (a + b);
                const glm::dvec2 n = glm::normalize(glm::dvec2(-chord.y, chord.x));
                const glm::dvec2 c = m + n * glm::dot(s.at(e.c) - m, n);
                const double r = glm::length(a - c);
                if (!(r > tol)) break;
                const double u0 = std::atan2(a.y - c.y, a.x - c.x);
                double sweep = std::atan2(b.y - c.y, b.x - c.x) - u0;
                while (sweep <= 0.0) sweep += 2.0 * kPi;
                while (sweep > 2.0 * kPi) sweep -= 2.0 * kPi;
                Handle(Geom_Circle) circle =
                    new Geom_Circle(gp_Circ(gp_Ax2(pnt(f.to_world(c)), dir(f.z), dir(f.x)), r));
                BRepBuilderAPI_MakeEdge me(circle, va, vb, u0, u0 + sweep);
                if (me.IsDone()) push(e.construction, me.Edge(), "A" + std::to_string(e.id));
                break;
            }
            case sketch::EntityKind::Spline: {
                // The sketch's own cubic (Sketch::spline_bspline): the same
                // poles, knots and multiplicities, so the exact edge, the
                // sketch outline and the mesh profile are one curve.
                std::vector<glm::dvec2> poles;
                std::vector<double> knots;
                std::vector<int> mults;
                if (!s.spline_bspline(e, &poles, &knots, &mults)) break;
                const bool closed = e.a == e.b;
                TColgp_Array1OfPnt P(1, (int)poles.size());
                for (size_t i = 0; i < poles.size(); ++i) P.SetValue((int)i + 1, pnt(f.to_world(poles[i])));
                TColStd_Array1OfReal K(1, (int)knots.size());
                TColStd_Array1OfInteger M(1, (int)mults.size());
                for (size_t i = 0; i < knots.size(); ++i) {
                    K.SetValue((int)i + 1, knots[i]);
                    M.SetValue((int)i + 1, mults[i]);
                }
                Handle(Geom_BSplineCurve) curve;
                try {
                    curve = new Geom_BSplineCurve(P, K, M, 3, closed ? Standard_True : Standard_False);
                } catch (const Standard_Failure&) {
                    break;
                }
                const TopoDS_Vertex va = vertex_at(s.at(e.a));
                const TopoDS_Vertex vb = closed ? va : vertex_at(s.at(e.b));
                if (!closed) {
                    // Exactly through the shared vertices (they are the end poles).
                    curve->SetPole(1, BRep_Tool::Pnt(va));
                    curve->SetPole(curve->NbPoles(), BRep_Tool::Pnt(vb));
                }
                BRepBuilderAPI_MakeEdge me(curve, va, vb, curve->FirstParameter(), curve->LastParameter());
                if (me.IsDone()) push(e.construction, me.Edge(), "N" + std::to_string(e.id));
                break;
            }
        }
    }
    for (size_t k = 0; k < sk.fixed_loops.size(); ++k) {
        const auto& loop = sk.fixed_loops[k];
        for (size_t j = 0; j < loop.size(); ++j)
            push(false, line(loop[j], loop[(j + 1) % loop.size()]),
                 "X" + std::to_string(k) + "." + std::to_string(j));
    }
    // Display outline.
    auto outline = [&](const LabeledEdge& le) {
        std::vector<glm::dvec3> pts;
        BRepAdaptor_Curve c(le.edge);
        const int n = c.GetType() == GeomAbs_Line ? 2 : 64;
        for (int i = 0; i < n; ++i)
            pts.push_back(v3(c.Value(c.FirstParameter() +
                                     (c.LastParameter() - c.FirstParameter()) * i / (double)(n - 1))));
        g.outline.push_back(std::move(pts));
    };
    for (const LabeledEdge& le : g.edges) outline(le);
    return g;
}

std::string label_of(const std::vector<std::pair<TopoDS_Shape, std::string>>& labels,
                     const TopoDS_Shape& edge) {
    for (const auto& [e, l] : labels)
        if (e.IsSame(edge)) return l;
    return {};
}

ProfileFaces profile_faces(const State& st, const ProfileRef& ref) {
    auto it = st.sketches.find(ref.sketch);
    if (it == st.sketches.end()) refuse("PROFILE SKETCH IS MISSING");
    const SketchGeo& g = it->second;
    if (g.edges.empty()) refuse("SKETCH HAS NO PROFILE");
    ProfileFaces out;
    out.frame = g.frame;
    const geom::PlaneFrame& f = g.frame;
    double extent = 1.0;
    for (const auto& line : g.outline)
        for (const glm::dvec3& p : line) extent = std::max(extent, glm::length(f.to_plane(p)));
    const double eps = 1e-10 * extent * extent;

    // --- closed loops by topology -------------------------------------------
    std::vector<Loop> loops;
    std::vector<int> chain_edges; // indices into g.edges of lines/arcs to chain
    std::map<std::string, std::vector<int>> groups; // slot / fixed loop groups
    for (int i = 0; i < (int)g.edges.size(); ++i) {
        const LabeledEdge& le = g.edges[(size_t)i];
        const char k = le.label[0];
        if (BRep_Tool::IsClosed(le.edge)) {
            Loop l;
            l.wire = wire_of({le.edge});
            l.labels = {le.label};
            loops.push_back(l);
        } else if (k == 'S' || k == 'X') {
            groups[le.label.substr(0, le.label.find('.'))].push_back(i);
        } else {
            chain_edges.push_back(i);
        }
    }
    bool branching = false;
    int open_chains = 0;
    for (auto& [name, idx] : groups) {
        std::vector<TopoDS_Edge> es;
        Loop l;
        for (int i : idx) {
            es.push_back(g.edges[(size_t)i].edge);
            l.labels.push_back(g.edges[(size_t)i].label);
        }
        try {
            l.wire = wire_of(es);
        } catch (const Refusal&) {
            branching = true;
            continue;
        }
        if (BRep_Tool::IsClosed(l.wire)) loops.push_back(l);
        else ++open_chains;
    }
    // Lines: walk vertex adjacency; every vertex of a closed chain has degree 2.
    {
        std::map<const void*, std::vector<int>> at; // TShape pointer of a vertex -> edges
        auto vkey = [](const TopoDS_Vertex& v) { return (const void*)v.TShape().get(); };
        for (int i : chain_edges) {
            TopoDS_Vertex a, b;
            TopExp::Vertices(g.edges[(size_t)i].edge, a, b);
            at[vkey(a)].push_back(i);
            at[vkey(b)].push_back(i);
        }
        for (auto& [v, es] : at)
            if (es.size() > 2) branching = true;
        std::set<int> used;
        for (int start : chain_edges) {
            if (used.count(start)) continue;
            std::vector<int> chain = {start};
            used.insert(start);
            bool closed = false, open = false;
            // walk forward from the start edge's second vertex
            TopoDS_Vertex a, b;
            TopExp::Vertices(g.edges[(size_t)start].edge, a, b);
            TopoDS_Vertex cur = b;
            for (;;) {
                const auto& es = at[vkey(cur)];
                if (es.size() != 2) {
                    open = true;
                    break;
                }
                const int next = es[0] == chain.back() ? es[1] : es[0];
                if (next == start) {
                    closed = true;
                    break;
                }
                if (used.count(next)) {
                    open = true;
                    break;
                }
                used.insert(next);
                chain.push_back(next);
                TopoDS_Vertex na, nb;
                TopExp::Vertices(g.edges[(size_t)next].edge, na, nb);
                cur = na.IsSame(cur) ? nb : na;
            }
            if (!closed) {
                // collect the rest of an open chain backwards so it is counted once
                TopoDS_Vertex back = a;
                for (;;) {
                    const auto& es = at[vkey(back)];
                    if (es.size() != 2) break;
                    const int next = es[0] == chain.front() ? es[1] : es[0];
                    if (used.count(next)) break;
                    used.insert(next);
                    chain.insert(chain.begin(), next);
                    TopoDS_Vertex na, nb;
                    TopExp::Vertices(g.edges[(size_t)next].edge, na, nb);
                    back = na.IsSame(back) ? nb : na;
                }
                if (open) ++open_chains;
                continue;
            }
            Loop l;
            std::vector<TopoDS_Edge> es;
            for (int i : chain) {
                es.push_back(g.edges[(size_t)i].edge);
                l.labels.push_back(g.edges[(size_t)i].label);
            }
            l.wire = wire_of(es);
            loops.push_back(l);
        }
    }
    for (Loop& l : loops) {
        for (BRepTools_WireExplorer ex(l.wire); ex.More(); ex.Next()) {
            std::vector<glm::dvec2> s = sample2(ex.Current(), f);
            if (!l.poly.empty() && !s.empty() && glm::length(l.poly.back() - s.front()) < 1e-9 * extent)
                s.erase(s.begin());
            l.poly.insert(l.poly.end(), s.begin(), s.end());
        }
        // Chained edges may run either way round; sample2 already honours
        // edge orientation inside the wire.
        l.area = signed_area(l.poly);
    }
    bool crossing = false;
    for (size_t i = 0; i < loops.size() && !crossing; ++i)
        for (size_t j = i + 1; j < loops.size() && !crossing; ++j)
            if (polygons_cross(loops[i].poly, loops[j].poly, eps)) crossing = true;

    std::vector<std::pair<TopoDS_Shape, std::string>> labels;
    for (const LabeledEdge& le : g.edges) labels.push_back({le.edge, le.label});

    const gp_Pln plane = pln(f);
    if (!branching && !crossing && ref.picks.empty()) {
        // --- nesting: even depth is material, its direct children are holes --
        if (loops.empty())
            refuse(open_chains ? "PROFILE IS OPEN" : "SKETCH HAS NO CLOSED PROFILE");
        std::vector<int> depth(loops.size(), 0), parent(loops.size(), -1);
        for (size_t i = 0; i < loops.size(); ++i) {
            double best = 1e300;
            for (size_t j = 0; j < loops.size(); ++j) {
                if (i == j || loops[i].poly.empty()) continue;
                if (inside(loops[j].poly, loops[i].poly[0]) &&
                    std::fabs(loops[j].area) > std::fabs(loops[i].area)) {
                    ++depth[i];
                    if (std::fabs(loops[j].area) < best) {
                        best = std::fabs(loops[j].area);
                        parent[i] = (int)j;
                    }
                }
            }
        }
        for (size_t i = 0; i < loops.size(); ++i) {
            if (depth[i] % 2) continue;
            BRepBuilderAPI_MakeFace mf(plane, loops[i].wire, Standard_True);
            if (!mf.IsDone()) refuse("PROFILE FACE FAILED");
            for (size_t j = 0; j < loops.size(); ++j)
                if (parent[j] == (int)i && depth[j] == depth[i] + 1) mf.Add(loops[j].wire);
            TopoDS_Face face = mf.Face();
            ShapeFix_Face fix(face);
            fix.FixOrientation();
            fix.Perform();
            face = fix.Face();
            out.faces.push_back(face);
            out.region_tags.push_back(min_label(loops[i].labels));
        }
        out.edge_labels = labels;
        if (out.faces.empty()) refuse("SKETCH HAS NO CLOSED PROFILE");
        return out;
    }

    // --- regions: split a large face by every profile edge --------------------
    const double S = 4.0 * extent + 10.0;
    TopoDS_Face big = BRepBuilderAPI_MakeFace(plane, -S, S, -S, S).Face();
    BRepAlgoAPI_Splitter sp;
    TopTools_ListOfShape args, tools;
    args.Append(big);
    for (const LabeledEdge& le : g.edges) tools.Append(le.edge);
    sp.SetArguments(args);
    sp.SetTools(tools);
    sp.SetNonDestructive(Standard_True);
    sp.Build();
    if (!sp.IsDone()) refuse("PROFILE REGIONS FAILED");
    std::vector<std::pair<TopoDS_Shape, std::string>> split_labels;
    for (const LabeledEdge& le : g.edges) {
        const TopTools_ListOfShape& mod = sp.Modified(le.edge);
        if (mod.IsEmpty()) split_labels.push_back({le.edge, le.label});
        for (TopTools_ListOfShape::Iterator m(mod); m.More(); m.Next())
            split_labels.push_back({m.Value(), le.label});
    }
    Handle(IntTools_Context) ctx = new IntTools_Context();
    struct Region {
        TopoDS_Face face;
        glm::dvec2 inner;
        std::string tag;
    };
    std::vector<Region> regions;
    for (TopExp_Explorer ex(sp.Shape(), TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face& face = TopoDS::Face(ex.Current());
        bool outer = false;
        std::vector<std::string> tags;
        for (TopExp_Explorer ee(face, TopAbs_EDGE); ee.More(); ee.Next()) {
            const std::string l = label_of(split_labels, ee.Current());
            if (l.empty()) outer = true; // an edge of the big face
            else tags.push_back(l);
        }
        if (outer) continue;
        gp_Pnt p;
        gp_Pnt2d p2;
        if (BOPTools_AlgoTools3D::PointInFace(face, p, p2, ctx) != 0) continue;
        regions.push_back({face, f.to_plane(v3(p)), min_label(tags)});
    }
    if (regions.empty()) refuse(open_chains ? "PROFILE IS OPEN" : "SKETCH HAS NO CLOSED PROFILE");
    std::vector<bool> take(regions.size(), false);
    if (!ref.picks.empty()) {
        for (const glm::dvec2& pick : ref.picks) {
            for (size_t r = 0; r < regions.size(); ++r) {
                BRepClass_FaceClassifier cls(regions[r].face, pnt(f.to_world(pick)), 1e-7);
                if (cls.State() == TopAbs_IN || cls.State() == TopAbs_ON) take[r] = true;
            }
        }
        if (std::find(take.begin(), take.end(), true) == take.end())
            refuse("PICKED REGION IS GONE");
    } else if (loops.empty()) {
        std::fill(take.begin(), take.end(), true);
    } else {
        for (size_t r = 0; r < regions.size(); ++r) {
            int count = 0;
            for (const Loop& l : loops)
                if (inside(l.poly, regions[r].inner)) ++count;
            take[r] = count % 2 == 1;
        }
    }
    for (size_t r = 0; r < regions.size(); ++r) {
        if (!take[r]) continue;
        out.faces.push_back(regions[r].face);
        out.region_tags.push_back(regions[r].tag);
    }
    if (out.faces.empty()) refuse("SKETCH HAS NO CLOSED PROFILE");
    out.edge_labels = split_labels;
    return out;
}

gp_Ax1 resolve_axis(const State& st, const AxisRef& ref) {
    gp_Ax1 ax;
    switch (ref.kind) {
        case AxisKind::X: ax = gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0)); break;
        case AxisKind::Y: ax = gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 1, 0)); break;
        case AxisKind::Z: ax = gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)); break;
        case AxisKind::Fixed: ax = gp_Ax1(pnt(ref.origin), dir(ref.dir)); break;
        case AxisKind::SketchLine: {
            auto it = st.sketches.find(ref.sketch);
            if (it == st.sketches.end()) refuse("AXIS SKETCH IS MISSING");
            const std::string want = "L" + std::to_string(ref.entity);
            const LabeledEdge* found = nullptr;
            for (const LabeledEdge& le : it->second.edges)
                if (le.label == want) found = &le;
            for (const LabeledEdge& le : it->second.construction)
                if (le.label == want) found = &le;
            if (!found) refuse("AXIS LINE " + want + " IS GONE");
            TopoDS_Vertex a, b;
            TopExp::Vertices(found->edge, a, b);
            const gp_Pnt pa = BRep_Tool::Pnt(a), pb = BRep_Tool::Pnt(b);
            if (pa.Distance(pb) < 1e-9) refuse("AXIS LINE HAS NO LENGTH");
            ax = gp_Ax1(pa, gp_Dir(gp_Vec(pa, pb)));
            break;
        }
        case AxisKind::Edge: {
            const Body* b = st.body(ref.edge.body);
            if (!b) refuse("AXIS BODY IS GONE");
            const int ei = resolve_edge(*b, ref.edge);
            if (ei < 0) refuse("AXIS EDGE IS GONE");
            TopTools_IndexedMapOfShape edges;
            TopExp::MapShapes(b->shape, TopAbs_EDGE, edges);
            BRepAdaptor_Curve c(TopoDS::Edge(edges(ei + 1)));
            if (c.GetType() == GeomAbs_Line) {
                ax = gp_Ax1(c.Value(c.FirstParameter()), c.Line().Direction());
            } else if (c.GetType() == GeomAbs_Circle) {
                ax = c.Circle().Axis();
            } else {
                refuse("AXIS EDGE MUST BE STRAIGHT OR ROUND");
            }
            break;
        }
    }
    if (ref.flip) ax.Reverse();
    return ax;
}

TopoDS_Wire build_curve(const CurveF& c) {
    const size_t n = c.points.size();
    switch (c.kind) {
        case CurveKind::Polyline: {
            if (n < 2) refuse("POLYLINE NEEDS TWO POINTS");
            BRepBuilderAPI_MakePolygon mp;
            for (const glm::dvec3& p : c.points) mp.Add(pnt(p));
            if (c.closed && n >= 3) mp.Close();
            if (!mp.IsDone()) refuse("POLYLINE FAILED");
            return mp.Wire();
        }
        case CurveKind::Interpolate: {
            if (n < 2) refuse("CURVE NEEDS TWO POINTS");
            Handle(TColgp_HArray1OfPnt) pts = new TColgp_HArray1OfPnt(1, (int)n);
            for (size_t i = 0; i < n; ++i) pts->SetValue((int)i + 1, pnt(c.points[i]));
            for (size_t i = 1; i < n; ++i)
                if (glm::length(c.points[i] - c.points[i - 1]) < 1e-9) refuse("CURVE HAS REPEATED POINTS");
            GeomAPI_Interpolate interp(pts, c.closed && n >= 3, 1e-7);
            interp.Perform();
            if (!interp.IsDone()) refuse("CURVE FAILED");
            return wire_of({BRepBuilderAPI_MakeEdge(interp.Curve()).Edge()});
        }
        case CurveKind::ControlPoints: {
            if (n < 2) refuse("CURVE NEEDS TWO POINTS");
            const int p = std::max(1, std::min(c.degree, (int)n - 1));
            TColgp_Array1OfPnt poles(1, (int)n);
            for (size_t i = 0; i < n; ++i) poles.SetValue((int)i + 1, pnt(c.points[i]));
            Handle(Geom_BSplineCurve) curve;
            if (c.closed && n >= 3) {
                TColStd_Array1OfReal knots(1, (int)n + 1);
                TColStd_Array1OfInteger mults(1, (int)n + 1);
                for (int i = 1; i <= (int)n + 1; ++i) {
                    knots.SetValue(i, (double)(i - 1));
                    mults.SetValue(i, 1);
                }
                curve = new Geom_BSplineCurve(poles, knots, mults, p, Standard_True);
            } else {
                const int nk = (int)n - p + 1;
                TColStd_Array1OfReal knots(1, nk);
                TColStd_Array1OfInteger mults(1, nk);
                for (int i = 1; i <= nk; ++i) {
                    knots.SetValue(i, (double)(i - 1));
                    mults.SetValue(i, (i == 1 || i == nk) ? p + 1 : 1);
                }
                curve = new Geom_BSplineCurve(poles, knots, mults, p);
            }
            return wire_of({BRepBuilderAPI_MakeEdge(curve).Edge()});
        }
        case CurveKind::Circle: {
            if (!(c.radius.value > 0.0)) refuse("CIRCLE RADIUS MUST BE POSITIVE");
            gp_Circ circ(ax2(c.frame), c.radius.value);
            return wire_of({BRepBuilderAPI_MakeEdge(circ).Edge()});
        }
        case CurveKind::Arc: {
            if (n != 3) refuse("ARC NEEDS START, THROUGH AND END");
            GC_MakeArcOfCircle mk(pnt(c.points[0]), pnt(c.points[1]), pnt(c.points[2]));
            if (!mk.IsDone()) refuse("ARC POINTS ARE IN A LINE");
            return wire_of({BRepBuilderAPI_MakeEdge(mk.Value()).Edge()});
        }
        case CurveKind::Helix: {
            const double r = c.radius.value, pitch = c.pitch.value, turns = c.turns.value;
            if (!(r > 0.0) || !(std::fabs(pitch) > 1e-9) || !(turns > 0.0)) refuse("HELIX NEEDS RADIUS, PITCH, TURNS");
            Handle(Geom_CylindricalSurface) cyl =
                new Geom_CylindricalSurface(gp_Ax3(pnt(c.frame.origin), dir(c.frame.z), dir(c.frame.x)), r);
            const gp_Dir2d d(2.0 * kPi, pitch);
            const double len = turns * std::sqrt(4.0 * kPi * kPi + pitch * pitch);
            Handle(Geom2d_TrimmedCurve) seg = GCE2d_MakeSegment(gp_Lin2d(gp_Pnt2d(0, 0), d), 0.0, len);
            TopoDS_Edge e = BRepBuilderAPI_MakeEdge(seg, cyl, 0.0, len).Edge();
            BRepLib::BuildCurves3d(e);
            return wire_of({e});
        }
    }
    refuse("UNKNOWN CURVE");
}

TopoDS_Wire curve_wire(const State& st, const CurveRef& ref, std::vector<LabeledEdge>* labels) {
    if (!ref.edges.empty()) {
        std::vector<TopoDS_Edge> es;
        for (const EdgeRef& er : ref.edges) {
            const Body* b = st.body(er.body);
            if (!b) refuse("CURVE BODY IS GONE");
            const int ei = resolve_edge(*b, er);
            if (ei < 0) refuse("CURVE EDGE " + er.name + " IS GONE");
            TopTools_IndexedMapOfShape edges;
            TopExp::MapShapes(b->shape, TopAbs_EDGE, edges);
            es.push_back(TopoDS::Edge(edges(ei + 1)));
            if (labels) labels->push_back({es.back(), er.name});
        }
        return wire_of(es);
    }
    if (auto it = st.curves.find(ref.feature); it != st.curves.end()) {
        if (labels)
            for (TopExp_Explorer ex(it->second, TopAbs_EDGE); ex.More(); ex.Next())
                labels->push_back({TopoDS::Edge(ex.Current()), "K" + std::to_string(ref.feature)});
        return it->second;
    }
    auto sk = st.sketches.find(ref.feature);
    if (sk == st.sketches.end()) refuse("CURVE INPUT IS MISSING");
    // The chain of sketch edges through `entity` (any edge when 0).
    std::vector<LabeledEdge> all = sk->second.edges;
    all.insert(all.end(), sk->second.construction.begin(), sk->second.construction.end());
    if (all.empty()) refuse("CURVE SKETCH IS EMPTY");
    int start = 0;
    if (ref.entity) {
        start = -1;
        const std::string ids = std::to_string(ref.entity);
        for (int i = 0; i < (int)all.size(); ++i) {
            const std::string& l = all[(size_t)i].label;
            const std::string id = l.substr(1, l.find('.') == std::string::npos ? std::string::npos : l.find('.') - 1);
            if (id == ids && l[0] != 'X') start = i;
        }
        if (start < 0) refuse("CURVE ENTITY IS GONE");
    }
    std::vector<int> chain = {start};
    std::set<int> used = {start};
    bool grew = true;
    while (grew) {
        grew = false;
        for (int i = 0; i < (int)all.size(); ++i) {
            if (used.count(i)) continue;
            TopoDS_Vertex a, b;
            TopExp::Vertices(all[(size_t)i].edge, a, b);
            for (int j : chain) {
                TopoDS_Vertex c, d;
                TopExp::Vertices(all[(size_t)j].edge, c, d);
                if (a.IsSame(c) || a.IsSame(d) || b.IsSame(c) || b.IsSame(d)) {
                    chain.push_back(i);
                    used.insert(i);
                    grew = true;
                    break;
                }
            }
        }
    }
    std::vector<TopoDS_Edge> es;
    for (int i : chain) {
        es.push_back(all[(size_t)i].edge);
        if (labels) labels->push_back(all[(size_t)i]);
    }
    return wire_of(es);
}

} // namespace photon::cad::kernel

#endif // SIXP_HAS_OCCT
