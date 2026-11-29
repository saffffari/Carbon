// Stable topological names for exact faces and edges (GEOMETRY.md "Exact
// modeling core / Naming"). A feature that refers to a face or an edge
// stores its name; replay resolves the name in the new result. Names come
// from feature history: a face keeps the name of the face it was modified
// from, a split face gets "#k" pieces in positional order, merged faces keep
// the oldest name, and faces a feature creates are named by that feature
// ("F7.fillet.<edge>", "F3.side.L2"). Edges are named by the two faces they
// separate.
#ifdef SIXP_HAS_OCCT
#include "kernel.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeShape.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRepTools_History.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <map>

namespace photon::cad::kernel {

void refuse(const std::string& message, const std::string& detail) {
    throw Refusal{message, detail};
}

gp_Pnt pnt(const glm::dvec3& v) { return gp_Pnt(v.x, v.y, v.z); }
gp_Dir dir(const glm::dvec3& v) {
    if (glm::length(v) < 1e-300) refuse("ZERO DIRECTION");
    return gp_Dir(v.x, v.y, v.z);
}
gp_Vec vec(const glm::dvec3& v) { return gp_Vec(v.x, v.y, v.z); }
glm::dvec3 v3(const gp_Pnt& p) { return {p.X(), p.Y(), p.Z()}; }
glm::dvec3 v3(const gp_Dir& d) { return {d.X(), d.Y(), d.Z()}; }
glm::dvec3 v3(const gp_Vec& d) { return {d.X(), d.Y(), d.Z()}; }
gp_Ax2 ax2(const geom::PlaneFrame& f) { return gp_Ax2(pnt(f.origin), dir(f.z), dir(f.x)); }
gp_Pln pln(const geom::PlaneFrame& f) { return gp_Pln(gp_Ax3(pnt(f.origin), dir(f.z), dir(f.x))); }

Body* State::body(BodyKey k) {
    for (Body& b : bodies)
        if (b.key == k) return &b;
    return nullptr;
}

const Body* State::body(BodyKey k) const {
    for (const Body& b : bodies)
        if (b.key == k) return &b;
    return nullptr;
}

History history_of(BRepBuilderAPI_MakeShape& maker) {
    History h;
    BRepBuilderAPI_MakeShape* m = &maker;
    h.modified = [m](const TopoDS_Shape& s) -> const TopTools_ListOfShape& { return m->Modified(s); };
    h.generated = [m](const TopoDS_Shape& s) -> const TopTools_ListOfShape& { return m->Generated(s); };
    h.deleted = [m](const TopoDS_Shape& s) { return m->IsDeleted(s); };
    return h;
}

History history_of(const BRepTools_History& hist) {
    History h;
    const BRepTools_History* p = &hist;
    h.modified = [p](const TopoDS_Shape& s) -> const TopTools_ListOfShape& { return p->Modified(s); };
    h.generated = [p](const TopoDS_Shape& s) -> const TopTools_ListOfShape& { return p->Generated(s); };
    h.deleted = [p](const TopoDS_Shape& s) { return p->IsRemoved(s); };
    return h;
}

Named named(const Body& b) { return {b.shape, b.face_names}; }

void face_map(const TopoDS_Shape& s, TopTools_IndexedMapOfShape* out) {
    out->Clear();
    if (!s.IsNull()) TopExp::MapShapes(s, TopAbs_FACE, *out);
}

glm::dvec3 shape_center(const TopoDS_Shape& s) {
    if (s.IsNull()) return glm::dvec3(0.0);
    try {
        if (s.ShapeType() == TopAbs_EDGE) {
            BRepAdaptor_Curve c(TopoDS::Edge(s));
            const double t = 0.5 * (c.FirstParameter() + c.LastParameter());
            return v3(c.Value(t));
        }
        if (s.ShapeType() == TopAbs_FACE) {
            GProp_GProps props;
            BRepGProp::SurfaceProperties(s, props);
            if (props.Mass() > 1e-18) return v3(props.CentreOfMass());
        }
        Bnd_Box box;
        BRepBndLib::Add(s, box, Standard_False);
        if (box.IsVoid()) return glm::dvec3(0.0);
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        return {0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (z0 + z1)};
    } catch (const Standard_Failure&) {
        return glm::dvec3(0.0);
    }
}

namespace {

// Lexicographic with a small tolerance so float noise cannot reorder pieces.
bool before(const glm::dvec3& a, const glm::dvec3& b) {
    const double eps = 1e-6;
    for (int k = 0; k < 3; ++k) {
        if (a[k] < b[k] - eps) return true;
        if (a[k] > b[k] + eps) return false;
    }
    return false;
}

// "F12.side.L3" -> 12; names without a feature prefix sort last.
uint64_t feature_of(const std::string& n) {
    if (n.size() < 2 || n[0] != 'F' || !std::isdigit((unsigned char)n[1]))
        return std::numeric_limits<uint64_t>::max();
    return std::strtoull(n.c_str() + 1, nullptr, 10);
}

// Remove every "#<digits>" piece tag: "F3.end#1" -> "F3.end".
std::string base_of(const std::string& n) {
    std::string out;
    out.reserve(n.size());
    for (size_t i = 0; i < n.size(); ++i) {
        if (n[i] == '#') {
            size_t j = i + 1;
            while (j < n.size() && std::isdigit((unsigned char)n[j])) ++j;
            if (j > i + 1) {
                i = j - 1;
                continue;
            }
        }
        out.push_back(n[i]);
    }
    return out;
}

std::vector<std::string> split_bar(const std::string& n) {
    std::vector<std::string> parts;
    size_t b = 0;
    for (size_t i = 0; i <= n.size(); ++i) {
        if (i == n.size() || n[i] == '|') {
            parts.push_back(n.substr(b, i - b));
            b = i + 1;
        }
    }
    return parts;
}

double distance_to(const TopoDS_Shape& s, const glm::dvec3& p) {
    try {
        BRepExtrema_DistShapeShape d(BRepBuilderAPI_MakeVertex(pnt(p)).Vertex(), s);
        if (d.IsDone() && d.NbSolution() > 0) return d.Value();
    } catch (const Standard_Failure&) {
    }
    return glm::length(shape_center(s) - p);
}

int nearest(const std::vector<int>& cands, const TopTools_IndexedMapOfShape& map,
            const glm::dvec3& hint) {
    if (cands.empty()) return -1;
    if (cands.size() == 1) return cands[0];
    int best = cands[0];
    double bd = std::numeric_limits<double>::max();
    for (int c : cands) {
        const double d = distance_to(map(c + 1), hint);
        if (d < bd - 1e-9) {
            bd = d;
            best = c;
        }
    }
    return best;
}

} // namespace

bool older_name(const std::string& a, const std::string& b) {
    const uint64_t fa = feature_of(a), fb = feature_of(b);
    if (fa != fb) return fa < fb;
    if (a.size() != b.size() && base_of(a) == base_of(b)) return a.size() < b.size();
    return a < b;
}

void make_unique(std::vector<std::string>* names, const TopTools_IndexedMapOfShape& faces) {
    std::map<std::string, std::vector<int>> groups;
    for (int i = 0; i < (int)names->size(); ++i) groups[(*names)[(size_t)i]].push_back(i);
    for (auto& [name, idx] : groups) {
        if (idx.size() < 2) continue;
        std::vector<std::pair<glm::dvec3, int>> keyed;
        for (int i : idx) keyed.push_back({shape_center(faces(i + 1)), i});
        std::stable_sort(keyed.begin(), keyed.end(),
                         [](const auto& a, const auto& b) { return before(a.first, b.first); });
        for (size_t j = 0; j < keyed.size(); ++j)
            (*names)[(size_t)keyed[j].second] = name + "#" + std::to_string(j);
    }
}

std::vector<std::string> remap(const std::vector<Named>& inputs, const TopoDS_Shape& result,
                               const History& h,
                               const std::function<std::string(const TopoDS_Shape&)>& generated,
                               const std::string& fallback) {
    TopTools_IndexedMapOfShape rf;
    face_map(result, &rf);
    const int n = rf.Extent();
    std::vector<std::vector<std::string>> cand((size_t)n);
    for (const Named& in : inputs) {
        TopTools_IndexedMapOfShape inf;
        face_map(in.shape, &inf);
        for (int i = 1; i <= inf.Extent(); ++i) {
            const TopoDS_Shape& f = inf(i);
            const std::string nm = (size_t)(i - 1) < in.names.size() ? in.names[(size_t)i - 1] : std::string();
            if (nm.empty()) continue;
            std::vector<int> images;
            bool del = false;
            try {
                if (h.deleted) del = h.deleted(f);
            } catch (const Standard_Failure&) {
            }
            try {
                if (h.modified) {
                    const TopTools_ListOfShape& mod = h.modified(f);
                    for (TopTools_ListOfShape::Iterator it(mod); it.More(); it.Next()) {
                        if (it.Value().ShapeType() != TopAbs_FACE) continue;
                        const int k = rf.FindIndex(it.Value());
                        if (k > 0 && std::find(images.begin(), images.end(), k) == images.end())
                            images.push_back(k);
                    }
                }
            } catch (const Standard_Failure&) {
            }
            if (images.empty() && !del) {
                const int k = rf.FindIndex(f);
                if (k > 0) images.push_back(k);
            }
            if (images.size() == 1) {
                cand[(size_t)images[0] - 1].push_back(nm);
            } else if (images.size() > 1) {
                std::vector<std::pair<glm::dvec3, int>> keyed;
                for (int k : images) keyed.push_back({shape_center(rf(k)), k});
                std::stable_sort(keyed.begin(), keyed.end(),
                                 [](const auto& a, const auto& b) { return before(a.first, b.first); });
                for (size_t j = 0; j < keyed.size(); ++j)
                    cand[(size_t)keyed[j].second - 1].push_back(nm + "#" + std::to_string(j));
            }
        }
    }
    std::vector<std::string> out((size_t)n);
    std::vector<int> unnamed;
    for (int k = 1; k <= n; ++k) {
        auto& c = cand[(size_t)k - 1];
        if (!c.empty()) {
            out[(size_t)k - 1] = *std::min_element(c.begin(), c.end(), older_name);
            continue;
        }
        std::string g;
        try {
            if (generated) g = generated(rf(k));
        } catch (const Standard_Failure&) {
        }
        if (!g.empty()) out[(size_t)k - 1] = g;
        else unnamed.push_back(k);
    }
    if (!unnamed.empty()) {
        std::vector<std::pair<glm::dvec3, int>> keyed;
        for (int k : unnamed) keyed.push_back({shape_center(rf(k)), k});
        std::stable_sort(keyed.begin(), keyed.end(),
                         [](const auto& a, const auto& b) { return before(a.first, b.first); });
        for (size_t j = 0; j < keyed.size(); ++j)
            out[(size_t)keyed[j].second - 1] = fallback + "." + std::to_string(j);
    }
    make_unique(&out, rf);
    return out;
}

std::vector<std::string> edge_names(const Body& b, TopTools_IndexedMapOfShape* edges_out) {
    TopTools_IndexedMapOfShape faces;
    face_map(b.shape, &faces);
    TopTools_IndexedMapOfShape edges;
    if (!b.shape.IsNull()) TopExp::MapShapes(b.shape, TopAbs_EDGE, edges);
    TopTools_IndexedDataMapOfShapeListOfShape anc;
    if (!b.shape.IsNull()) TopExp::MapShapesAndAncestors(b.shape, TopAbs_EDGE, TopAbs_FACE, anc);
    std::vector<std::string> names((size_t)edges.Extent());
    for (int i = 1; i <= edges.Extent(); ++i) {
        const TopoDS_Shape& e = edges(i);
        std::vector<std::string> fn;
        int occurrences = 0;
        if (anc.Contains(e)) {
            for (TopTools_ListOfShape::Iterator it(anc.FindFromKey(e)); it.More(); it.Next()) {
                const int k = faces.FindIndex(it.Value());
                if (k <= 0 || (size_t)k > b.face_names.size()) continue;
                ++occurrences;
                fn.push_back(b.face_names[(size_t)k - 1]);
            }
        }
        std::sort(fn.begin(), fn.end());
        const size_t total = fn.size();
        fn.erase(std::unique(fn.begin(), fn.end()), fn.end());
        std::string name;
        if (fn.empty()) {
            name = "free";
        } else if (fn.size() == 1) {
            bool seam = total >= 2;
            if (!seam && anc.Contains(e)) {
                const TopoDS_Face& f = TopoDS::Face(anc.FindFromKey(e).First());
                seam = BRep_Tool::IsClosed(TopoDS::Edge(e), f);
            }
            name = seam ? fn[0] + "|" + fn[0] : fn[0] + "|";
        } else {
            name = fn[0];
            for (size_t k = 1; k < fn.size(); ++k) name += "|" + fn[k];
        }
        (void)occurrences;
        names[(size_t)i - 1] = name;
    }
    std::map<std::string, std::vector<int>> groups;
    for (int i = 0; i < (int)names.size(); ++i) groups[names[(size_t)i]].push_back(i);
    for (auto& [name, idx] : groups) {
        if (idx.size() < 2) continue;
        std::vector<std::pair<glm::dvec3, int>> keyed;
        for (int i : idx) keyed.push_back({shape_center(edges(i + 1)), i});
        std::stable_sort(keyed.begin(), keyed.end(),
                         [](const auto& a, const auto& b) { return before(a.first, b.first); });
        for (size_t j = 0; j < keyed.size(); ++j)
            names[(size_t)keyed[j].second] = name + "#" + std::to_string(j);
    }
    if (edges_out) *edges_out = edges;
    return names;
}

int resolve_face(const Body& b, const FaceRef& ref) {
    const auto& names = b.face_names;
    for (size_t i = 0; i < names.size(); ++i)
        if (names[i] == ref.name) return (int)i;
    TopTools_IndexedMapOfShape faces;
    face_map(b.shape, &faces);
    // The face split, merged back, or gained a region tag: match on the name
    // without piece tags, then on the name as a prefix; the hint chooses.
    const std::string want = base_of(ref.name);
    std::vector<int> cands;
    for (size_t i = 0; i < names.size(); ++i)
        if (base_of(names[i]) == want) cands.push_back((int)i);
    if (cands.empty())
        for (size_t i = 0; i < names.size(); ++i)
            if (names[i].rfind(want + ".", 0) == 0 || names[i].rfind(want + "~", 0) == 0)
                cands.push_back((int)i);
    return nearest(cands, faces, ref.point);
}

int resolve_edge(const Body& b, const EdgeRef& ref) {
    TopTools_IndexedMapOfShape edges;
    const std::vector<std::string> names = edge_names(b, &edges);
    for (size_t i = 0; i < names.size(); ++i)
        if (names[i] == ref.name) return (int)i;
    const std::string want = base_of(ref.name);
    std::vector<int> cands;
    for (size_t i = 0; i < names.size(); ++i)
        if (base_of(names[i]) == want) cands.push_back((int)i);
    if (cands.empty()) {
        // A face on either side gained a piece tag: compare face by face.
        std::vector<std::string> wp = split_bar(want);
        for (auto& p : wp) p = base_of(p);
        std::sort(wp.begin(), wp.end());
        for (size_t i = 0; i < names.size(); ++i) {
            std::vector<std::string> np = split_bar(base_of(names[i]));
            for (auto& p : np) p = base_of(p);
            std::sort(np.begin(), np.end());
            if (np == wp) cands.push_back((int)i);
        }
    }
    return nearest(cands, edges, ref.point);
}

} // namespace photon::cad::kernel

#endif // SIXP_HAS_OCCT
