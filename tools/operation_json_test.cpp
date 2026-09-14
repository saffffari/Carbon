#include "geom/op_json.hpp"
#include "primitives.hpp"
#include <iostream>
int main() {
    using namespace photon;
    int checks = 0, failures = 0;
    std::string error;
    geom::GeometryOp op;
    auto check = [&](bool good, const char *text) {
        ++checks;
        if (!good) {
            ++failures;
            std::cerr << text << '\n';
        }
    };
    auto parse = [&](const char *text) {
        alu::JValue j;
        return alu::json_parse(text, &j, &error) && geom::parse_operation(j, &op, &error);
    };
    check(parse(R"({"type":"offset_face","units":"in","face":0,"distance":0.5})"), "parse inches");
    check(std::get<geom::OffsetFace>(op).distance == 12.7, "explicit conversion");
    check(!parse(R"({"type":"offset_face","face":0,"distance":1})"), "units required");
    check(!parse(R"({"type":"offset_face","units":"mm","face":-1,"distance":1})"),
          "negative id rejected");
    check(!parse(R"({"type":"offset_face","units":"mm","face":0,"distance":1,"mispelled":2})"),
          "unknown field rejected");
    check(!parse(R"({"type":"delete","units":"mm","bodies":[0,0]})"), "duplicate ids");
    check(
        !parse(
            R"({"type":"linear_pattern","units":"mm","bodies":[0],"step":[1,0,0],"count":100000})"),
        "bounded pattern");
    check(
        parse(
            R"({"type":"extrude","units":"mm","origin":[0,0,0],"normal":[0,0,1],"x_axis":[1,0,0],"loops":[[[0,0],[10,0],[10,10],[0,10]]],"distance":5,"mode":"add"})"),
        "extrude parse");
    auto result = geom::evaluate({}, op);
    check(result.ok() && result.mesh.solid_count == 1, "typed geometry execution");
    check(
        !parse(
            R"({"type":"hole","units":"mm","origin":[0,0,0],"normal":[0,0,0],"diameter":5,"targets":[0]})"),
        "zero normal");
    std::cout << "operation_json_test: " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
