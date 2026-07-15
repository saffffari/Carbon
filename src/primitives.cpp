#include "primitives.hpp"

#include <cmath>

namespace photon {

namespace {
constexpr float kTau = 6.28318530718f;

void vert(Mesh& m, float x, float y, float z) {
    m.verts.push_back({{x, y, z}, {0, 0, 0}, {200, 200, 205, 255}});
}
void tri(Mesh& m, uint32_t a, uint32_t b, uint32_t c) {
    m.indices.push_back(a);
    m.indices.push_back(b);
    m.indices.push_back(c);
}
void finalize(Mesh& m) {
    glm::vec3 lo{1e30f}, hi{-1e30f};
    for (auto& v : m.verts) {
        lo = glm::min(lo, v.pos);
        hi = glm::max(hi, v.pos);
    }
    m.bmin = lo;
    m.bmax = hi;
}
} // namespace

Mesh make_box(float sx, float sy, float sz) {
    Mesh m;
    float x = sx * 0.5f, y = sy * 0.5f;
    auto quad = [&](glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d) {
        uint32_t base = (uint32_t)m.verts.size();
        vert(m, a.x, a.y, a.z);
        vert(m, b.x, b.y, b.z);
        vert(m, c.x, c.y, c.z);
        vert(m, d.x, d.y, d.z);
        tri(m, base, base + 1, base + 2);
        tri(m, base, base + 2, base + 3);
    };
    glm::vec3 v000{-x, -y, 0}, v100{x, -y, 0}, v010{-x, y, 0}, v110{x, y, 0};
    glm::vec3 v001{-x, -y, sz}, v101{x, -y, sz}, v011{-x, y, sz}, v111{x, y, sz};
    quad(v000, v010, v110, v100); // bottom (normal -z via winding)
    quad(v001, v101, v111, v011); // top
    quad(v000, v100, v101, v001); // south
    quad(v100, v110, v111, v101); // east
    quad(v110, v010, v011, v111); // north
    quad(v010, v000, v001, v011); // west
    finalize(m);
    return m;
}

Mesh make_cylinder(float dia, float h, int seg) {
    Mesh m;
    float r = dia * 0.5f;
    uint32_t c0 = 0, c1 = 1;
    vert(m, 0, 0, 0); // bottom center
    vert(m, 0, 0, h); // top center
    uint32_t ring = (uint32_t)m.verts.size();
    for (int i = 0; i < seg; ++i) {
        float a = kTau * (float)i / (float)seg;
        vert(m, r * std::cos(a), r * std::sin(a), 0);
        vert(m, r * std::cos(a), r * std::sin(a), h);
    }
    for (int i = 0; i < seg; ++i) {
        uint32_t b0 = ring + 2 * i, t0 = b0 + 1;
        uint32_t b1 = ring + 2 * ((i + 1) % seg), t1 = b1 + 1;
        tri(m, b0, b1, t1); // wall
        tri(m, b0, t1, t0);
        tri(m, c0, b1, b0); // bottom cap (faces -z)
        tri(m, c1, t0, t1); // top cap (faces +z)
    }
    finalize(m);
    return m;
}

Mesh make_sphere(float dia, int seg, int rings) {
    Mesh m;
    float r = dia * 0.5f, cz = dia * 0.5f; // rests on z = 0
    // Rings of latitude between the poles.
    vert(m, 0, 0, cz - r); // south pole
    for (int j = 1; j < rings; ++j) {
        float th = 3.14159265f * (float)j / (float)rings;
        float sz = -std::cos(th), sr = std::sin(th);
        for (int i = 0; i < seg; ++i) {
            float a = kTau * (float)i / (float)seg;
            vert(m, r * sr * std::cos(a), r * sr * std::sin(a), cz + r * sz);
        }
    }
    vert(m, 0, 0, cz + r); // north pole
    uint32_t np = (uint32_t)m.verts.size() - 1;
    auto rv = [&](int j, int i) { return 1u + (uint32_t)(j - 1) * seg + (uint32_t)(i % seg); };
    for (int i = 0; i < seg; ++i) {
        tri(m, 0, rv(1, i + 1), rv(1, i)); // south cap
        tri(m, np, rv(rings - 1, i), rv(rings - 1, i + 1)); // north cap
    }
    for (int j = 1; j < rings - 1; ++j)
        for (int i = 0; i < seg; ++i) {
            tri(m, rv(j, i), rv(j, i + 1), rv(j + 1, i + 1));
            tri(m, rv(j, i), rv(j + 1, i + 1), rv(j + 1, i));
        }
    finalize(m);
    return m;
}

Mesh make_cone(float dia, float h, int seg) {
    Mesh m;
    float r = dia * 0.5f;
    vert(m, 0, 0, 0); // base center
    vert(m, 0, 0, h); // apex
    uint32_t ring = (uint32_t)m.verts.size();
    for (int i = 0; i < seg; ++i) {
        float a = kTau * (float)i / (float)seg;
        vert(m, r * std::cos(a), r * std::sin(a), 0);
    }
    for (int i = 0; i < seg; ++i) {
        uint32_t b0 = ring + i, b1 = ring + (i + 1) % seg;
        tri(m, 0, b1, b0); // base (faces -z)
        tri(m, 1, b0, b1); // flank
    }
    finalize(m);
    return m;
}

Mesh make_plane(float sx, float sy) {
    Mesh m;
    float x = sx * 0.5f, y = sy * 0.5f;
    vert(m, -x, -y, 0);
    vert(m, x, -y, 0);
    vert(m, x, y, 0);
    vert(m, -x, y, 0);
    tri(m, 0, 1, 2);
    tri(m, 0, 2, 3);
    finalize(m);
    return m;
}

} // namespace photon
