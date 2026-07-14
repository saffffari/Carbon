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
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <IGESControl_Reader.hxx>
#include <Poly_Triangulation.hxx>
#include <STEPControl_Reader.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_IndexedMapOfShape.hxx>
#include <TopExp.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>

#include <cstdio>
#include <vector>

namespace photon {

bool step_supported() { return true; }

bool load_step(const std::string& path, EditMesh* out, std::string* err) {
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
        reader.TransferRoots();
        shape = reader.OneShape();
    } else {
        STEPControl_Reader reader;
        if (reader.ReadFile(path.c_str()) != IFSelect_RetDone) {
            if (err) *err = "STEP read failed";
            return false;
        }
        reader.TransferRoots();
        shape = reader.OneShape();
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
    BRepMesh_IncrementalMesh mesher(shape, deflection, Standard_False, 0.35, Standard_True);

    // Face -> owning B-rep SOLID: one CAD solid = one 6photon object, even if
    // the tessellation has unwelded seams (T-junctions) that would fracture a
    // connectivity-based grouping. Faces outside any solid become one group.
    TopTools_IndexedMapOfShape solid_map;
    TopExp::MapShapes(shape, TopAbs_SOLID, solid_map);
    auto solid_of_face = [&](const TopoDS_Shape& f) -> uint32_t {
        for (int si = 1; si <= solid_map.Extent(); ++si) {
            TopTools_IndexedMapOfShape faces_of;
            TopExp::MapShapes(solid_map(si), TopAbs_FACE, faces_of);
            if (faces_of.Contains(f)) return (uint32_t)si - 1;
        }
        return (uint32_t)solid_map.Extent(); // free faces bucket
    };

    // Gather all face triangulations into one soup with per-tri B-rep face ids.
    Mesh soup;
    std::vector<uint32_t> tri_fid;
    std::vector<uint32_t> tri_sid;
    uint32_t fid = 0;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
        const TopoDS_Face& face = TopoDS::Face(ex.Current());
        const uint32_t sid = solid_of_face(face);
        TopLoc_Location loc;
        Handle(Poly_Triangulation) tri = BRep_Tool::Triangulation(face, loc);
        if (tri.IsNull()) continue;
        const gp_Trsf trsf = loc.Transformation();
        const bool reversed = (face.Orientation() == TopAbs_REVERSED);

        std::vector<glm::vec3> nodes((size_t)tri->NbNodes());
        for (Standard_Integer i = 1; i <= tri->NbNodes(); ++i) {
            gp_Pnt p = tri->Node(i).Transformed(trsf);
            nodes[(size_t)i - 1] = glm::vec3((float)p.X(), (float)p.Y(), (float)p.Z());
        }
        for (Standard_Integer i = 1; i <= tri->NbTriangles(); ++i) {
            Standard_Integer a, b, c;
            tri->Triangle(i).Get(a, b, c);
            if (reversed) std::swap(b, c);
            uint32_t base = (uint32_t)soup.verts.size();
            for (Standard_Integer n : {a, b, c})
                soup.verts.push_back({nodes[(size_t)n - 1], glm::vec3(0.0f), {200, 200, 205, 255}});
            soup.indices.push_back(base);
            soup.indices.push_back(base + 1);
            soup.indices.push_back(base + 2);
            tri_fid.push_back(fid);
            tri_sid.push_back(sid);
        }
        ++fid;
    }
    if (soup.verts.empty()) {
        if (err) *err = "tessellation produced no triangles";
        return false;
    }
    soup.bmin = glm::vec3((float)x0, (float)y0, (float)z0);
    soup.bmax = glm::vec3((float)x1, (float)y1, (float)z1);

    // Weld across faces (tessellation nodes match along shared B-rep edges to
    // within the deflection) and keep the exact face ids.
    *out = EditMesh::from_mesh(soup, 1e-5f, 30.0f, &tri_fid, &tri_sid);
    if (out->empty()) {
        if (err) *err = "welding produced an empty mesh";
        return false;
    }
    std::printf("[6photon] STEP: %u B-rep faces -> %zu tris, %u solids\n", fid,
                out->tris.size(), out->solid_count);
    return true;
}

} // namespace photon

#else // !SIXP_HAS_OCCT

namespace photon {
bool step_supported() { return false; }
bool load_step(const std::string&, EditMesh*, std::string* err) {
    if (err) *err = "6photon was built without OpenCASCADE (STEP support)";
    return false;
}
} // namespace photon

#endif
