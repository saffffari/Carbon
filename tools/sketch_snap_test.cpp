#include "sketch_snap.hpp"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

using namespace photon;
static int passed = 0, failed = 0;
#define CHECK(x, name) do { if (x) ++passed; else { ++failed; std::printf("FAIL: %s\n", name); } } while (0)

int main() {
    glm::dvec2 p;
    CHECK(sketch_segment_intersection({-2, 0}, {3, 0}, {0, -2}, {0, 2}, &p) &&
          glm::length(p) < 1e-14, "finite perpendicular intersection");
    CHECK(!sketch_segment_intersection({0, 0}, {1, 0}, {2, -1}, {2, 1}, &p),
          "extension outside segment is not a snap");
    CHECK(!sketch_segment_intersection({0, 0}, {2, 0}, {1, 0}, {3, 0}, &p),
          "overlap does not invent a unique intersection");
    CHECK(!sketch_segment_intersection({0, 0}, {0, 0}, {0, -1}, {0, 1}, &p),
          "zero-length input rejected");
    CHECK(!sketch_segment_intersection({0, 0}, {1, 0},
          {0, std::numeric_limits<double>::quiet_NaN()}, {1, 1}, &p), "NaN rejected");
    CHECK(sketch_segment_intersection({0, 0}, {1e-9, 0}, {5e-10, -1e-9}, {5e-10, 1e-9}, &p) &&
          std::abs(p.x - 5e-10) < 1e-20, "tiny features keep scale-aware intersection");
    CHECK(sketch_segment_intersection({1e9, 1e9}, {1e9 + 2, 1e9},
          {1e9 + 1, 1e9 - 1}, {1e9 + 1, 1e9 + 1}, &p) && p.x == 1e9 + 1,
          "large-coordinate local intersection");
    CHECK(sketch_orthogonal({2, 3}, {7, 5}) == glm::dvec2(7, 3), "horizontal ortho");
    CHECK(sketch_orthogonal({2, 3}, {0, -9}) == glm::dvec2(2, -9), "vertical ortho");
    CHECK(sketch_point_at_length({2, 3}, {5, 7}, 12.0, &p) &&
          std::abs(glm::length(p - glm::dvec2(2, 3)) - 12.0) < 1e-12, "typed exact length");
    CHECK(!sketch_point_at_length({0, 0}, {0, 0}, 12.0, &p), "typed length needs direction");
    CHECK(!sketch_point_at_length({0, 0}, {1, 0}, -2.0, &p), "negative length rejected");
    CHECK(!sketch_point_at_length({0, 0}, {1, 0}, std::numeric_limits<double>::infinity(), &p),
          "infinite length rejected");

    std::vector<glm::dvec2> horizontal{{-0.8, 0}, {0.8, 0}};
    std::vector<glm::dvec2> vertical{{0, -0.8}, {0, 0.8}};
    std::vector<SketchPathView> paths{{horizontal, false}, {vertical, false}};
    auto hit = query_sketch_snap(paths, glm::dmat4(1), glm::mat4(1), {1000, 1000}, {503, 497});
    CHECK(hit.type == SnapType::Intersection && glm::length(hit.point) < 1e-12,
          "reference INT outranks both segment midpoints");
    hit = query_sketch_snap(paths, glm::dmat4(1), glm::mat4(1), {1000, 1000}, {101, 500});
    CHECK(hit.type == SnapType::End && hit.point == horizontal.front(), "endpoint priority and exact coordinates");
    hit = query_sketch_snap(paths, glm::dmat4(1), glm::mat4(1), {1000, 1000}, {250, 504});
    CHECK(hit.type == SnapType::OnEdge && glm::length(hit.px - glm::vec2(250, 500)) < 1e-4f,
          "reference on-edge snap");
    hit = query_sketch_snap(paths, glm::dmat4(1), glm::mat4(1), {1000, 1000}, {250, 250});
    CHECK(!hit.valid(), "outside pick tolerance does not snap");

    std::vector<glm::dvec2> open{{-.8, -.8}, {-.8, .8}, {.8, .8}};
    paths = {{open, false}};
    hit = query_sketch_snap(paths, glm::dmat4(1), glm::mat4(1), {1000, 1000}, {500, 500});
    CHECK(!hit.valid(), "open construction path has no phantom closing edge");
    paths[0].closed = true;
    hit = query_sketch_snap(paths, glm::dmat4(1), glm::mat4(1), {1000, 1000}, {500, 500});
    CHECK(hit.valid(), "closed manufacturing profile includes closing edge");

    std::vector<glm::dvec2> receding{{-1, -1}, {1, 2}};
    paths = {{receding, false}};
    const auto vp = glm::perspective(0.8f, 1.0f, 0.01f, 100.0f) *
                    glm::lookAt(glm::vec3(0, -5, 3), glm::vec3(0), glm::vec3(0, 0, 1));
    auto project = [&](glm::dvec2 point) {
        const auto c = glm::dmat4(vp) * glm::dvec4(point, 0, 1);
        return glm::vec2((c.x / c.w * .5 + .5) * 1000, (.5 - c.y / c.w * .5) * 1000);
    };
    const auto cursor = glm::mix(project(receding[0]), project(receding[1]), 0.27f);
    hit = query_sketch_snap(paths, glm::dmat4(1), vp, {1000, 1000}, cursor, 2.0f);
    CHECK(hit.type == SnapType::OnEdge && glm::length(project(hit.point) - cursor) < 1e-3f,
          "perspective picked point reprojects under cursor");
    std::printf("sketch_snap_test: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
