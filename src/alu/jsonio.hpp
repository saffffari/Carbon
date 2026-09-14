#pragma once
// Minimal strict-subset JSON for the aluprofile catalog and .aluframe
// documents (ALUFRAME.md) — first-party, no third-party dependency for text
// formats we control. Objects, arrays, strings, finite numbers, bools, null.
// Key order is preserved so saved documents diff cleanly.
#include <string>
#include <vector>

namespace photon::alu {

struct JValue {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    // Arrays hold `array`; objects hold `keys` parallel to `array` (the only
    // std container guaranteed to accept the still-incomplete element type).
    std::vector<JValue> array;
    std::vector<std::string> keys;

    // --- typed reads with defaults (missing/mismatched -> default) ----------
    bool is_object() const { return kind == Kind::Object; }
    bool is_array() const { return kind == Kind::Array; }
    const JValue* get(const std::string& key) const; // nullptr when absent
    double num(const std::string& key, double def = 0.0) const;
    bool flag(const std::string& key, bool def = false) const;
    std::string str(const std::string& key, const std::string& def = {}) const;

    // --- construction helpers ----------------------------------------------
    static JValue make_object() { JValue v; v.kind = Kind::Object; return v; }
    static JValue make_array() { JValue v; v.kind = Kind::Array; return v; }
    static JValue of(double n) { JValue v; v.kind = Kind::Number; v.number = n; return v; }
    static JValue of(bool b) { JValue v; v.kind = Kind::Bool; v.boolean = b; return v; }
    static JValue of(const std::string& s) {
        JValue v; v.kind = Kind::String; v.string = s; return v;
    }
    static JValue of(const char* s) { return of(std::string(s)); }
    JValue& set(const std::string& key, JValue v); // append (no dedup), returns added
    JValue& push(JValue v);                        // array append, returns added
};

// Parse `text`; on failure returns false and sets *err to "byte N: reason".
bool json_parse(const std::string& text, JValue* out, std::string* err);

// Serialize with 2-space indentation and round-trip-exact number formatting.
std::string json_write(const JValue& v);

// Whole-file helpers (binary-safe read, atomic-enough write via temp+rename).
bool json_load_file(const std::string& path, JValue* out, std::string* err);
bool json_save_file(const std::string& path, const JValue& v, std::string* err);

} // namespace photon::alu
