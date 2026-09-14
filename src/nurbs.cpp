#include "nurbs.hpp"
#include "alu/jsonio.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <unistd.h>

namespace photon::nurbs {
namespace {

bool fail(std::string* error, const char* message) {
    if (error) *error = message;
    return false;
}
bool finite(glm::dvec3 p) {
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
bool knot_vector(uint32_t degree, uint32_t count, const std::vector<double>& knots) {
    if (degree < 1 || degree > 5 || count < degree + 1 || count > 128 ||
        knots.size() != size_t(count + degree + 1)) return false;
    for (size_t i = 0; i < knots.size(); ++i)
        if (!std::isfinite(knots[i]) || (i && knots[i] < knots[i - 1])) return false;
    if (knots[degree] >= knots[count]) return false;
    // This editor authors open/clamped patches. Periodic or unclamped source
    // curves must remain with their source application until explicitly supported.
    for (uint32_t i = 0; i <= degree; ++i)
        if (knots[i] != knots.front() || knots[knots.size() - 1 - i] != knots.back()) return false;
    if (count > degree + 1 &&
        (knots[degree + 1] <= knots.front() || knots[count - 1] >= knots.back())) return false;
    // An interior multiplicity above degree creates a discontinuous patch.
    uint32_t run = 1;
    for (uint32_t i = degree + 2; i < count; ++i) {
        run = knots[i] == knots[i - 1] ? run + 1 : 1;
        if (run > degree) return false;
    }
    return true;
}
bool valid_poles(const std::vector<Pole>& poles) {
    for (const auto& p : poles)
        if (!finite(p.position) || !std::isfinite(p.weight) || p.weight < 1e-9 || p.weight > 1e9)
            return false;
    return true;
}

// Cox-de Boor basis and analytic first derivative. Each level has one fewer
// entry; zero knot spans contribute zero, including repeated endpoint knots.
bool basis(uint32_t degree, uint32_t count, const std::vector<double>& knots,
           double t, std::vector<double>* values, std::vector<double>* derivatives) {
    if (!std::isfinite(t) || t < knots[degree] || t > knots[count]) return false;
    std::vector<double> level(knots.size() - 1, 0.0), lower;
    if (t == knots[count]) level[count - 1] = 1.0;
    else for (size_t i = 0; i < level.size(); ++i)
        if (t >= knots[i] && t < knots[i + 1]) level[i] = 1.0;
    for (uint32_t p = 1; p <= degree; ++p) {
        if (p == degree && derivatives) lower = level;
        std::vector<double> next(level.size() - 1, 0.0);
        for (size_t i = 0; i < next.size(); ++i) {
            const double left = knots[i + p] - knots[i];
            const double right = knots[i + p + 1] - knots[i + 1];
            if (left > 0) next[i] += (t - knots[i]) / left * level[i];
            if (right > 0) next[i] += (knots[i + p + 1] - t) / right * level[i + 1];
        }
        level = std::move(next);
    }
    *values = std::move(level);
    if (derivatives) {
        derivatives->assign(count, 0.0);
        for (uint32_t i = 0; i < count; ++i) {
            const double left = knots[i + degree] - knots[i];
            const double right = knots[i + degree + 1] - knots[i + 1];
            if (left > 0) (*derivatives)[i] += degree * lower[i] / left;
            if (right > 0) (*derivatives)[i] -= degree * lower[i + 1] / right;
        }
    }
    return true;
}

bool sample_surface(const Surface& s, double u, double v, SurfaceSample* out) {
    std::vector<double> nu, nv, du, dv;
    if (!basis(s.degree_u, s.count_u, s.knots_u, u, &nu, &du) ||
        !basis(s.degree_v, s.count_v, s.knots_v, v, &nv, &dv)) return false;
    glm::dvec3 a(0), au(0), av(0);
    double w = 0, wu = 0, wv = 0;
    for (uint32_t j = 0; j < s.count_v; ++j)
        for (uint32_t i = 0; i < s.count_u; ++i) {
            const auto& pole = s.poles[size_t(j) * s.count_u + i];
            const double f = nu[i] * nv[j] * pole.weight;
            const double fu = du[i] * nv[j] * pole.weight;
            const double fv = nu[i] * dv[j] * pole.weight;
            a += pole.position * f; au += pole.position * fu; av += pole.position * fv;
            w += f; wu += fu; wv += fv;
        }
    if (!std::isfinite(w) || w <= 0) return false;
    SurfaceSample sample;
    sample.position = a / w;
    sample.du = (au - sample.position * wu) / w;
    sample.dv = (av - sample.position * wv) / w;
    if (!finite(sample.position) || !finite(sample.du) || !finite(sample.dv)) return false;
    *out = sample;
    return true;
}

alu::JValue numbers(const std::vector<double>& values) {
    auto array = alu::JValue::make_array();
    for (double x : values) array.push(alu::JValue::of(x));
    return array;
}
bool read_numbers(const alu::JValue* array, std::vector<double>* values) {
    if (!array || !array->is_array() || array->array.size() > 256) return false;
    values->clear();
    for (const auto& x : array->array) {
        if (x.kind != alu::JValue::Kind::Number || !std::isfinite(x.number)) return false;
        values->push_back(x.number);
    }
    return true;
}
bool read_count(const alu::JValue& root, const char* key, uint32_t* out) {
    const auto* n = root.get(key);
    if (!n || n->kind != alu::JValue::Kind::Number || n->number < 1 || n->number > 128 ||
        std::floor(n->number) != n->number) return false;
    *out = uint32_t(n->number);
    return true;
}
}

bool validate(const Curve& c, std::string* error) {
    if (!knot_vector(c.degree, uint32_t(c.poles.size()), c.knots))
        return fail(error, "INVALID CLAMPED NURBS KNOT VECTOR (DEGREE 1-5)");
    if (!valid_poles(c.poles)) return fail(error, "POLES MUST BE FINITE WITH POSITIVE WEIGHTS");
    return true;
}
bool validate(const Surface& s, std::string* error) {
    if (s.units != "mm") return fail(error, "SURFACE AUTHORING UNITS MUST BE EXPLICIT MM");
    if (!knot_vector(s.degree_u, s.count_u, s.knots_u) ||
        !knot_vector(s.degree_v, s.count_v, s.knots_v))
        return fail(error, "INVALID CLAMPED NURBS KNOT VECTOR (DEGREE 1-5)");
    if (s.poles.size() != size_t(s.count_u) * s.count_v || !valid_poles(s.poles))
        return fail(error, "CONTROL GRID MUST MATCH DIMENSIONS; FINITE POLES, POSITIVE WEIGHTS");
    return true;
}
bool evaluate(const Curve& c, double u, glm::dvec3* point, std::string* error) {
    if (!point || !validate(c, error)) return false;
    std::vector<double> n;
    if (!basis(c.degree, uint32_t(c.poles.size()), c.knots, u, &n, nullptr))
        return fail(error, "PARAMETER OUTSIDE NURBS DOMAIN");
    glm::dvec3 p(0);
    double w = 0;
    for (size_t i = 0; i < c.poles.size(); ++i) {
        const double f = n[i] * c.poles[i].weight;
        p += c.poles[i].position * f; w += f;
    }
    if (w <= 0 || !finite(p / w)) return fail(error, "NURBS EVALUATION IS NOT FINITE");
    *point = p / w;
    return true;
}
bool evaluate(const Surface& s, double u, double v, SurfaceSample* sample, std::string* error) {
    if (!sample || !validate(s, error)) return false;
    if (!sample_surface(s, u, v, sample)) return fail(error, "PARAMETER OUTSIDE DOMAIN OR DEGENERATE NURBS");
    return true;
}

Surface planar_patch(double width, double height) {
    Surface s;
    s.knots_u = s.knots_v = {0, 0, 0, 0, 1, 1, 1, 1};
    for (uint32_t v = 0; v < 4; ++v)
        for (uint32_t u = 0; u < 4; ++u)
            s.poles.push_back({{width * u / 3.0, height * v / 3.0, 0}, 1.0});
    return s;
}

bool tessellate(const Surface& s, uint32_t seg_u, uint32_t seg_v, Mesh* mesh, std::string* error) {
    if (!mesh || !validate(s, error)) return false;
    if (seg_u < 1 || seg_v < 1 || seg_u > 256 || seg_v > 256)
        return fail(error, "SURFACE DISPLAY RESOLUTION MUST BE 1-256 PER AXIS");
    Mesh derived;
    derived.bmin = glm::vec3(std::numeric_limits<float>::max());
    derived.bmax = glm::vec3(std::numeric_limits<float>::lowest());
    derived.verts.reserve(size_t(seg_u + 1) * (seg_v + 1));
    for (uint32_t j = 0; j <= seg_v; ++j)
        for (uint32_t i = 0; i <= seg_u; ++i) {
            const double u = i == seg_u ? s.knots_u[s.count_u] :
                std::lerp(s.knots_u[s.degree_u], s.knots_u[s.count_u], double(i) / seg_u);
            const double v = j == seg_v ? s.knots_v[s.count_v] :
                std::lerp(s.knots_v[s.degree_v], s.knots_v[s.count_v], double(j) / seg_v);
            SurfaceSample sample;
            if (!sample_surface(s, u, v, &sample)) return fail(error, "SURFACE SAMPLE IS NOT FINITE");
            const auto normal = glm::cross(sample.du, sample.dv);
            const double n = glm::length(normal);
            if (!std::isfinite(n) || n <= 0) return fail(error, "DEGENERATE CONTROL GRID HAS NO SURFACE NORMAL");
            const glm::vec3 p(sample.position), nn(normal / n);
            if (!finite(glm::dvec3(p))) return fail(error, "SURFACE EXCEEDS DISPLAY FLOAT RANGE");
            derived.verts.push_back({p, nn, {0, 255, 0, 255}});
            derived.bmin = glm::min(derived.bmin, p); derived.bmax = glm::max(derived.bmax, p);
        }
    derived.indices.reserve(size_t(seg_u) * seg_v * 6);
    for (uint32_t j = 0; j < seg_v; ++j)
        for (uint32_t i = 0; i < seg_u; ++i) {
            const uint32_t a = j * (seg_u + 1) + i, b = a + 1, c = a + seg_u + 1, d = c + 1;
            derived.indices.insert(derived.indices.end(), {a, b, d, a, d, c});
        }
    *mesh = std::move(derived);
    return true;
}

bool save(const Surface& s, const std::string& path, std::string* error) {
    if (!validate(s, error)) return false;
    if (path.find('\0') != std::string::npos)
        return fail(error, "NATIVE SURFACE PATH CONTAINS A NUL CHARACTER");
    if (std::filesystem::path(path).extension() != ".carbon-surface")
        return fail(error, "SAVE AUTHORING DATA WITH .carbon-surface EXTENSION");
    std::error_code ec;
    if (std::filesystem::symlink_status(path, ec).type() != std::filesystem::file_type::not_found)
        return fail(error, "CHOOSE A NEW SURFACE COPY PATH; EXISTING FILES AND LINKS ARE PRESERVED");
    using J = alu::JValue;
    auto root = J::make_object();
    root.set("schema", J::of("carbon.surface/v1"));
    root.set("name", J::of(s.name)); root.set("units", J::of(s.units));
    root.set("degree_u", J::of(double(s.degree_u))); root.set("degree_v", J::of(double(s.degree_v)));
    root.set("count_u", J::of(double(s.count_u))); root.set("count_v", J::of(double(s.count_v)));
    root.set("knots_u", numbers(s.knots_u)); root.set("knots_v", numbers(s.knots_v));
    auto poles = J::make_array();
    for (const auto& p : s.poles)
        poles.push(numbers({p.position.x, p.position.y, p.position.z, p.weight}));
    root.set("poles", std::move(poles));
    // Publish a complete sibling file with link(2), which atomically refuses
    // an existing destination, including a symlink created after our precheck.
    const std::string contents = alu::json_write(root);
    std::string temporary = path + ".carbon-XXXXXX";
    const int fd = mkstemp(temporary.data());
    if (fd < 0) return fail(error, "CANNOT CREATE NATIVE SURFACE COPY");
    struct Cleanup {
        int fd;
        const std::string& path;
        ~Cleanup() { if (fd >= 0) close(fd); unlink(path.c_str()); }
    } cleanup{fd, temporary};
    size_t written = 0;
    while (written < contents.size()) {
        const auto count = write(fd, contents.data() + written, contents.size() - written);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return fail(error, "NATIVE SURFACE COPY WRITE FAILED");
        written += size_t(count);
    }
    if (fsync(fd) != 0) return fail(error, "NATIVE SURFACE COPY FLUSH FAILED");
    const int closed = close(fd);
    cleanup.fd = -1;
    if (closed != 0) return fail(error, "NATIVE SURFACE COPY CLOSE FAILED");
    if (link(temporary.c_str(), path.c_str()) != 0)
        return fail(error, "CANNOT PUBLISH COPY; CHOOSE A NEW WRITABLE PATH WITHOUT AN EXISTING FILE OR LINK");
    if (error) error->clear();
    return true;
}

bool load(const std::string& path, Surface* surface, std::string* error) {
    if (!surface) return false;
    std::error_code ec;
    const auto bytes = std::filesystem::file_size(path, ec);
    if (ec || bytes > 4 * 1024 * 1024) return fail(error, "SURFACE FILE MISSING OR EXCEEDS 4 MIB");
    alu::JValue root;
    if (!alu::json_load_file(path, &root, error)) return false;
    if (!root.is_object() || root.str("schema") != "carbon.surface/v1")
        return fail(error, "UNSUPPORTED SURFACE SCHEMA");
    Surface s;
    s.name = root.str("name", "NURBS PATCH"); s.units = root.str("units");
    if (!read_count(root, "degree_u", &s.degree_u) || !read_count(root, "degree_v", &s.degree_v) ||
        !read_count(root, "count_u", &s.count_u) || !read_count(root, "count_v", &s.count_v) ||
        !read_numbers(root.get("knots_u"), &s.knots_u) || !read_numbers(root.get("knots_v"), &s.knots_v))
        return fail(error, "INVALID SURFACE DIMENSIONS OR KNOTS");
    const auto* poles = root.get("poles");
    if (!poles || !poles->is_array() || poles->array.size() != size_t(s.count_u) * s.count_v)
        return fail(error, "CONTROL GRID SIZE MISMATCH");
    for (const auto& p : poles->array) {
        std::vector<double> values;
        if (!read_numbers(&p, &values) || values.size() != 4) return fail(error, "INVALID SURFACE POLE");
        s.poles.push_back({{values[0], values[1], values[2]}, values[3]});
    }
    if (!validate(s, error)) return false;
    *surface = std::move(s);
    return true;
}

} // namespace photon::nurbs
