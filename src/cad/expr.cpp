#include "expr.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>

namespace photon::cad {

namespace {

// Loose dimension tracking: enough to read "width / 2 + 3" the way a person
// means it (3 document units) without a full unit algebra.
enum class K : uint8_t { None, Length, Angle, Area };

struct V {
    double v = 0.0;
    K k = K::None;
};

const std::set<std::string>& reserved() {
    static const std::set<std::string> r = {
        "mm", "cm", "m", "in", "ft", "deg", "rad", "pi", "e", "sqrt", "abs", "sin", "cos",
        "tan", "asin", "acos", "atan", "atan2", "min", "max", "round", "floor", "ceil"};
    return r;
}

struct Parser {
    const std::string& s;
    size_t i = 0;
    double unit_mm = 1.0;
    const Lookup* lookup = nullptr;
    std::string err;
    std::vector<std::string>* names = nullptr; // collect identifiers only

    explicit Parser(const std::string& text) : s(text) {}

    void ws() {
        while (i < s.size() && std::isspace((unsigned char)s[i])) ++i;
    }
    bool eat(char c) {
        ws();
        if (i < s.size() && s[i] == c) {
            ++i;
            return true;
        }
        return false;
    }
    bool fail(const std::string& why) {
        if (err.empty()) err = why;
        return false;
    }
    std::string ident() {
        ws();
        size_t b = i;
        if (i < s.size() && (std::isalpha((unsigned char)s[i]) || s[i] == '_')) {
            ++i;
            while (i < s.size() && (std::isalnum((unsigned char)s[i]) || s[i] == '_')) ++i;
        }
        return s.substr(b, i - b);
    }

    // Converts a number that is followed by a unit word.
    bool unit_suffix(V* x) {
        ws();
        size_t save = i;
        if (i < s.size() && s[i] == '"') {
            ++i;
            x->v *= 25.4;
            x->k = K::Length;
            return true;
        }
        if (i + 1 < s.size() && (unsigned char)s[i] == 0xC2 && (unsigned char)s[i + 1] == 0xB0) {
            i += 2; // UTF-8 degree sign
            x->k = K::Angle;
            return true;
        }
        std::string w = ident();
        if (w == "mm") { x->k = K::Length; return true; }
        if (w == "cm") { x->v *= 10.0; x->k = K::Length; return true; }
        if (w == "m") { x->v *= 1000.0; x->k = K::Length; return true; }
        if (w == "in") { x->v *= 25.4; x->k = K::Length; return true; }
        if (w == "ft") { x->v *= 304.8; x->k = K::Length; return true; }
        if (w == "deg") { x->k = K::Angle; return true; }
        if (w == "rad") { x->v *= 180.0 / M_PI; x->k = K::Angle; return true; }
        i = save; // not a unit: leave it for the caller (e.g. "2 width" is an error later)
        return false;
    }

    // Unitless operands next to a length are document units.
    void promote(V* a, V* b) {
        if (a->k == K::Length && b->k == K::None) { b->v *= unit_mm; b->k = K::Length; }
        else if (b->k == K::Length && a->k == K::None) { a->v *= unit_mm; a->k = K::Length; }
        else if (a->k == K::Angle && b->k == K::None) b->k = K::Angle;
        else if (b->k == K::Angle && a->k == K::None) a->k = K::Angle;
    }

    bool expr(V* out) {
        V a;
        if (!term(&a)) return false;
        for (;;) {
            ws();
            if (eat('+') || (i < s.size() && s[i] == '-' && (++i, true))) {
                const bool plus = s[i - 1] == '+';
                V b;
                if (!term(&b)) return false;
                promote(&a, &b);
                if (a.k != b.k) return fail("UNITS DO NOT ADD UP");
                a.v = plus ? a.v + b.v : a.v - b.v;
                continue;
            }
            break;
        }
        *out = a;
        return true;
    }

    bool term(V* out) {
        V a;
        if (!unary(&a)) return false;
        for (;;) {
            ws();
            if (i < s.size() && (s[i] == '*' || s[i] == '/')) {
                const char op = s[i++];
                V b;
                if (!unary(&b)) return false;
                if (op == '*') {
                    if (a.k == K::Length && b.k == K::Length) a.k = K::Area;
                    else if (a.k == K::None) a.k = b.k;
                    a.v *= b.v;
                } else {
                    if (std::fabs(b.v) < 1e-300) return fail("DIVISION BY ZERO");
                    if (a.k == b.k) a.k = K::None;
                    else if (a.k == K::Area && b.k == K::Length) a.k = K::Length;
                    else if (b.k != K::None) return fail("UNITS DO NOT DIVIDE");
                    a.v /= b.v;
                }
                continue;
            }
            break;
        }
        *out = a;
        return true;
    }

    bool unary(V* out) {
        ws();
        if (eat('-')) {
            if (!unary(out)) return false;
            out->v = -out->v;
            return true;
        }
        if (eat('+')) return unary(out);
        return power(out);
    }

    bool power(V* out) {
        if (!atom(out)) return false;
        if (eat('^')) {
            V b;
            if (!unary(&b)) return false;
            if (b.k != K::None) return fail("EXPONENT MUST BE A NUMBER");
            if (out->k == K::Length && b.v == 2.0) out->k = K::Area;
            else if (out->k != K::None && b.v != 1.0) return fail("UNITS DO NOT RAISE");
            out->v = std::pow(out->v, b.v);
        }
        if (!std::isfinite(out->v)) return fail("NOT A FINITE NUMBER");
        return true;
    }

    bool call(const std::string& f, V* out) {
        std::vector<V> args;
        if (!eat(')')) {
            for (;;) {
                V a;
                if (!expr(&a)) return false;
                args.push_back(a);
                if (eat(')')) break;
                if (!eat(',')) return fail("EXPECTED , OR )");
            }
        }
        auto need = [&](size_t n) {
            if (args.size() != n) return fail(f + " TAKES " + std::to_string(n));
            return true;
        };
        auto deg = [&](const V& a) { return a.v * M_PI / 180.0; }; // unitless = degrees
        if (f == "sqrt") {
            if (!need(1)) return false;
            if (args[0].v < 0) return fail("SQRT OF A NEGATIVE");
            out->v = std::sqrt(args[0].v);
            out->k = args[0].k == K::Area ? K::Length : K::None;
        } else if (f == "abs") {
            if (!need(1)) return false;
            *out = args[0];
            out->v = std::fabs(out->v);
        } else if (f == "sin" || f == "cos" || f == "tan") {
            if (!need(1)) return false;
            if (args[0].k != K::None && args[0].k != K::Angle) return fail(f + " TAKES AN ANGLE");
            const double r = deg(args[0]);
            out->v = f == "sin" ? std::sin(r) : (f == "cos" ? std::cos(r) : std::tan(r));
            out->k = K::None;
        } else if (f == "asin" || f == "acos" || f == "atan") {
            if (!need(1)) return false;
            const double x = args[0].v;
            if (f != "atan" && (x < -1.0 || x > 1.0)) return fail(f + " OUT OF RANGE");
            const double r = f == "asin" ? std::asin(x) : (f == "acos" ? std::acos(x) : std::atan(x));
            out->v = r * 180.0 / M_PI;
            out->k = K::Angle;
        } else if (f == "atan2") {
            if (!need(2)) return false;
            out->v = std::atan2(args[0].v, args[1].v) * 180.0 / M_PI;
            out->k = K::Angle;
        } else if (f == "min" || f == "max") {
            if (args.empty()) return fail(f + " NEEDS VALUES");
            V acc = args[0];
            for (size_t k = 1; k < args.size(); ++k) {
                V b = args[k];
                promote(&acc, &b);
                if (acc.k != b.k) return fail("UNITS DO NOT COMPARE");
                acc.v = f == "min" ? std::min(acc.v, b.v) : std::max(acc.v, b.v);
            }
            *out = acc;
        } else if (f == "round" || f == "floor" || f == "ceil") {
            if (!need(1)) return false;
            *out = args[0];
            out->v = f == "round" ? std::round(out->v)
                                  : (f == "floor" ? std::floor(out->v) : std::ceil(out->v));
        } else {
            return fail("UNKNOWN FUNCTION " + f);
        }
        return true;
    }

    bool atom(V* out) {
        ws();
        if (i >= s.size()) return fail("EXPECTED A VALUE");
        if (eat('(')) {
            if (!expr(out)) return false;
            if (!eat(')')) return fail("MISSING )");
            unit_suffix(out);
            return true;
        }
        const char c = s[i];
        if (std::isdigit((unsigned char)c) || c == '.') {
            const char* b = s.c_str() + i;
            char* e = nullptr;
            const double v = std::strtod(b, &e);
            if (e == b) return fail("BAD NUMBER");
            i += (size_t)(e - b);
            out->v = v;
            out->k = K::None;
            unit_suffix(out);
            return true;
        }
        if (std::isalpha((unsigned char)c) || c == '_') {
            const std::string id = ident();
            if (eat('(')) return call(id, out);
            if (id == "pi" || id == "e") {
                out->v = id == "pi" ? M_PI : M_E;
                out->k = K::None;
                unit_suffix(out);
                return true;
            }
            if (names) {
                names->push_back(id);
                out->v = 1.0;
                out->k = K::None;
                return true;
            }
            double v = 0.0;
            Dim d = Dim::Scalar;
            if (!lookup || !*lookup || !(*lookup)(id, &v, &d)) return fail("UNKNOWN NAME " + id);
            out->v = v;
            out->k = d == Dim::Length ? K::Length : (d == Dim::Angle ? K::Angle : K::None);
            return true;
        }
        return fail(std::string("UNEXPECTED ") + c);
    }
};

std::string upper(std::string s) {
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

} // namespace

Expr Expr::lit(double v) {
    Expr e;
    e.value = v;
    e.text = format_number(v);
    return e;
}

bool Expr::literal() const {
    if (text.empty()) return true;
    const char* b = text.c_str();
    char* e = nullptr;
    std::strtod(b, &e);
    if (e == b) return false;
    while (*e && std::isspace((unsigned char)*e)) ++e;
    return *e == 0;
}

std::string format_number(double v) {
    if (!std::isfinite(v)) return "0";
    if (std::fabs(v) < 5e-10) v = 0.0;
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.6f", v);
    std::string s(buf);
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

bool valid_name(const std::string& name) {
    if (name.empty() || name.size() > 48) return false;
    if (!(std::isalpha((unsigned char)name[0]) || name[0] == '_')) return false;
    for (char c : name)
        if (!(std::isalnum((unsigned char)c) || c == '_')) return false;
    return reserved().count(name) == 0;
}

std::vector<std::string> referenced_names(const std::string& text) {
    std::vector<std::string> names;
    Parser p(text);
    p.names = &names;
    V v;
    p.expr(&v);
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}

bool eval(const std::string& text, Dim expect, double doc_unit_mm, const Lookup& lookup,
          double* out, std::string* error) {
    Parser p(text);
    p.unit_mm = doc_unit_mm > 0.0 ? doc_unit_mm : 1.0;
    p.lookup = &lookup;
    V v;
    bool ok = p.expr(&v);
    p.ws();
    if (ok && p.i != text.size()) ok = p.fail("UNEXPECTED " + text.substr(p.i, 8));
    if (ok) {
        switch (expect) {
            case Dim::Length:
                if (v.k == K::None) { v.v *= p.unit_mm; v.k = K::Length; }
                if (v.k != K::Length) ok = p.fail("EXPECTED A LENGTH");
                break;
            case Dim::Angle:
                if (v.k == K::None) v.k = K::Angle;
                if (v.k != K::Angle) ok = p.fail("EXPECTED AN ANGLE");
                break;
            case Dim::Count:
                if (v.k != K::None) ok = p.fail("EXPECTED A COUNT");
                else if (std::fabs(v.v - std::round(v.v)) > 1e-9) ok = p.fail("EXPECTED A WHOLE NUMBER");
                break;
            case Dim::Scalar:
                if (v.k != K::None) ok = p.fail("EXPECTED A PLAIN NUMBER");
                break;
        }
    }
    if (ok && !std::isfinite(v.v)) ok = p.fail("NOT A FINITE NUMBER");
    if (!ok) {
        if (error) *error = upper(p.err.empty() ? "BAD EXPRESSION" : p.err);
        return false;
    }
    *out = v.v;
    return true;
}

bool resolve_parameters(std::vector<Parameter>* params, double doc_unit_mm, std::string* error) {
    std::map<std::string, size_t> index;
    for (size_t k = 0; k < params->size(); ++k) {
        const Parameter& p = (*params)[k];
        if (!valid_name(p.name)) {
            if (error) *error = "BAD PARAMETER NAME " + p.name;
            return false;
        }
        if (index.count(p.name)) {
            if (error) *error = "DUPLICATE PARAMETER " + p.name;
            return false;
        }
        index[p.name] = k;
    }
    // 0 unvisited, 1 in progress, 2 done
    std::vector<int> state(params->size(), 0);
    std::function<bool(size_t)> visit = [&](size_t k) -> bool {
        if (state[k] == 2) return true;
        Parameter& p = (*params)[k];
        if (state[k] == 1) {
            if (error) *error = "PARAMETER " + p.name + " REFERS TO ITSELF";
            return false;
        }
        state[k] = 1;
        for (const std::string& n : referenced_names(p.expr)) {
            auto it = index.find(n);
            if (it == index.end()) continue; // reported by eval below
            if (!visit(it->second)) return false;
        }
        Lookup look = [&](const std::string& n, double* v, Dim* d) {
            auto it = index.find(n);
            if (it == index.end() || state[it->second] != 2) return false;
            *v = (*params)[it->second].value;
            *d = (*params)[it->second].dim;
            return true;
        };
        std::string why;
        double v = 0.0;
        if (!eval(p.expr, p.dim, doc_unit_mm, look, &v, &why)) {
            if (error) *error = p.name + ": " + why;
            return false;
        }
        p.value = v;
        state[k] = 2;
        return true;
    };
    for (size_t k = 0; k < params->size(); ++k)
        if (!visit(k)) return false;
    return true;
}

} // namespace photon::cad
