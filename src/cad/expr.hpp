#pragma once
// Typed values for the timeline (GEOMETRY.md "Exact modeling core").
//
// Every number a feature holds is an Expr: the text the person typed ("40",
// "width / 2 + 3", "15 deg") and the value it last evaluated to in canonical
// units (millimetres, degrees, plain counts). Named document parameters are
// Exprs too, so "width = 120" retyped once moves every feature that says
// "width". Pure: no kernel, no UI.
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace photon::cad {

// What a value measures. Bare numbers in a Length expression are document
// units; in an Angle expression they are degrees.
enum class Dim : uint8_t { Length = 0, Angle = 1, Count = 2, Scalar = 3 };

struct Expr {
    std::string text;   // as typed; empty means "the literal value"
    double value = 0.0; // canonical: mm, degrees, count

    Expr() = default;
    Expr(double v) : value(v) {} // NOLINT: literal construction is the point
    // Literal with readable text ("12.5").
    static Expr lit(double v);
    bool literal() const;  // the text is a plain number (or empty)
    friend bool operator==(const Expr&, const Expr&) = default;
};

struct Parameter {
    std::string name;    // identifier: [A-Za-z_][A-Za-z0-9_]*
    std::string expr;    // "120", "width / 2"
    Dim dim = Dim::Length;
    std::string comment;
    double value = 0.0;  // canonical, resolved
    friend bool operator==(const Parameter&, const Parameter&) = default;
};

// Looks a parameter up by name; returns false when there is none.
using Lookup = std::function<bool(const std::string& name, double* value, Dim* dim)>;

// Evaluate `text` as a value of kind `expect`. `doc_unit_mm` is millimetres
// per document unit (1 for mm, 25.4 for inches). Grammar: + - * / ^,
// parentheses, unary minus, units (mm cm m in ft deg rad), parameters and
// the functions sqrt abs sin cos tan asin acos atan atan2 min max round
// floor ceil, constants pi and e. Returns false with a short reason.
bool eval(const std::string& text, Dim expect, double doc_unit_mm, const Lookup& lookup,
          double* out, std::string* error = nullptr);

// Resolve every parameter in dependency order. A cycle, an unknown name or a
// bad expression fails the whole table and names the parameter.
bool resolve_parameters(std::vector<Parameter>* params, double doc_unit_mm,
                        std::string* error = nullptr);

// Is `name` usable as a parameter name (identifier, not a unit/function)?
bool valid_name(const std::string& name);

// Names a parameter expression refers to (for dependency display).
std::vector<std::string> referenced_names(const std::string& text);

// Plain number formatting for literal Exprs and readouts ("12.5", "0.001").
std::string format_number(double v);

} // namespace photon::cad
