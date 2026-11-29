// Replay a .carbon document without a window: print its parameters, its
// timeline with each feature's state and time, and its bodies with volume and
// size; optionally convert it. A STEP/IGES/BREP input is imported as one
// exact Import feature first.
//
//   cad_check part.carbon
//   cad_check part.carbon --step out.step --stl out.stl
//   cad_check vendor.step --carbon vendor.carbon
#include "cad/document_json.hpp"
#include "cad/model.hpp"

#include <cstdio>
#include <cstring>
#include <string>

using namespace photon::cad;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: cad_check FILE [--step OUT] [--iges OUT] [--stl OUT] [--brep OUT] [--carbon OUT]\n");
        return 2;
    }
    const std::string in = argv[1];
    Document doc;
    std::string err;
    auto ends = [&](const char* ext) {
        const size_t n = std::strlen(ext);
        return in.size() > n && in.compare(in.size() - n, n, ext) == 0;
    };
    if (ends(".carbon")) {
        if (!load_document(in, &doc, &err)) {
            std::fprintf(stderr, "cad_check: %s: %s\n", in.c_str(), err.c_str());
            return 1;
        }
    } else {
        ImportF im;
        if (!import_file(in, &im, &err)) {
            std::fprintf(stderr, "cad_check: %s: %s\n", in.c_str(), err.c_str());
            return 1;
        }
        doc.name = in;
        doc.add(Feature{0, "", false, im});
    }
    const Evaluation ev = evaluate(doc);
    std::printf("%s  units %s  %zu features  %.1f ms\n", doc.name.empty() ? in.c_str() : doc.name.c_str(),
                doc.units == 1 ? "in" : (doc.units == 2 ? "m" : "mm"), doc.features.size(), ev.ms);
    for (const Parameter& p : doc.params)
        std::printf("  param %-16s = %-20s %g\n", p.name.c_str(), p.expr.c_str(), p.value);
    for (size_t i = 0; i < doc.features.size(); ++i) {
        const Feature& f = doc.features[i];
        const FeatureResult* r = i < ev.results.size() ? &ev.results[i] : nullptr;
        const char* state = !r ? "?"
                            : r->state == FeatureState::Ok ? "ok"
                            : r->state == FeatureState::Failed ? "FAILED"
                            : r->state == FeatureState::Suppressed ? "suppressed"
                                                                    : "rolled back";
        std::printf("  %3u %-16s %-16s %-11s %7.1f ms  %s\n", f.id, f.name.c_str(), kind_word(f.data), state,
                    r ? r->ms : 0.0, r ? r->message.c_str() : "");
    }
    for (const BodyInfo& b : ev.model.bodies())
        std::printf("  body %-6s %-18s %-7s %3u faces  vol %.3f mm3  area %.3f mm2  size %.3f x %.3f x %.3f\n",
                    body_label(b.key).c_str(), b.name.c_str(), b.kind == BodyKind::Solid ? "solid" : "surface",
                    b.faces, b.volume, b.area, b.bmax.x - b.bmin.x, b.bmax.y - b.bmin.y, b.bmax.z - b.bmin.z);
    int rc = ev.ok ? 0 : 3;
    for (int i = 2; i < argc; ++i) {
        if (std::string(argv[i]) != "--trace") continue;
        // Replay with the marker after each feature: what every step left.
        for (size_t m = 1; m <= doc.features.size(); ++m) {
            Document d = doc;
            d.marker = m;
            const Evaluation e = evaluate(d);
            const FeatureResult& r = e.results[m - 1];
            std::printf("  after %-16s %s %s %s\n", doc.features[m - 1].name.c_str(),
                        r.state == FeatureState::Failed ? "FAILED" : "ok", r.message.c_str(), r.detail.c_str());
            for (const BodyInfo& b : e.model.bodies())
                std::printf("      %-6s vol %.3f  min %.3f %.3f %.3f  max %.3f %.3f %.3f\n", body_label(b.key).c_str(),
                            b.volume, b.bmin.x, b.bmin.y, b.bmin.z, b.bmax.x, b.bmax.y, b.bmax.z);
            photon::geom::PlaneFrame f;
            if (e.model.sketch_frame(doc.features[m - 1].id, &f))
                std::printf("      plane origin %.3f %.3f %.3f  normal %.3f %.3f %.3f\n", f.origin.x, f.origin.y,
                            f.origin.z, f.z.x, f.z.y, f.z.z);
        }
    }
    for (int i = 2; i + 1 < argc; i += 2) {
        const std::string flag = argv[i], out = argv[i + 1];
        if (flag == "--trace") {
            --i;
            continue;
        }
        bool ok = false;
        if (flag == "--step") ok = ev.model.export_step(out, {}, &err);
        else if (flag == "--iges") ok = ev.model.export_iges(out, {}, &err);
        else if (flag == "--stl") ok = ev.model.export_stl(out, {}, 3.0, &err);
        else if (flag == "--brep") ok = ev.model.export_brep(out, {}, &err);
        else if (flag == "--carbon") ok = save_document(out, doc, false, &err);
        else err = "unknown option " + flag;
        std::printf("  %s %s: %s\n", flag.c_str(), out.c_str(), ok ? "written" : err.c_str());
        if (!ok) rc = 1;
    }
    return rc;
}
