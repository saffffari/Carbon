#include "rechner/document.hpp"
#include <cstdio>
#include <limits>

using namespace photon;
using namespace photon::rechner;
static int checks=0, failures=0;
#define CHECK(cond, message) do { ++checks; if (!(cond)) { ++failures; std::fprintf(stderr,"FAIL: %s\n",message); } } while(0)
static alu::JValue* field(alu::JValue& v, const char* key) {
    for (std::size_t i=0;i<v.keys.size();++i) if(v.keys[i]==key) return &v.array[i];
    return nullptr;
}
int main() {
    AssemblyDocument source;
    source.name="Native workshop authoring";
    ComponentDefinition part; part.key="part"; part.name="Part"; part.purchasable=false;
    PortDefinition port; port.key="pin"; port.kind=PortKind::Electrical;
    port.local_pose.origin={.123456789012345,2,3}; part.ports={port};
    ElectricalPin pin; pin.pin=pin.port_key="pin"; pin.max_voltage=3.3; part.pins={pin};
    source.definitions={part}; ComponentInstance instance; instance.id=source.take_id(); instance.definition_key="part";
    source.instances={instance}; source.source_uri="source-preserved";
    auto value=source.to_json(); AssemblyDocument target; std::string error;
    CHECK(AssemblyDocument::from_json(value,&target,&error),"native structured document roundtrip");
    CHECK(alu::json_write(source.to_json())==alu::json_write(target.to_json()),"all metadata and double coordinates exact");
    auto bad=value; *field(bad,"units")=alu::JValue::of("inch");
    CHECK(!AssemblyDocument::from_json(bad,&target,&error)&&target.source_uri==source.source_uri,"unsupported units atomic reject");
    bad=value; bad.set("name",alu::JValue::of("duplicate"));
    CHECK(!AssemblyDocument::from_json(bad,&target,&error),"duplicate keys rejected");
    bad=value; field(bad,"instances")->array[0].array.push_back(alu::JValue::of(0.0));
    CHECK(!AssemblyDocument::from_json(bad,&target,&error),"malformed object rejected");
    bad=value; *field(field(bad,"definitions")->array[0],"mass_kg")=alu::JValue::of(std::numeric_limits<double>::quiet_NaN());
    CHECK(!AssemblyDocument::from_json(bad,&target,&error),"direct API cannot supply NaN");
    bad=value; *field(field(bad,"definitions")->array[0],"mass_kg")=alu::JValue::of("not a number");
    CHECK(!AssemblyDocument::from_json(bad,&target,&error),"malformed numeric scalar cannot silently become zero");
    bad=value; *field(field(bad,"instances")->array[0],"definition_key")=alu::JValue::of("missing");
    CHECK(!AssemblyDocument::from_json(bad,&target,&error),"structural reference error rejected");
    CHECK(!AssemblyDocument::from_json(value,nullptr,&error),"null output rejected");
    std::printf("rechner_json_test: %d checks, %d failures\n",checks,failures);
    return failures?1:0;
}
