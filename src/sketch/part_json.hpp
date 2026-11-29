#pragma once
// .carbon-part: native JSON for a sketch-feature list (GEOMETRY.md
// "Parametric sketch features / Persistence"). Schema 2photon.carbon-part/v1,
// millimetres, no mesh. Loading validates the whole document, re-solves every
// sketch and rejects anything it cannot account for.
#include "part.hpp"

#include "../alu/jsonio.hpp"

#include <string>

namespace photon::sketch {

constexpr const char* kPartSchema = "2photon.carbon-part/v1";

// One sketch as JSON (points, entities, relations, id counters). Loading
// re-solves and refuses a sketch whose relations cannot be satisfied.
alu::JValue sketch_to_json(const Sketch& sketch);
bool sketch_from_json(const alu::JValue& value, Sketch* out, std::string* error = nullptr);

alu::JValue part_to_json(const Part& part);
bool part_from_json(const alu::JValue& value, Part* out, std::string* error = nullptr);

// Writes to a path that must not exist yet (source files are never replaced).
bool save_part(const std::string& path, const Part& part, std::string* error = nullptr);
bool load_part(const std::string& path, Part* out, std::string* error = nullptr);

} // namespace photon::sketch
