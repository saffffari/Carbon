#include "rechner/electronics.hpp"
#include <algorithm>
#include <cstdio>
using namespace photon::rechner;
static int checks=0,failures=0;
#define CHECK(x,m) do{++checks;if(!(x)){++failures;std::fprintf(stderr,"FAIL: %s\n",m);}}while(0)
int main(){
 auto teensy=make_teensy41_definition("owned-community.step");
 CHECK(teensy.ports.size()==48,"Teensy exposes all 48 through-hole header positions");
 CHECK(teensy.pins.size()==48,"every header position has electrical metadata");
 CHECK(teensy.supplier_part.verified,"official electrical source is verified");
 CHECK(!teensy.geometry.exact_cad,"community geometry is not mislabeled official exact CAD");
 CHECK(teensy.materials.default_preset=="ANODIZED","Teensy selects a Carbon house material");
 auto catalog=make_useful_electronics_catalog();CHECK(catalog.size()>=10,"useful bench catalog includes extra modeled components");
 auto generic=std::find_if(catalog.begin(),catalog.end(),[](auto&d){return d.key=="generic:74hct245-dip20";});CHECK(generic!=catalog.end()&&generic->pins.size()==20&&generic->materials.default_preset=="ANODIZED","74HCT245 proxy has pins and a house material");
 GeometryLoadRequest proxy_request;proxy_request.geometry=generic->geometry;auto proxy=load_builtin_electronics_geometry(proxy_request);CHECK(proxy.ready&&proxy.mesh.solid_count==1,"extra component proxy URI materializes to real geometry");
 auto p4=std::find_if(teensy.pins.begin(),teensy.pins.end(),[](auto&p){return p.pin=="4";});
 CHECK(p4!=teensy.pins.end()&&!p4->five_volt_tolerant&&p4->logic_voltage==3.3,"GPIO 4 records 3.3V-only logic");
 auto p18=std::find_if(teensy.pins.begin(),teensy.pins.end(),[](auto&p){return p.pin=="18";});
 CHECK(p18!=teensy.pins.end()&&std::find(p18->capabilities.begin(),p18->capabilities.end(),"i2c-sda")!=p18->capabilities.end(),"pin capabilities drive design checks");
 AssemblyDocument doc;doc.definitions.push_back(teensy);doc.definitions.push_back(make_perfboard_definition("owned:perfboard-80x36-half","Split 3.5 inch perfboard",{80,36,2.54,1.6,"Measured project inventory: 80x36 drill pattern"}));
 doc.instances.push_back({1,teensy.key,0,0,{},"TEENSY"});doc.instances.push_back({2,"owned:perfboard-80x36-half",0,0,{},"PERFBOARD"});
 GridPlacementRequest q;q.component=1;q.board=2;q.component_anchor_port="GND-A";q.board_column=30;q.board_row=6;
 auto fit=snap_to_perfboard(doc,q);CHECK(fit.success,"Teensy snaps to the owned perfboard grid");CHECK(fit.occupied_holes.size()==48,"snap reserves every occupied header hole");
 q.board_column=79;auto clipped=snap_to_perfboard(doc,q);CHECK(!clipped.success,"off-board placement is rejected");
 std::printf("rechner electronics: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
