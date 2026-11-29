#pragma once
// .carbon: native JSON for an exact Carbon document (schema
// 2photon.carbon/v1, millimetres and degrees). It stores the timeline, the
// parameters and imported BREP text; it stores no mesh. Loading validates
// the whole file and refuses anything it cannot account for.
#include "document.hpp"

#include "../alu/jsonio.hpp"

#include <string>

namespace photon::cad {

constexpr const char* kDocumentSchema = "2photon.carbon/v1";

alu::JValue document_to_json(const Document& doc);
bool document_from_json(const alu::JValue& value, Document* out, std::string* error = nullptr);

// One feature as JSON (also the basis of the evaluator's change detection).
alu::JValue feature_to_json(const Feature& f);
bool feature_from_json(const alu::JValue& value, Feature* out, std::string* error = nullptr);

// Save writes beside the target and renames over it; `replace` false refuses
// an existing path (Save As never overwrites).
bool save_document(const std::string& path, const Document& doc, bool replace,
                   std::string* error = nullptr);
bool load_document(const std::string& path, Document* out, std::string* error = nullptr);

} // namespace photon::cad
