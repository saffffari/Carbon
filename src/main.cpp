#include "app.hpp"

#include <cstring>
#include <string>

// 6Photon — a fast, GPU-accelerated CAD viewer / light editor.
//   6photon [model.step|.stl|.obj|.ply] [--shot]
// --shot renders a few frames, saves one PNG to progress/, and exits (headless
//        smoke test). You can also drag-and-drop a model onto the window.
int main(int argc, char** argv) {
    std::string initial_file;
    bool autoshot = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--shot") == 0) autoshot = true;
        else if (initial_file.empty()) initial_file = argv[i];
    }
    photon::App app;
    app.run(initial_file, autoshot);
    return 0;
}
