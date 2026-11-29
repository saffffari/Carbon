// The evaluated model, the incremental evaluator, tessellation and exact
// exchange. OpenCASCADE stays inside src/cad/kernel_*.cpp.
#ifdef SIXP_HAS_OCCT
#include "kernel.hpp"

#include "document_json.hpp"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <DE_ShapeFixParameters.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <GProp_GProps.hxx>
#include <IGESControl_Controller.hxx>
#include <IGESControl_Reader.hxx>
#include <IGESControl_Writer.hxx>
#include <Interface_Static.hxx>
#include <Message.hxx>
#include <Message_Messenger.hxx>
#include <Message_Printer.hxx>
#include <Poly_Triangulation.hxx>
#include <STEPControl_Reader.hxx>
#include <STEPControl_Writer.hxx>
#include <Standard_Failure.hxx>
#include <StlAPI_Writer.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <sstream>

namespace photon::cad {

using namespace kernel;

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

struct BodyCache {
    TopTools_IndexedMapOfShape faces, edges;
    std::vector<std::string> edge_names;
    TopTools_IndexedDataMapOfShapeListOfShape edge_faces;
};

TopoDS_Compound compound_of(const std::vector<TopoDS_Shape>& shapes) {
    TopoDS_Compound c;
    BRep_Builder b;
    b.MakeCompound(c);
    for (const TopoDS_Shape& s : shapes) b.Add(c, s);
    return c;
}

} // namespace

struct Model::Impl {
    State state;
    std::vector<BodyInfo> infos;
    std::vector<BodyCache> caches;
    double size = 1.0; // model diagonal

    const Body* body(uint32_t i) const { return i < state.bodies.size() ? &state.bodies[i] : nullptr; }

    TopoDS_Shape selection(const std::vector<BodyKey>& only) const {
        std::vector<TopoDS_Shape> shapes;
        for (const Body& b : state.bodies) {
            if (!only.empty() && std::find(only.begin(), only.end(), b.key) == only.end()) continue;
            shapes.push_back(b.shape);
        }
        return compound_of(shapes);
    }
};

bool kernel_available() { return true; }

Model::Model() : impl(std::make_shared<Impl>()) {}

bool Model::empty() const { return !impl || impl->state.bodies.empty(); }

const std::vector<BodyInfo>& Model::bodies() const {
    static const std::vector<BodyInfo> none;
    return impl ? impl->infos : none;
}

int Model::body_index(BodyKey k) const {
    if (!impl) return -1;
    for (size_t i = 0; i < impl->state.bodies.size(); ++i)
        if (impl->state.bodies[i].key == k) return (int)i;
    return -1;
}

uint32_t Model::face_count(uint32_t body) const {
    return impl && body < impl->caches.size() ? (uint32_t)impl->caches[body].faces.Extent() : 0;
}

std::string Model::face_name(uint32_t body, uint32_t face) const {
    const Body* b = impl ? impl->body(body) : nullptr;
    if (!b || face >= b->face_names.size()) return {};
    return b->face_names[face];
}

bool Model::face_info(uint32_t body, uint32_t face, FaceInfo* out) const {
    const Body* b = impl ? impl->body(body) : nullptr;
    if (!b || face >= (uint32_t)impl->caches[body].faces.Extent()) return false;
    const TopoDS_Face& f = TopoDS::Face(impl->caches[body].faces((int)face + 1));
    FaceInfo info;
    info.body = b->key;
    info.index = face;
    info.name = b->face_names[face];
    try {
        BRepAdaptor_Surface s(f, Standard_False);
        switch (s.GetType()) {
            case GeomAbs_Plane: {
                info.type = SurfaceType::Plane;
                const gp_Pln p = s.Plane();
                glm::dvec3 n = v3(p.Axis().Direction());
                if (f.Orientation() == TopAbs_REVERSED) n = -n;
                info.frame = face_frame(glm::dot(v3(p.Location()), n) * n, n);
                break;
            }
            case GeomAbs_Cylinder:
                info.type = SurfaceType::Cylinder;
                info.axis_origin = v3(s.Cylinder().Location());
                info.axis_dir = v3(s.Cylinder().Axis().Direction());
                info.radius = s.Cylinder().Radius();
                break;
            case GeomAbs_Cone:
                info.type = SurfaceType::Cone;
                info.axis_origin = v3(s.Cone().Location());
                info.axis_dir = v3(s.Cone().Axis().Direction());
                info.radius = s.Cone().RefRadius();
                break;
            case GeomAbs_Sphere:
                info.type = SurfaceType::Sphere;
                info.axis_origin = v3(s.Sphere().Location());
                info.radius = s.Sphere().Radius();
                break;
            case GeomAbs_Torus:
                info.type = SurfaceType::Torus;
                info.axis_origin = v3(s.Torus().Location());
                info.axis_dir = v3(s.Torus().Axis().Direction());
                info.radius = s.Torus().MajorRadius();
                break;
            case GeomAbs_BSplineSurface:
            case GeomAbs_BezierSurface:
                info.type = SurfaceType::BSpline;
                break;
            default:
                info.type = SurfaceType::Other;
        }
        GProp_GProps props;
        BRepGProp::SurfaceProperties(f, props);
        info.area = props.Mass();
        info.center = v3(props.CentreOfMass());
    } catch (const Standard_Failure&) {
        return false;
    }
    *out = info;
    return true;
}

FaceRef Model::face_ref(uint32_t body, uint32_t face, const glm::dvec3& point) const {
    FaceRef r;
    const Body* b = impl ? impl->body(body) : nullptr;
    if (!b || face >= b->face_names.size()) return r;
    r.body = b->key;
    r.name = b->face_names[face];
    r.point = point;
    FaceInfo info;
    if (face_info(body, face, &info) && info.type == SurfaceType::Plane) r.normal = info.frame.z;
    return r;
}

int Model::find_face(const FaceRef& ref, uint32_t* body) const {
    const int bi = body_index(ref.body);
    if (bi < 0) return -1;
    if (body) *body = (uint32_t)bi;
    return resolve_face(impl->state.bodies[(size_t)bi], ref);
}

uint32_t Model::edge_count(uint32_t body) const {
    return impl && body < impl->caches.size() ? (uint32_t)impl->caches[body].edges.Extent() : 0;
}

std::string Model::edge_name(uint32_t body, uint32_t edge) const {
    if (!impl || body >= impl->caches.size() || edge >= impl->caches[body].edge_names.size()) return {};
    return impl->caches[body].edge_names[edge];
}

bool Model::edge_info(uint32_t body, uint32_t edge, EdgeInfo* out) const {
    const Body* b = impl ? impl->body(body) : nullptr;
    if (!b || edge >= (uint32_t)impl->caches[body].edges.Extent()) return false;
    const TopoDS_Edge& e = TopoDS::Edge(impl->caches[body].edges((int)edge + 1));
    EdgeInfo info;
    info.body = b->key;
    info.index = edge;
    info.name = impl->caches[body].edge_names[edge];
    try {
        if (BRep_Tool::Degenerated(e)) return false;
        BRepAdaptor_Curve c(e);
        const double t0 = c.FirstParameter(), t1 = c.LastParameter();
        info.a = v3(c.Value(t0));
        info.b = v3(c.Value(t1));
        info.mid = v3(c.Value(0.5 * (t0 + t1)));
        info.length = GCPnts_AbscissaPoint::Length(c);
        switch (c.GetType()) {
            case GeomAbs_Line: info.type = CurveType::Line; break;
            case GeomAbs_Circle:
                info.type = CurveType::Circle;
                info.center = v3(c.Circle().Location());
                info.axis = v3(c.Circle().Axis().Direction());
                info.radius = c.Circle().Radius();
                break;
            case GeomAbs_Ellipse: info.type = CurveType::Ellipse; break;
            case GeomAbs_BSplineCurve:
            case GeomAbs_BezierCurve: info.type = CurveType::BSpline; break;
            default: info.type = CurveType::Other;
        }
    } catch (const Standard_Failure&) {
        return false;
    }
    *out = info;
    return true;
}

int Model::edge_between(uint32_t body, uint32_t face_a, uint32_t face_b, const glm::dvec3& hint) const {
    if (!impl || body >= impl->caches.size()) return -1;
    const BodyCache& c = impl->caches[body];
    if (face_a >= (uint32_t)c.faces.Extent() || face_b >= (uint32_t)c.faces.Extent()) return -1;
    const TopoDS_Shape& fa = c.faces((int)face_a + 1);
    const TopoDS_Shape& fb = c.faces((int)face_b + 1);
    int best = -1;
    double bd = 1e300;
    for (int i = 1; i <= c.edges.Extent(); ++i) {
        const TopoDS_Shape& e = c.edges(i);
        if (!c.edge_faces.Contains(e)) continue;
        bool ha = false, hb = false;
        for (TopTools_ListOfShape::Iterator it(c.edge_faces.FindFromKey(e)); it.More(); it.Next()) {
            if (it.Value().IsSame(fa)) ha = true;
            if (it.Value().IsSame(fb)) hb = true;
        }
        if (!ha || !hb) continue;
        double d = 0.0;
        try {
            BRepExtrema_DistShapeShape dist(BRepBuilderAPI_MakeVertex(pnt(hint)).Vertex(), e);
            d = dist.IsDone() && dist.NbSolution() > 0 ? dist.Value() : glm::length(shape_center(e) - hint);
        } catch (const Standard_Failure&) {
            d = glm::length(shape_center(e) - hint);
        }
        if (d < bd) {
            bd = d;
            best = i - 1;
        }
    }
    return best;
}

EdgeRef Model::edge_ref(uint32_t body, uint32_t edge, const glm::dvec3& point) const {
    EdgeRef r;
    const Body* b = impl ? impl->body(body) : nullptr;
    if (!b || edge >= impl->caches[body].edge_names.size()) return r;
    r.body = b->key;
    r.name = impl->caches[body].edge_names[edge];
    r.point = point;
    return r;
}

int Model::find_edge(const EdgeRef& ref, uint32_t* body) const {
    const int bi = body_index(ref.body);
    if (bi < 0) return -1;
    if (body) *body = (uint32_t)bi;
    return resolve_edge(impl->state.bodies[(size_t)bi], ref);
}

bool Model::sketch_frame(uint32_t sketch_feature, geom::PlaneFrame* out) const {
    if (!impl) return false;
    auto it = impl->state.sketches.find(sketch_feature);
    if (it == impl->state.sketches.end()) return false;
    *out = it->second.frame;
    return true;
}

bool Model::resolve_plane(const PlaneRef& ref, geom::PlaneFrame* out, std::string* error) const {
    if (!impl) return false;
    try {
        return kernel::resolve_plane(impl->state, ref, out, error);
    } catch (const Refusal& r) {
        if (error) *error = r.message;
        return false;
    } catch (const Standard_Failure&) {
        if (error) *error = "PLANE FAILED";
        return false;
    }
}

Tessellation Model::tessellate(double quality) const {
    const auto t0 = Clock::now();
    Tessellation out;
    if (!impl) return out;
    const double q = std::max(0.25, quality);
    const double lin = std::max(1e-4, impl->size * 4e-4 / q);
    const double ang = std::max(0.05, 0.3 / q);
    Mesh soup;
    std::vector<uint32_t> tri_fid, tri_sid;
    uint32_t global = 0;
    for (uint32_t bi = 0; bi < (uint32_t)impl->state.bodies.size(); ++bi) {
        const Body& b = impl->state.bodies[bi];
        try {
            BRepMesh_IncrementalMesh mesher(b.shape, lin, Standard_False, ang, Standard_True);
        } catch (const Standard_Failure&) {
            continue;
        }
        const TopTools_IndexedMapOfShape& faces = impl->caches[bi].faces;
        for (int fi = 1; fi <= faces.Extent(); ++fi, ++global) {
            out.face_body.push_back(bi);
            out.face_local.push_back((uint32_t)fi - 1);
            const TopoDS_Face& face = TopoDS::Face(faces(fi));
            TopLoc_Location loc;
            Handle(Poly_Triangulation) tri = BRep_Tool::Triangulation(face, loc);
            if (tri.IsNull()) continue;
            const gp_Trsf trsf = loc.Transformation();
            const uint32_t base = (uint32_t)soup.verts.size();
            for (int i = 1; i <= tri->NbNodes(); ++i) {
                const gp_Pnt p = tri->Node(i).Transformed(trsf);
                soup.verts.push_back({glm::vec3((float)p.X(), (float)p.Y(), (float)p.Z()), glm::vec3(0.0f),
                                      {200, 200, 205, 255}});
            }
            const bool rev = face.Orientation() == TopAbs_REVERSED;
            for (int i = 1; i <= tri->NbTriangles(); ++i) {
                int a, c, d;
                tri->Triangle(i).Get(a, c, d);
                if (rev) std::swap(c, d);
                soup.indices.push_back(base + (uint32_t)a - 1);
                soup.indices.push_back(base + (uint32_t)c - 1);
                soup.indices.push_back(base + (uint32_t)d - 1);
                tri_fid.push_back(global);
                tri_sid.push_back(bi);
            }
        }
        // Exact edges as polylines.
        const TopTools_IndexedMapOfShape& edges = impl->caches[bi].edges;
        for (int ei = 1; ei <= edges.Extent(); ++ei) {
            const TopoDS_Edge& e = TopoDS::Edge(edges(ei));
            if (BRep_Tool::Degenerated(e)) continue;
            Tessellation::Line line;
            line.body = bi;
            line.edge = (uint32_t)ei - 1;
            try {
                BRepAdaptor_Curve c(e);
                GCPnts_QuasiUniformDeflection pts(c, lin);
                if (pts.IsDone() && pts.NbPoints() >= 2) {
                    for (int i = 1; i <= pts.NbPoints(); ++i) {
                        const gp_Pnt p = pts.Value(i);
                        line.pts.push_back(glm::vec3((float)p.X(), (float)p.Y(), (float)p.Z()));
                    }
                }
            } catch (const Standard_Failure&) {
            }
            if (line.pts.size() >= 2) out.edges.push_back(std::move(line));
        }
    }
    auto curve_pts = [&](const TopoDS_Shape& w, uint32_t feature) {
        for (TopExp_Explorer ex(w, TopAbs_EDGE); ex.More(); ex.Next()) {
            Tessellation::Curve c;
            c.feature = feature;
            try {
                BRepAdaptor_Curve ac(TopoDS::Edge(ex.Current()));
                GCPnts_QuasiUniformDeflection pts(ac, lin);
                if (pts.IsDone())
                    for (int i = 1; i <= pts.NbPoints(); ++i) {
                        const gp_Pnt p = pts.Value(i);
                        c.pts.push_back(glm::vec3((float)p.X(), (float)p.Y(), (float)p.Z()));
                    }
            } catch (const Standard_Failure&) {
            }
            if (c.pts.size() >= 2) out.curves.push_back(std::move(c));
        }
    };
    for (const auto& [id, w] : impl->state.curves) curve_pts(w, id);
    if (!soup.verts.empty()) {
        glm::vec3 lo(1e30f), hi(-1e30f);
        for (const MeshVertex& v : soup.verts) {
            lo = glm::min(lo, v.pos);
            hi = glm::max(hi, v.pos);
        }
        soup.bmin = lo;
        soup.bmax = hi;
        out.mesh = EditMesh::from_mesh(soup, 1e-5f, 30.0f, &tri_fid, &tri_sid);
    }
    out.ms = ms_since(t0);
    return out;
}

namespace {

// OpenCASCADE's exchange translators print statistics to stdout; Carbon's
// status line is the interface, so keep only real failures in the log.
void quiet() {
    static bool done = false;
    if (done) return;
    done = true;
    const Handle(Message_Messenger)& m = Message::DefaultMessenger();
    for (Message_SequenceOfPrinters::Iterator it(m->Printers()); it.More(); it.Next())
        it.Value()->SetTraceLevel(Message_Fail);
}

bool fail_with(std::string* error, const std::string& why) {
    if (error) *error = why;
    return false;
}

} // namespace

bool Model::export_step(const std::string& path, const std::vector<BodyKey>& only, std::string* error) const {
    if (empty()) return fail_with(error, "NOTHING TO EXPORT");
    quiet();
    try {
        STEPControl_Writer w;
        Interface_Static::SetCVal("write.step.unit", "MM");
        Interface_Static::SetCVal("write.step.schema", "AP214IS");
        int n = 0;
        for (const Body& b : impl->state.bodies) {
            if (!only.empty() && std::find(only.begin(), only.end(), b.key) == only.end()) continue;
            if (w.Transfer(b.shape, STEPControl_AsIs) != IFSelect_RetDone) return fail_with(error, "STEP TRANSFER FAILED");
            ++n;
        }
        if (!n) return fail_with(error, "NOTHING TO EXPORT");
        if (w.Write(path.c_str()) != IFSelect_RetDone) return fail_with(error, "CANNOT WRITE " + path);
    } catch (const Standard_Failure& e) {
        return fail_with(error, std::string("STEP EXPORT FAILED: ") + e.GetMessageString());
    }
    return true;
}

bool Model::export_iges(const std::string& path, const std::vector<BodyKey>& only, std::string* error) const {
    if (empty()) return fail_with(error, "NOTHING TO EXPORT");
    quiet();
    try {
        IGESControl_Controller::Init();
        IGESControl_Writer w("MM", 1);
        w.AddShape(impl->selection(only));
        w.ComputeModel();
        if (!w.Write(path.c_str())) return fail_with(error, "CANNOT WRITE " + path);
    } catch (const Standard_Failure& e) {
        return fail_with(error, std::string("IGES EXPORT FAILED: ") + e.GetMessageString());
    }
    return true;
}

bool Model::export_brep(const std::string& path, const std::vector<BodyKey>& only, std::string* error) const {
    if (empty()) return fail_with(error, "NOTHING TO EXPORT");
    if (!BRepTools::Write(impl->selection(only), path.c_str())) return fail_with(error, "CANNOT WRITE " + path);
    return true;
}

bool Model::export_stl(const std::string& path, const std::vector<BodyKey>& only, double quality,
                       std::string* error) const {
    if (empty()) return fail_with(error, "NOTHING TO EXPORT");
    try {
        const TopoDS_Shape s = impl->selection(only);
        const double q = std::max(0.25, quality);
        BRepMesh_IncrementalMesh mesher(s, std::max(1e-4, impl->size * 4e-4 / q), Standard_False,
                                        std::max(0.05, 0.3 / q), Standard_True);
        StlAPI_Writer w;
        w.ASCIIMode() = Standard_False;
        if (!w.Write(s, path.c_str())) return fail_with(error, "CANNOT WRITE " + path);
    } catch (const Standard_Failure& e) {
        return fail_with(error, std::string("STL EXPORT FAILED: ") + e.GetMessageString());
    }
    return true;
}

// --- evaluation -------------------------------------------------------------------

namespace {

uint64_t fnv(uint64_t h, const std::string& s) {
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

Model make_model(const State& st, const Document& doc) {
    Model m;
    auto impl = std::make_shared<Model::Impl>();
    impl->state = st;
    Bnd_Box all;
    for (const Body& b : st.bodies) {
        BRepBndLib::Add(b.shape, all, Standard_False);
        BodyCache c;
        face_map(b.shape, &c.faces);
        c.edge_names = edge_names(b, &c.edges);
        TopExp::MapShapesAndAncestors(b.shape, TopAbs_EDGE, TopAbs_FACE, c.edge_faces);
        BodyInfo info;
        info.key = b.key;
        info.kind = b.kind;
        info.created_by = b.created_by;
        info.modified_by = b.modified_by;
        info.faces = (uint32_t)c.faces.Extent();
        info.edges = (uint32_t)c.edges.Extent();
        if (const BodyStyle* s = doc.style(b.key); s && !s->name.empty()) {
            info.name = s->name;
        } else {
            const Feature* f = doc.feature(b.key.feature);
            info.name = f ? f->name : body_label(b.key);
            if (b.key.piece) info.name += " " + std::to_string(b.key.piece + 1);
        }
        try {
            GProp_GProps sp;
            BRepGProp::SurfaceProperties(b.shape, sp);
            info.area = sp.Mass();
            if (b.kind == BodyKind::Solid) {
                GProp_GProps vp;
                BRepGProp::VolumeProperties(b.shape, vp);
                info.volume = vp.Mass();
                info.centroid = v3(vp.CentreOfMass());
                info.closed = info.volume > 0.0;
            } else {
                info.centroid = v3(sp.CentreOfMass());
            }
            Bnd_Box bb;
            BRepBndLib::Add(b.shape, bb, Standard_False);
            if (!bb.IsVoid()) bb.Get(info.bmin.x, info.bmin.y, info.bmin.z, info.bmax.x, info.bmax.y, info.bmax.z);
        } catch (const Standard_Failure&) {
        }
        impl->infos.push_back(info);
        impl->caches.push_back(std::move(c));
    }
    impl->size = all.IsVoid() ? 1.0 : std::max(1e-3, std::sqrt(all.SquareExtent()));
    m.impl = impl;
    return m;
}

} // namespace

struct Evaluator::Cache {
    struct Entry {
        uint64_t key = 0;
        State after;
        FeatureResult result;
    };
    std::vector<Entry> entries;
};

Evaluator::Evaluator() : cache_(std::make_unique<Cache>()) {}
Evaluator::~Evaluator() = default;
void Evaluator::clear() { cache_->entries.clear(); }

Evaluation Evaluator::run(const Document& doc, const std::vector<std::pair<uint32_t, std::string>>& expr_errors) {
    const auto t0 = Clock::now();
    Evaluation ev;
    State cur;
    uint64_t h = 1469598103934665603ull;
    const size_t active = std::min(doc.marker, doc.features.size());
    bool prefix = true;
    std::vector<Cache::Entry> fresh;
    for (size_t i = 0; i < doc.features.size(); ++i) {
        const Feature& f = doc.features[i];
        FeatureResult r;
        r.feature = f.id;
        if (i >= active) {
            r.state = FeatureState::RolledBack;
            ev.results.push_back(r);
            continue;
        }
        Feature keyed = f;
        keyed.name.clear();
        h = fnv(h, alu::json_write(feature_to_json(keyed)));
        std::string expr_error;
        for (const auto& [id, why] : expr_errors)
            if (id == f.id) expr_error = why;
        h = fnv(h, expr_error);
        if (prefix && i < cache_->entries.size() && cache_->entries[i].key == h) {
            cur = cache_->entries[i].after;
            ev.results.push_back(cache_->entries[i].result);
            fresh.push_back(cache_->entries[i]);
            continue;
        }
        prefix = false;
        const auto ft = Clock::now();
        if (f.suppressed) {
            r.state = FeatureState::Suppressed;
        } else if (!expr_error.empty()) {
            r.state = FeatureState::Failed;
            r.message = expr_error;
        } else {
            State next = cur;
            try {
                r.bodies = apply(&next, f);
                cur = std::move(next);
                r.state = FeatureState::Ok;
            } catch (const Refusal& x) {
                r.state = FeatureState::Failed;
                r.message = x.message;
                r.detail = x.detail;
            } catch (const Standard_Failure& x) {
                r.state = FeatureState::Failed;
                r.message = std::string(kind_word(f.data)) + " FAILED";
                r.detail = x.GetMessageString() ? x.GetMessageString() : "";
            } catch (const std::exception& x) {
                r.state = FeatureState::Failed;
                r.message = std::string(kind_word(f.data)) + " FAILED";
                r.detail = x.what();
            }
            ++ev.replayed;
        }
        r.ms = ms_since(ft);
        ev.results.push_back(r);
        fresh.push_back({h, cur, r});
    }
    cache_->entries = std::move(fresh);
    for (size_t i = 0; i < ev.results.size(); ++i) {
        const FeatureResult& r = ev.results[i];
        if (r.state != FeatureState::Failed) continue;
        if (ev.ok) {
            ev.ok = false;
            ev.failed = r.feature;
            ev.message = doc.features[i].name + ": " + r.message;
        }
    }
    ev.model = make_model(cur, doc);
    ev.ms = ms_since(t0);
    return ev;
}

Evaluation evaluate(const Document& doc_in) {
    Document doc = doc_in;
    std::vector<std::pair<uint32_t, std::string>> errors;
    std::string why;
    if (!resolve(&doc, &errors, &why)) {
        Evaluation ev;
        ev.ok = false;
        ev.message = "PARAMETERS: " + why;
        return ev;
    }
    Evaluator e;
    return e.run(doc, errors);
}

bool import_file(const std::string& path, ImportF* out, std::string* error) {
    auto dot = path.find_last_of('.');
    std::string ext = dot == std::string::npos ? "" : path.substr(dot + 1);
    for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
    TopoDS_Shape shape;
    quiet();
    try {
        if (ext == "step" || ext == "stp") {
            STEPControl_Reader reader;
            if (reader.ReadFile(path.c_str()) != IFSelect_RetDone) return fail_with(error, "STEP READ FAILED");
            DE_ShapeFixParameters fix;
            fix.FixShellOrientationMode = DE_ShapeFixParameters::FixMode::NotFix;
            reader.SetShapeFixParameters(fix);
            reader.TransferRoots();
            shape = reader.OneShape();
        } else if (ext == "iges" || ext == "igs") {
            IGESControl_Reader reader;
            if (reader.ReadFile(path.c_str()) != IFSelect_RetDone) return fail_with(error, "IGES READ FAILED");
            reader.TransferRoots();
            shape = reader.OneShape();
        } else if (ext == "brep" || ext == "brp") {
            BRep_Builder b;
            if (!BRepTools::Read(shape, path.c_str(), b)) return fail_with(error, "BREP READ FAILED");
        } else {
            return fail_with(error, "NOT AN EXACT FORMAT (STEP, IGES, BREP)");
        }
    } catch (const Standard_Failure& e) {
        return fail_with(error, std::string("IMPORT FAILED: ") + (e.GetMessageString() ? e.GetMessageString() : ""));
    }
    if (shape.IsNull()) return fail_with(error, "FILE HAS NO GEOMETRY");
    std::ostringstream os;
    BRepTools::Write(shape, os, Standard_False, Standard_False, TopTools_FormatVersion_CURRENT);
    out->source = path;
    out->brep = os.str();
    return true;
}

} // namespace photon::cad

#endif // SIXP_HAS_OCCT
