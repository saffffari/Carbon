// Headless reading of a sketch-feature document (.carbon-part): replay it
// without a window and print what a shop needs from it.
//
//   part_check part.carbon-part [--json] [--require-defined]
//
// For every feature: its resolved work plane, mode and depth; for every body:
// its extents; for every circle and slot of a sketch: the world position of
// its centre, its diameter and the depth it is cut to. This is the hole table
// of the part, read from the same replay the app publishes, so a drawing note
// or an assembly record can quote it instead of retyping numbers.
//
// Exit status 0 only when the part loads and every feature replays; with
// --require-defined also only when no sketch has a free dimension left.
#include "sketch/part.hpp"
#include "sketch/part_json.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

using namespace photon;

namespace {

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back((char)c); }
        else if (c < 0x20) out.push_back(' ');
        else out.push_back((char)c);
    }
    out.push_back('"');
    return out;
}

// Tidy -0.0 and solver noise below a tenth of a micrometre.
double tidy(double v) { return std::abs(v) < 1e-7 ? 0.0 : v; }

} // namespace

int main(int argc, char** argv) {
    std::string input;
    bool json = false, require_defined = false;
    int free_total = 0;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--json")) json = true;
        else if (!std::strcmp(argv[i], "--require-defined")) require_defined = true;
        else if (input.empty()) input = argv[i];
        else return 2;
    }
    if (input.empty()) {
        std::fprintf(stderr, "usage: part_check part.carbon-part [--json] [--require-defined]\n");
        return 2;
    }
    sketch::Part part;
    std::string error;
    if (!sketch::load_part(input, &part, &error)) {
        std::fprintf(stderr, "cannot load %s: %s\n", input.c_str(), error.c_str());
        return 1;
    }
    const EditMesh empty;
    const sketch::ReplayResult result = sketch::replay(empty, part);
    if (!result.ok) {
        std::fprintf(stderr, "replay stopped at F%u: %s\n", result.failed_feature,
                     result.message.c_str());
        return 1;
    }

    if (json) std::printf("{\"name\":%s,\"units\":\"mm\",\"features\":[", quoted(part.name).c_str());
    else std::printf("%s: %zu features\n", part.name.c_str(), part.features.size());

    bool first_feature = true;
    for (const sketch::FeatureState& state : result.states) {
        const sketch::Feature* f = part.feature(state.feature);
        if (!f) continue;
        const sketch::SolveReport solve = f->sketch.analyze();
        free_total += solve.dof;
        // The body this feature belongs to: the one it created, or the first
        // one it changed.
        uint32_t owner = 0;
        if (f->mode == sketch::FeatureMode::NewBody) owner = f->id;
        else if (!f->targets.empty()) owner = f->targets.front().feature;

        glm::dvec3 lo(1e300), hi(-1e300);
        bool has_body = false;
        if (state.created != sketch::kNone) {
            for (size_t t = 0; t < result.mesh.tris.size(); ++t) {
                if (result.mesh.tri_solid[t] != state.created) continue;
                for (int k = 0; k < 3; ++k) {
                    const glm::dvec3 p(result.mesh.pos[result.mesh.tris[t][k]]);
                    lo = glm::min(lo, p);
                    hi = glm::max(hi, p);
                    has_body = true;
                }
            }
        }
        const glm::dvec3 n = state.frame.z;
        if (json) {
            std::printf("%s{\"id\":%u,\"name\":%s,\"mode\":%s,\"plane\":%s,\"body\":%u,"
                        "\"through\":%s,\"distance\":%.6f,\"dof\":%d,"
                        "\"origin\":[%.6f,%.6f,%.6f],\"normal\":[%.6f,%.6f,%.6f]",
                        first_feature ? "" : ",", f->id, quoted(f->name).c_str(),
                        quoted(sketch::mode_word(f->mode)).c_str(),
                        quoted(sketch::plane_label(part, f->plane)).c_str(), owner,
                        f->through ? "true" : "false", tidy(state.distance), solve.dof,
                        tidy(state.frame.origin.x), tidy(state.frame.origin.y),
                        tidy(state.frame.origin.z), tidy(n.x), tidy(n.y), tidy(n.z));
            if (has_body)
                std::printf(",\"extent\":{\"min\":[%.6f,%.6f,%.6f],\"max\":[%.6f,%.6f,%.6f]}",
                            tidy(lo.x), tidy(lo.y), tidy(lo.z), tidy(hi.x), tidy(hi.y), tidy(hi.z));
            std::printf(",\"holes\":[");
        } else {
            std::printf("\nF%u %s | %s | %s | ", f->id, f->name.c_str(), sketch::mode_word(f->mode),
                        sketch::plane_label(part, f->plane).c_str());
            if (f->through) std::printf("THROUGH");
            else std::printf("%.3f mm", tidy(state.distance));
            std::printf(" | %s\n", solve.dof == 0 ? "fully defined"
                                                  : (std::to_string(solve.dof) + " free").c_str());
            if (has_body)
                std::printf("   body %.3f x %.3f x %.3f mm, from (%.3f, %.3f, %.3f)\n",
                            hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, tidy(lo.x), tidy(lo.y), tidy(lo.z));
        }
        bool first_hole = true;
        for (const sketch::Entity& e : f->sketch.entities) {
            if (e.construction || e.kind == sketch::EntityKind::Line) continue;
            const bool slot = e.kind == sketch::EntityKind::Slot;
            const glm::dvec2 a = f->sketch.at(e.a);
            const glm::dvec2 b = slot ? f->sketch.at(e.b) : a;
            const glm::dvec3 wa = state.frame.to_world(a), wb = state.frame.to_world(b);
            const double diameter = slot ? e.size : 2.0 * e.size;
            const std::string label = sketch::ref_label(f->sketch, sketch::Ref::entity(e.id));
            if (json) {
                std::printf("%s{\"label\":%s,\"kind\":%s,\"diameter\":%.6f,"
                            "\"center\":[%.6f,%.6f,%.6f]",
                            first_hole ? "" : ",", quoted(label).c_str(),
                            slot ? "\"slot\"" : "\"circle\"", diameter, tidy(wa.x), tidy(wa.y),
                            tidy(wa.z));
                if (slot) std::printf(",\"end\":[%.6f,%.6f,%.6f]", tidy(wb.x), tidy(wb.y), tidy(wb.z));
                std::printf("}");
            } else {
                std::printf("   %-4s dia %.3f at (%.3f, %.3f, %.3f)", label.c_str(), diameter,
                            tidy(wa.x), tidy(wa.y), tidy(wa.z));
                if (slot) std::printf(" to (%.3f, %.3f, %.3f)", tidy(wb.x), tidy(wb.y), tidy(wb.z));
                std::printf("\n");
            }
            first_hole = false;
        }
        if (json) std::printf("]}");
        first_feature = false;
    }
    if (json) std::printf("]}\n");
    if (require_defined && free_total != 0) {
        std::fprintf(stderr, "%d free dimension(s) left in the sketches\n", free_total);
        return 1;
    }
    return 0;
}
