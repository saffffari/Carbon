#pragma once
// Compatibility bridge: legacy .aluframe remains authoritative and unchanged;
// this adapter creates a new supplier-neutral document when the user chooses
// to migrate it.  No reverse conversion is claimed because richer Rechner
// records cannot be represented by 2photon.aluframe/v1.

#include "document.hpp"

#include "alu/catalog.hpp"
#include "alu/doc.hpp"

namespace photon::rechner {

AssemblyDocument from_aluframe(const alu::AluDoc& legacy,
                               const alu::AluCatalog& catalog);

bool import_aluframe(const std::string& path, const alu::AluCatalog& catalog,
                     AssemblyDocument* out, std::string* err = nullptr);

} // namespace photon::rechner
