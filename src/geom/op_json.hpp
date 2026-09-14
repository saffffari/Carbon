#pragma once
#include "../alu/jsonio.hpp"
#include "ops.hpp"
namespace photon::geom {
// Strict, bounded typed-operation interchange. All spatial values require units.
bool parse_operation(const alu::JValue &json, GeometryOp *op, std::string *error);
} // namespace photon::geom
