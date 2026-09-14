#include "camera.hpp"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdlib>
#include <iostream>

using photon::Camera;

namespace {

void require(bool condition, const char* message) {
    if (condition) return;
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
}

float pivot_depth(const Camera& camera) {
    const glm::vec4 clip = camera.proj(1.0f) * camera.view() *
                           glm::vec4(camera.pivot(), 1.0f);
    require(std::isfinite(clip.z) && std::isfinite(clip.w) && clip.w != 0.0f,
            "pivot projection must be finite");
    return clip.z / clip.w;
}

void require_pivot_visible(const Camera& camera, const char* message) {
    const float depth = pivot_depth(camera);
    require(depth >= 0.0f && depth <= 1.0f, message);
}

} // namespace

int main() {
    Camera camera;
    camera.set_scene_scale(10.0f);
    camera.fit(glm::vec3(0.0f), 10.0f, 1.0f);
    camera.snap();

    require_pivot_visible(camera, "fitted perspective pivot must be visible");

    // Reproduce the regression: fit() used to set a fixed far plane, while
    // repeated zoom-out increased distance until the pivot crossed it.
    for (int i = 0; i < 100; ++i) camera.dolly(-1.0f);
    camera.snap();
    require(camera.distance() > 100000.0f,
            "test must move well beyond the original fitted far plane");
    require_pivot_visible(camera, "zoomed-out perspective pivot must stay visible");

    camera.set_ortho(true);
    require_pivot_visible(camera, "zoomed-out orthographic pivot must stay visible");

    std::cout << "camera_test: all checks passed\n";
    return 0;
}
