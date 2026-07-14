#include "app.hpp"

#include <cstdlib>
#include <cstring>
#include <string>

// 6Photon — a fast, GPU-accelerated CAD viewer / light editor.
//   6photon [model.step|.stl|.obj|.ply] [--shot]
// --shot renders a few frames, saves one PNG to progress/, and exits (headless
//        smoke test). You can also drag-and-drop a model onto the window.
// --mat N assigns material preset N (materials.hpp) to everything on load
//        (smoke-testing the material system headlessly).
int main(int argc, char** argv) {
    std::string initial_file;
    std::string env;
    bool autoshot = false;
    int mode = -1;
    int emode = -1;
    int mat = -1;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--shot") == 0) autoshot = true;
        else if (std::strcmp(argv[i], "--env") == 0 && i + 1 < argc) env = argv[++i];
        else if (std::strcmp(argv[i], "--emode") == 0 && i + 1 < argc) {
            const char* e = argv[++i];
            if (std::strcmp(e, "obj") == 0) emode = 0;
            else if (std::strcmp(e, "pnt") == 0) emode = 1;
            else if (std::strcmp(e, "edg") == 0) emode = 2;
            else if (std::strcmp(e, "face") == 0) emode = 3;
        }
        else if (std::strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            const char* m = argv[++i];
            if (std::strcmp(m, "wire") == 0) mode = 0;
            else if (std::strcmp(m, "ghost") == 0) mode = 1;
            else if (std::strcmp(m, "shade") == 0) mode = 2;
            else if (std::strcmp(m, "path") == 0) mode = 3;
        } else if (std::strcmp(argv[i], "--mat") == 0 && i + 1 < argc) {
            mat = std::atoi(argv[++i]);
        } else if (initial_file.empty()) initial_file = argv[i];
    }
    photon::App app;
    app.run(initial_file, autoshot, mode, env, emode, mat);
    return 0;
}
