// Exact kernel stand-in for builds without OpenCASCADE: documents load and
// save, but nothing evaluates, and every call says why.
#ifndef SIXP_HAS_OCCT
#include "model.hpp"

namespace photon::cad {

namespace {
constexpr const char* kNoKernel = "CARBON WAS BUILT WITHOUT OPENCASCADE";
bool no(std::string* error) {
    if (error) *error = kNoKernel;
    return false;
}
} // namespace

struct Model::Impl {
    std::vector<BodyInfo> infos;
};

bool kernel_available() { return false; }
Model::Model() : impl(std::make_shared<Impl>()) {}
bool Model::empty() const { return true; }
const std::vector<BodyInfo>& Model::bodies() const { return impl->infos; }
int Model::body_index(BodyKey) const { return -1; }
uint32_t Model::face_count(uint32_t) const { return 0; }
std::string Model::face_name(uint32_t, uint32_t) const { return {}; }
bool Model::face_info(uint32_t, uint32_t, FaceInfo*) const { return false; }
FaceRef Model::face_ref(uint32_t, uint32_t, const glm::dvec3&) const { return {}; }
int Model::find_face(const FaceRef&, uint32_t*) const { return -1; }
uint32_t Model::edge_count(uint32_t) const { return 0; }
std::string Model::edge_name(uint32_t, uint32_t) const { return {}; }
bool Model::edge_info(uint32_t, uint32_t, EdgeInfo*) const { return false; }
int Model::edge_between(uint32_t, uint32_t, uint32_t, const glm::dvec3&) const { return -1; }
EdgeRef Model::edge_ref(uint32_t, uint32_t, const glm::dvec3&) const { return {}; }
int Model::find_edge(const EdgeRef&, uint32_t*) const { return -1; }
bool Model::sketch_frame(uint32_t, geom::PlaneFrame*) const { return false; }
bool Model::resolve_plane(const PlaneRef&, geom::PlaneFrame*, std::string* error) const { return no(error); }
Tessellation Model::tessellate(double) const { return {}; }
std::vector<SnapPoint> Model::snap_points() const { return {}; }
bool Model::export_step(const std::string&, const std::vector<BodyKey>&, std::string* error) const { return no(error); }
bool Model::export_iges(const std::string&, const std::vector<BodyKey>&, std::string* error) const { return no(error); }
bool Model::export_brep(const std::string&, const std::vector<BodyKey>&, std::string* error) const { return no(error); }
bool Model::export_stl(const std::string&, const std::vector<BodyKey>&, double, std::string* error) const {
    return no(error);
}

struct Evaluator::Cache {};
Evaluator::Evaluator() : cache_(std::make_unique<Cache>()) {}
Evaluator::~Evaluator() = default;
void Evaluator::clear() {}
Evaluation Evaluator::run(const Document& doc, const std::vector<std::pair<uint32_t, std::string>>&) {
    Evaluation ev;
    ev.ok = doc.features.empty();
    ev.message = kNoKernel;
    for (const Feature& f : doc.features) ev.results.push_back({f.id, FeatureState::Failed, kNoKernel, {}, 0.0, {}});
    if (!doc.features.empty()) ev.failed = doc.features.front().id;
    return ev;
}

Evaluation evaluate(const Document& doc) {
    Evaluator e;
    return e.run(doc);
}

bool import_file(const std::string&, ImportF*, std::string* error) { return no(error); }
bool import_mesh(const std::vector<glm::vec3>&, const std::vector<glm::uvec3>&, const std::vector<uint32_t>&,
                 const std::string&, ImportF*, std::string* error) {
    return no(error);
}

} // namespace photon::cad

#endif // !SIXP_HAS_OCCT
