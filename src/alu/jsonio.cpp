#include "jsonio.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace photon::alu {

// ---------------------------------------------------------------------------
// JValue accessors
// ---------------------------------------------------------------------------

const JValue* JValue::get(const std::string& key) const {
    if (kind != Kind::Object) return nullptr;
    for (size_t k = 0; k < keys.size(); ++k)
        if (keys[k] == key) return &array[k];
    return nullptr;
}

double JValue::num(const std::string& key, double def) const {
    const JValue* v = get(key);
    return (v && v->kind == Kind::Number) ? v->number : def;
}

bool JValue::flag(const std::string& key, bool def) const {
    const JValue* v = get(key);
    return (v && v->kind == Kind::Bool) ? v->boolean : def;
}

std::string JValue::str(const std::string& key, const std::string& def) const {
    const JValue* v = get(key);
    return (v && v->kind == Kind::String) ? v->string : def;
}

JValue& JValue::set(const std::string& key, JValue v) {
    keys.push_back(key);
    array.push_back(std::move(v));
    return array.back();
}

JValue& JValue::push(JValue v) {
    array.push_back(std::move(v));
    return array.back();
}

// ---------------------------------------------------------------------------
// Parser — recursive descent, depth-capped
// ---------------------------------------------------------------------------

namespace {

struct Parser {
    const char* s;
    size_t n, i = 0;
    std::string* err;
    static constexpr int kMaxDepth = 64;

    bool fail(const char* why) {
        if (err) {
            char buf[128];
            std::snprintf(buf, sizeof buf, "byte %zu: %s", i, why);
            *err = buf;
        }
        return false;
    }
    void ws() {
        while (i < n && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    }
    bool lit(const char* word, size_t len) {
        if (i + len > n || std::memcmp(s + i, word, len) != 0) return fail("bad literal");
        i += len;
        return true;
    }

    bool string(std::string* out) {
        ++i; // opening quote
        out->clear();
        while (i < n) {
            unsigned char c = (unsigned char)s[i];
            if (c == '"') { ++i; return true; }
            if (c == '\\') {
                if (++i >= n) break;
                switch (s[i]) {
                    case '"': out->push_back('"'); break;
                    case '\\': out->push_back('\\'); break;
                    case '/': out->push_back('/'); break;
                    case 'b': out->push_back('\b'); break;
                    case 'f': out->push_back('\f'); break;
                    case 'n': out->push_back('\n'); break;
                    case 'r': out->push_back('\r'); break;
                    case 't': out->push_back('\t'); break;
                    case 'u': {
                        if (i + 4 >= n) return fail("truncated \\u escape");
                        unsigned cp = 0;
                        for (int k = 1; k <= 4; ++k) {
                            char h = s[i + k];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                            else return fail("bad \\u escape");
                        }
                        i += 4;
                        // UTF-8 encode (surrogate pairs unsupported: formats we
                        // write never emit them; reject instead of mojibake).
                        if (cp >= 0xD800 && cp <= 0xDFFF) return fail("surrogate \\u escape");
                        if (cp < 0x80) out->push_back((char)cp);
                        else if (cp < 0x800) {
                            out->push_back((char)(0xC0 | (cp >> 6)));
                            out->push_back((char)(0x80 | (cp & 0x3F)));
                        } else {
                            out->push_back((char)(0xE0 | (cp >> 12)));
                            out->push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                            out->push_back((char)(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default: return fail("bad escape");
                }
                ++i;
            } else if (c < 0x20) {
                return fail("control character in string");
            } else {
                out->push_back((char)c);
                ++i;
            }
        }
        return fail("unterminated string");
    }

    bool value(JValue* out, int depth) {
        if (depth > kMaxDepth) return fail("nesting too deep");
        ws();
        if (i >= n) return fail("unexpected end");
        char c = s[i];
        if (c == '{') {
            ++i;
            out->kind = JValue::Kind::Object;
            ws();
            if (i < n && s[i] == '}') { ++i; return true; }
            while (true) {
                ws();
                if (i >= n || s[i] != '"') return fail("expected key string");
                std::string key;
                if (!string(&key)) return false;
                ws();
                if (i >= n || s[i] != ':') return fail("expected ':'");
                ++i;
                JValue v;
                if (!value(&v, depth + 1)) return false;
                out->keys.push_back(std::move(key));
                out->array.push_back(std::move(v));
                ws();
                if (i < n && s[i] == ',') { ++i; continue; }
                if (i < n && s[i] == '}') { ++i; return true; }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            ++i;
            out->kind = JValue::Kind::Array;
            ws();
            if (i < n && s[i] == ']') { ++i; return true; }
            while (true) {
                JValue v;
                if (!value(&v, depth + 1)) return false;
                out->array.push_back(std::move(v));
                ws();
                if (i < n && s[i] == ',') { ++i; continue; }
                if (i < n && s[i] == ']') { ++i; return true; }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') {
            out->kind = JValue::Kind::String;
            return string(&out->string);
        }
        if (c == 't') { out->kind = JValue::Kind::Bool; out->boolean = true; return lit("true", 4); }
        if (c == 'f') { out->kind = JValue::Kind::Bool; out->boolean = false; return lit("false", 5); }
        if (c == 'n') { out->kind = JValue::Kind::Null; return lit("null", 4); }
        if (c == '-' || (c >= '0' && c <= '9')) {
            char* end = nullptr;
            double d = std::strtod(s + i, &end);
            if (end == s + i || !std::isfinite(d)) return fail("bad number");
            i = (size_t)(end - s);
            out->kind = JValue::Kind::Number;
            out->number = d;
            return true;
        }
        return fail("unexpected character");
    }
};

void write_string(const std::string& in, std::string* out) {
    out->push_back('"');
    for (unsigned char c : in) {
        switch (c) {
            case '"': *out += "\\\""; break;
            case '\\': *out += "\\\\"; break;
            case '\b': *out += "\\b"; break;
            case '\f': *out += "\\f"; break;
            case '\n': *out += "\\n"; break;
            case '\r': *out += "\\r"; break;
            case '\t': *out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof buf, "\\u%04x", c);
                    *out += buf;
                } else {
                    out->push_back((char)c);
                }
        }
    }
    out->push_back('"');
}

void write_number(double d, std::string* out) {
    // Integers print bare; everything else uses the shortest representation
    // that round-trips a double, so save -> load -> save is bit-stable.
    if (d == (long long)d && std::fabs(d) < 1e15) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%lld", (long long)d);
        *out += buf;
        return;
    }
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.17g", d);
    double back = std::strtod(buf, nullptr);
    if (back == d) {
        for (int prec = 1; prec <= 16; ++prec) {
            char probe[40];
            std::snprintf(probe, sizeof probe, "%.*g", prec, d);
            if (std::strtod(probe, nullptr) == d) { std::strcpy(buf, probe); break; }
        }
    }
    *out += buf;
}

void write_value(const JValue& v, int indent, std::string* out) {
    auto pad = [&](int k) { out->append((size_t)k * 2, ' '); };
    switch (v.kind) {
        case JValue::Kind::Null: *out += "null"; break;
        case JValue::Kind::Bool: *out += v.boolean ? "true" : "false"; break;
        case JValue::Kind::Number: write_number(v.number, out); break;
        case JValue::Kind::String: write_string(v.string, out); break;
        case JValue::Kind::Array: {
            // Scalar-only arrays stay on one line (points, vectors).
            bool nested = false;
            for (const JValue& e : v.array)
                nested |= e.kind == JValue::Kind::Array || e.kind == JValue::Kind::Object;
            if (v.array.empty()) { *out += "[]"; break; }
            if (!nested) {
                *out += "[";
                for (size_t k = 0; k < v.array.size(); ++k) {
                    if (k) *out += ", ";
                    write_value(v.array[k], indent, out);
                }
                *out += "]";
                break;
            }
            *out += "[\n";
            for (size_t k = 0; k < v.array.size(); ++k) {
                pad(indent + 1);
                write_value(v.array[k], indent + 1, out);
                *out += k + 1 < v.array.size() ? ",\n" : "\n";
            }
            pad(indent);
            *out += "]";
            break;
        }
        case JValue::Kind::Object: {
            if (v.keys.empty()) { *out += "{}"; break; }
            *out += "{\n";
            for (size_t k = 0; k < v.keys.size(); ++k) {
                pad(indent + 1);
                write_string(v.keys[k], out);
                *out += ": ";
                write_value(v.array[k], indent + 1, out);
                *out += k + 1 < v.keys.size() ? ",\n" : "\n";
            }
            pad(indent);
            *out += "}";
            break;
        }
    }
}

} // namespace

bool json_parse(const std::string& text, JValue* out, std::string* err) {
    *out = JValue{};
    Parser p{text.data(), text.size(), 0, err};
    if (!p.value(out, 0)) return false;
    p.ws();
    if (p.i != p.n) return p.fail("trailing content");
    return true;
}

std::string json_write(const JValue& v) {
    std::string out;
    write_value(v, 0, &out);
    out.push_back('\n');
    return out;
}

bool json_load_file(const std::string& path, JValue* out, std::string* err) {
    std::FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        if (err) *err = "cannot open " + path;
        return false;
    }
    std::string text;
    char buf[1 << 14];
    size_t got;
    while ((got = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, got);
    std::fclose(f);
    if (!json_parse(text, out, err)) {
        if (err) *err = path + ": " + *err;
        return false;
    }
    return true;
}

bool json_save_file(const std::string& path, const JValue& v, std::string* err) {
    const std::string text = json_write(v);
    const std::string tmp = path + ".tmp";
    std::FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) {
        if (err) *err = "cannot write " + tmp;
        return false;
    }
    const bool wrote = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    const bool closed = std::fclose(f) == 0;
    if (!wrote || !closed) {
        if (err) *err = "short write on " + tmp;
        std::remove(tmp.c_str());
        return false;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        if (err) *err = "cannot replace " + path;
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

} // namespace photon::alu
