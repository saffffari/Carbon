#include "step_loader.hpp"

#include <algorithm>
#include <cctype>

namespace photon {

bool file_is_step(const std::string& path) {
    auto dot = path.find_last_of('.');
    if (dot == std::string::npos) return false;
    std::string ext = path.substr(dot + 1);
    for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
    return ext == "step" || ext == "stp" || ext == "iges" || ext == "igs";
}

} // namespace photon

#ifdef SIXP_HAS_OCCT

#include <BRepBndLib.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <DE_ShapeFixParameters.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <IGESControl_Reader.hxx>
#include <Poly_Triangulation.hxx>
#include <STEPControl_Reader.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedDataMapOfShapeListOfShape.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopTools_ListIteratorOfListOfShape.hxx>
#include <TopExp.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Trsf.hxx>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

namespace photon {

namespace {

using Clock = std::chrono::steady_clock;

double elapsed_ms(Clock::time_point begin, Clock::time_point end) {
    return std::chrono::duration<double, std::milli>(end - begin).count();
}

} // namespace

bool step_supported() { return true; }

bool load_step(const std::string& path, EditMesh* out, std::string* err) {
    const auto total_begin = Clock::now();
    Clock::time_point read_done;
    Clock::time_point transfer_done;
    TopoDS_Shape shape;
    const bool iges = [&] {
        auto dot = path.find_last_of('.');
        std::string ext = (dot == std::string::npos) ? "" : path.substr(dot + 1);
        for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
        return ext == "iges" || ext == "igs";
    }();

    if (iges) {
        IGESControl_Reader reader;
        if (reader.ReadFile(path.c_str()) != IFSelect_RetDone) {
            if (err) *err = "IGES read failed";
            return false;
        }
        read_done = Clock::now();
        reader.TransferRoots();
        shape = reader.OneShape();
        transfer_done = Clock::now();
    } else {
        STEPControl_Reader reader;
        if (reader.ReadFile(path.c_str()) != IFSelect_RetDone) {
            if (err) *err = "STEP read failed";
            return false;
        }
        read_done = Clock::now();
        // OCCT's automatic solid-orientation classifier can segfault in
        // Extrema_ExtCC on otherwise transferable vendor geometry. Disable
        // only that classifier through the public shape-fix API; face, wire,
        // shell, tolerance, and same-parameter healing remain enabled. Valid
        // item24 samples produce byte-identical EditMesh output with this
        // narrow setting, while the known crashing sample transfers cleanly.
        DE_ShapeFixParameters shape_fix;
        shape_fix.FixShellOrientationMode = DE_ShapeFixParameters::FixMode::NotFix;
        reader.SetShapeFixParameters(shape_fix);
        reader.TransferRoots();
        shape = reader.OneShape();
        transfer_done = Clock::now();
    }
    if (shape.IsNull()) {
        if (err) *err = "no transferable shapes in file";
        return false;
    }

    // Deflection relative to the model size: fine enough for crisp curvature,
    // coarse enough to stay a lightweight viewer.
    Bnd_Box bb;
    BRepBndLib::Add(shape, bb);
    double x0 = 0, y0 = 0, z0 = 0, x1 = 1, y1 = 1, z1 = 1;
    if (!bb.IsVoid()) bb.Get(x0, y0, z0, x1, y1, z1);
    const double diag = std::max(
        1e-6, std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0) + (z1 - z0) * (z1 - z0)));
    const double deflection = diag * 1.2e-3;
    const auto bounds_done = Clock::now();
    BRepMesh_IncrementalMesh mesher(shape, deflection, Standard_False, 0.35, Standard_True);
    const auto mesh_done = Clock::now();

    // Build face -> owning B-rep SOLID once. The former implementation mapped
    // every solid's complete face set again for every visited face, which is
    // quadratic on assemblies. If a pathological topology reports multiple
    // solid ancestors, choose the lowest solid-map index to preserve the old
    // first-solid-wins behavior. Faces outside any solid share a free bucket.
    TopTools_IndexedMapOfShape solid_map;
    TopExp::MapShapes(shape, TopAbs_SOLID, solid_map);
    TopTools_IndexedDataMapOfShapeListOfShape face_ancestors;
    TopExp::MapShapesAndAncestors(shape, TopAbs_FACE, TopAbs_SOLID, face_ancestors);
    const uint32_t free_face_bucket = (uint32_t)solid_map.Extent();
    auto solid_of_face = [&](const TopoDS_Shape& face) -> uint32_t {
        if (!face_ancestors.Contains(face)) return free_face_bucket;
        uint32_t owner = free_face_bucket;
        const TopTools_ListOfShape& ancestors = face_ancestors.FindFromKey(face);
        for (TopTools_ListIteratorOfListOfShape it(ancestors); it.More(); it.Next()) {
            const int index = solid_map.FindIndex(it.Value());
            if (index > 0) owner = std::min(owner, (uint32_t)index - 1);
        }
        return owner;
    };
    const auto ownership_done = Clock::now();

    struct FaceMesh {
        Handle(Poly_Triangulation) tri;
        gp_Trsf transform;
        uint32_t face_id = 0;
        uint32_t solid_id = 0;
        bool reversed = false;
    };

    // Capture triangulation handles once so the exact required storage can be
    // reserved. Face ids continue to count unmeshed B-rep faces, matching the
    // previous provenance contract.
    std::vector<FaceMesh> face_meshes;
    face_meshes.reserve((size_t)face_ancestors.Extent());
    size_t node_count = 0;
    size_t triangle_count = 0;
    uint32_t fid = 0;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face& face = TopoDS::Face(ex.Current());
        TopLoc_Location loc;
        Handle(Poly_Triangulation) tri = BRep_Tool::Triangulation(face, loc);
        const uint32_t face_id = fid++;
        if (tri.IsNull()) continue;
        node_count += (size_t)tri->NbNodes();
        triangle_count += (size_t)tri->NbTriangles();
        face_meshes.push_back({tri, loc.Transformation(), face_id, solid_of_face(face),
                               face.Orientation() == TopAbs_REVERSED});
    }
    if (node_count > (size_t)std::numeric_limits<uint32_t>::max()) {
        if (err) *err = "STEP tessellation exceeds 32-bit vertex limits";
        return false;
    }

    // Gather all face triangulations into one indexed mesh with per-triangle
    // B-rep face and solid ids. A face's nodes are appended once and reused by
    // its triangles; duplicates across different faces remain intentional so
    // EditMesh's solid-local spatial weld can close B-rep seams.
    Mesh soup;
    soup.verts.reserve(node_count);
    soup.indices.reserve(triangle_count * 3);
    std::vector<uint32_t> tri_fid;
    std::vector<uint32_t> tri_sid;
    tri_fid.reserve(triangle_count);
    tri_sid.reserve(triangle_count);
    for (const FaceMesh& fm : face_meshes) {
        const uint32_t base = (uint32_t)soup.verts.size();
        for (Standard_Integer i = 1; i <= fm.tri->NbNodes(); ++i) {
            const gp_Pnt p = fm.tri->Node(i).Transformed(fm.transform);
            soup.verts.push_back({glm::vec3((float)p.X(), (float)p.Y(), (float)p.Z()),
                                  glm::vec3(0.0f), {200, 200, 205, 255}});
        }
        for (Standard_Integer i = 1; i <= fm.tri->NbTriangles(); ++i) {
            Standard_Integer a, b, c;
            fm.tri->Triangle(i).Get(a, b, c);
            if (fm.reversed) std::swap(b, c);
            soup.indices.push_back(base + (uint32_t)a - 1);
            soup.indices.push_back(base + (uint32_t)b - 1);
            soup.indices.push_back(base + (uint32_t)c - 1);
            tri_fid.push_back(fm.face_id);
            tri_sid.push_back(fm.solid_id);
        }
    }
    const auto soup_done = Clock::now();
    if (soup.verts.empty()) {
        if (err) *err = "tessellation produced no triangles";
        return false;
    }
    soup.bmin = glm::vec3((float)x0, (float)y0, (float)z0);
    soup.bmax = glm::vec3((float)x1, (float)y1, (float)z1);

    // Weld across faces (tessellation nodes match along shared B-rep edges to
    // within the deflection) and keep the exact face ids.
    *out = EditMesh::from_mesh(soup, 1e-5f, 30.0f, &tri_fid, &tri_sid);
    const auto topology_done = Clock::now();
    if (out->empty()) {
        if (err) *err = "welding produced an empty mesh";
        return false;
    }
    std::printf("[carbon] STEP: %u B-rep faces -> %zu tris, %u solids\n", fid,
                out->tris.size(), out->solid_count);
    std::printf(
        "[carbon] STEP timing: read %.1f ms | transfer %.1f ms | bounds %.1f ms | "
        "mesh %.1f ms | ownership %.1f ms | soup %.1f ms | topology %.1f ms | total %.1f ms\n",
        elapsed_ms(total_begin, read_done), elapsed_ms(read_done, transfer_done),
        elapsed_ms(transfer_done, bounds_done), elapsed_ms(bounds_done, mesh_done),
        elapsed_ms(mesh_done, ownership_done), elapsed_ms(ownership_done, soup_done),
        elapsed_ms(soup_done, topology_done), elapsed_ms(total_begin, topology_done));
    return true;
}

} // namespace photon

#else // !SIXP_HAS_OCCT

namespace photon {
bool step_supported() { return false; }
bool load_step(const std::string&, EditMesh*, std::string* err) {
    if (err) *err = "carbon was built without OpenCASCADE (STEP support)";
    return false;
}
} // namespace photon

#endif
