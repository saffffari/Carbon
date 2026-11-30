#include "trace.hpp"
#include "app.hpp"
#include "geom/op_json.hpp"
#include "geom/validate.hpp"
#include "materials.hpp"
#include <GLFW/glfw3.h>
#include <imgui_impl_glfw.h>
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace photon {
namespace {
using J = alu::JValue;
J vec(glm::dvec3 v) { J a=J::make_array(); a.push(J::of(v.x)); a.push(J::of(v.y)); a.push(J::of(v.z)); return a; }
J list(const std::vector<uint32_t>& ids) { J a=J::make_array(); for(auto id:ids) a.push(J::of(double(id))); return a; }
double num(const J& p, const char* key, double fallback=0) {
    const auto* value=p.get(key);
    if(!value) return fallback;
    if(value->kind!=J::Kind::Number || !std::isfinite(value->number)) throw std::runtime_error(std::string(key)+" must be finite");
    return value->number;
}
uint32_t uint(const J& p,const char* key,uint32_t fallback=0) {
    auto n=num(p,key,fallback);
    if(n<0 || n>0xfffffffeu || std::floor(n)!=n) throw std::runtime_error(std::string(key)+" must be an unsigned integer");
    return uint32_t(n);
}
bool boolean(const J& p,const char* key,bool fallback=false) {
    const auto* v=p.get(key); if(!v) return fallback;
    if(v->kind!=J::Kind::Bool) throw std::runtime_error(std::string(key)+" must be boolean");
    return v->boolean;
}
glm::dvec3 vector(const J& j) {
    if(!j.is_array() || j.array.size()!=3) throw std::runtime_error("Expected three finite coordinates");
    glm::dvec3 out;
    for(int k=0;k<3;++k) {
        if(j.array[k].kind!=J::Kind::Number || !std::isfinite(j.array[k].number)) throw std::runtime_error("Expected finite coordinates");
        out[k]=j.array[k].number;
    }
    return out;
}
std::vector<uint32_t> ids(const J& p,const char* key) {
    const auto* values=p.get(key);
    if(!values || !values->is_array() || values->array.size()>10000) throw std::runtime_error("Expected bounded entity ID list");
    std::vector<uint32_t> result; std::set<uint32_t> seen;
    for(const auto& item:values->array) {
        if(item.kind!=J::Kind::Number || !std::isfinite(item.number) || item.number<0 || item.number>0xfffffffeu || std::floor(item.number)!=item.number)
            throw std::runtime_error("Invalid entity ID");
        auto id=uint32_t(item.number); if(!seen.insert(id).second) throw std::runtime_error("Duplicate entity ID");
        result.push_back(id);
    }
    return result;
}
EditMode kind(const std::string& name) {
    if(name=="body")return EditMode::Object;
    if(name=="face")return EditMode::Face;
    if(name=="edge")return EditMode::Edge;
    if(name=="point")return EditMode::Point;
    throw std::runtime_error("Entity kind must be body, face, edge, or point");
}
const char* kind_name(EditMode m) { return m==EditMode::Object?"body":m==EditMode::Face?"face":m==EditMode::Edge?"edge":"point"; }
// GLFW key for a carbon_input key name: one printable character ("w", "5",
// "."), or a named key. Returns -1 for anything else.
int key_code(const std::string& name) {
    if(name.size()==1) {
        const unsigned char c=(unsigned char)name[0];
        if(c>='a'&&c<='z') return GLFW_KEY_A+(c-'a');
        if(c>='A'&&c<='Z') return GLFW_KEY_A+(c-'A');
        if(c>='0'&&c<='9') return GLFW_KEY_0+(c-'0');
        switch(c){case ' ':return GLFW_KEY_SPACE;case '.':return GLFW_KEY_PERIOD;case ',':return GLFW_KEY_COMMA;
            case '-':return GLFW_KEY_MINUS;case '=':return GLFW_KEY_EQUAL;case '/':return GLFW_KEY_SLASH;
            case ';':return GLFW_KEY_SEMICOLON;case '\'':return GLFW_KEY_APOSTROPHE;case '[':return GLFW_KEY_LEFT_BRACKET;
            case ']':return GLFW_KEY_RIGHT_BRACKET;case '`':return GLFW_KEY_GRAVE_ACCENT;default:return -1;}
    }
    static const std::map<std::string,int> named={
        {"enter",GLFW_KEY_ENTER},{"return",GLFW_KEY_ENTER},{"escape",GLFW_KEY_ESCAPE},{"esc",GLFW_KEY_ESCAPE},
        {"tab",GLFW_KEY_TAB},{"backspace",GLFW_KEY_BACKSPACE},{"delete",GLFW_KEY_DELETE},{"del",GLFW_KEY_DELETE},
        {"space",GLFW_KEY_SPACE},{"left",GLFW_KEY_LEFT},{"right",GLFW_KEY_RIGHT},{"up",GLFW_KEY_UP},{"down",GLFW_KEY_DOWN},
        {"home",GLFW_KEY_HOME},{"end",GLFW_KEY_END},{"pageup",GLFW_KEY_PAGE_UP},{"pagedown",GLFW_KEY_PAGE_DOWN},
        {"shift",GLFW_KEY_LEFT_SHIFT},{"ctrl",GLFW_KEY_LEFT_CONTROL},{"control",GLFW_KEY_LEFT_CONTROL},{"alt",GLFW_KEY_LEFT_ALT},
        {"f1",GLFW_KEY_F1},{"f2",GLFW_KEY_F2},{"f3",GLFW_KEY_F3},{"f4",GLFW_KEY_F4},{"f5",GLFW_KEY_F5},{"f6",GLFW_KEY_F6},
        {"f7",GLFW_KEY_F7},{"f8",GLFW_KEY_F8},{"f9",GLFW_KEY_F9},{"f10",GLFW_KEY_F10},{"f11",GLFW_KEY_F11},{"f12",GLFW_KEY_F12}};
    std::string lower; for(char c:name) lower.push_back((char)std::tolower((unsigned char)c));
    const auto it=named.find(lower); return it==named.end()?-1:it->second;
}
double unit(const J& p) {
    const auto u=p.str("units");
    if(u=="mm")return 1; if(u=="in")return 25.4; if(u=="m")return 1000;
    throw std::runtime_error("Explicit units required: mm, in, m");
}
void parameters(const std::string& method, const J& p) {
    static const std::map<std::string,std::set<std::string>> allowed = {
        {"carbon_status",{}}, {"carbon_entities",{"kind","offset","limit"}},
        {"carbon_ui",{"visible","shortcuts","material_drawer","workshop","drawings","nurbs","gizmo_space"}},
        {"carbon_select",{"kind","ids","expected_revision"}},
        {"carbon_view",{"preset","display","frame","ortho","grid","layout","snap"}},
        {"carbon_environment",{"rotation","strength","saturation","fill","backdrop","floor_size","dome_height","floor_level","ground","denoise","hdri"}},
        {"carbon_open",{"path","expected_revision"}}, {"carbon_save_copy",{"path","expected_revision"}},
        {"carbon_primitive",{"kind","dimensions","units","expected_revision"}},
        {"carbon_geometry",{"operation","preview","expected_revision"}},
        {"carbon_command",{"name","number","enter","expected_revision"}}, {"carbon_cancel",{}},
        {"carbon_undo",{"expected_revision"}}, {"carbon_redo",{"expected_revision"}},
        {"carbon_screenshot",{}}, {"carbon_measure",{"points","units"}},
        {"carbon_input",{"action","x","y","button","down","key","mods","text","dy","world","paths"}},
        {"carbon_drawing",{"action","output_directory","title","client","studio","revision_label","stamp_path","notes","png","expected_revision"}},
        {"carbon_nurbs",{"action","path","width","height","units","index","position","weight","new_surface","offset","limit","expected_revision"}},
        {"carbon_material",{"ids","preset","expected_revision"}},
        {"carbon_workshop",{"action","path","expected_revision","expected_record_revision","document","instance","enabled","source_solid"}}, {"carbon_catalog",{"query","offset","limit"}},
        {"carbon_part",{"action","plane","face","offset","units","row","feature","relation","value","distance","through","mode","path","name","expected_revision"}},
        {"carbon_tree",{"action","instance","holder","kind","origin","axis","value","lower","upper","add","open","visible","stack","expected_revision"}},
        {"carbon_cad",{"action","line"}}
    };
    const auto found=allowed.find(method);
    if(found==allowed.end())throw std::runtime_error("Unknown Carbon tool");
    static const std::set<std::string> strings={"kind","display","frame","path","units","name","number","action","query","output_directory","title","client","studio","revision_label","stamp_path","notes","key","text","plane","row","mode","stack","line"};
    for(size_t i=0;i<p.keys.size();++i){
        const auto& key=p.keys[i];const auto& value=p.array[i];
        if(!found->second.count(key))throw std::runtime_error("Unknown parameter: "+key);
        if(strings.count(key)||(key=="preset"&&method=="carbon_view")){
            if(value.kind!=J::Kind::String||value.string.size()>4096||value.string.find('\0')!=std::string::npos)
                throw std::runtime_error(key+" must be a bounded string without NUL characters");
        }
    }
}
}

alu::JValue App::agent_request(const J& request) {
    auto result=J::make_object();
    auto fail=[&](const char* code,const std::string& message) {
        auto error=J::make_object(); error.set("ok",J::of(false)); error.set("code",J::of(code));
        error.set("message",J::of(message)); error.set("revision",J::of(double(geometry_rev_)));
        error.set("workshop_record_revision",J::of(double(workshop_.record_revision()))); return error;
    };
    try {
        const auto method=request.str("method");
        const std::string trace_name="agent "+method;
        Trace t_req(trace_name.c_str(),2.0);
        const auto* params=request.get("params");
        J empty=J::make_object(); const J& p=params?*params:empty;
        if(!p.is_object()) return fail("invalid_params","Parameters must be an object");
        std::set<std::string> fields;
        for(const auto& key:p.keys) if(!fields.insert(key).second) return fail("invalid_params","Duplicate parameter");
        parameters(method,p);
        auto check_revision=[&]() {
            const auto* revision=p.get("expected_revision");
            if(!revision || revision->kind!=J::Kind::Number || revision->number!=double(geometry_rev_))
                throw std::runtime_error("Stale or missing expected_revision; inspect carbon_status again");
        };
        auto idle=[&]() {
            if(transform_active() || pending_step_.active() || dialog_active_)
                throw std::runtime_error("Finish or cancel the active command/import/dialog first");
        };
        auto check_body=[&](uint32_t id) {
            if(id>=emesh_.solid_count || emesh_.solid_verts(id).empty()) throw std::runtime_error("Body ID does not exist");
            if(id<solid_locked_.size() && solid_locked_[id]) throw std::runtime_error("Body is locked");
            if(id<solid_hidden_.size() && solid_hidden_[id]) throw std::runtime_error("Body is hidden");
        };
        if(method=="carbon_cad") {
            // The exact timeline: its features, bodies, parameters and this
            // frame's click targets; "run" types one command-line entry.
            const auto action=p.str("action","status");
            if(action=="run") {
                const bool ok=run_command(p.str("line"));
                result=cad_status_json(); result.set("ran",J::of(ok));
            } else if(action=="status") {
                result=cad_status_json();
            } else throw std::runtime_error("carbon_cad action is status or run");
        } else if(method=="carbon_status") {
            result.set("file",J::of(current_path_)); result.set("units",J::of("mm"));
            result.set("display_units",J::of(unit_label())); result.set("geometry",J::of("evaluated mesh; exact B-rep edit/export unavailable"));
            const size_t live_bodies=ui_stats_revision_==geometry_rev_ ? ui_solid_cache_.size() : std::set<uint32_t>(emesh_.tri_solid.begin(),emesh_.tri_solid.end()).size();
            result.set("bodies",J::of(double(live_bodies)));result.set("body_id_capacity",J::of(double(emesh_.solid_count)));
            result.set("faces",J::of(double(emesh_.faces.size())));
            result.set("fps_ema",J::of(double(fps_ema_)));auto extent=J::make_array();extent.push(J::of(double(width_)));extent.push(J::of(double(height_)));
            result.set("window_logical_pixels",std::move(extent));result.set("workshop_record_revision",J::of(double(workshop_.record_revision())));
            result.set("edges",J::of(double(emesh_.edges.size()))); result.set("triangles",J::of(double(emesh_.tris.size())));
            result.set("bounds_min",vec(emesh_.bmin)); result.set("bounds_max",vec(emesh_.bmax));
            result.set("dirty",J::of(dirty_)); result.set("busy",J::of(transform_active()||pending_step_.active()||dialog_active_));
            result.set("import_pending",J::of(pending_step_.active())); result.set("hint",J::of(hint_));
            result.set("selection_kind",J::of(kind_name(sel_kind_))); result.set("selection",list(sel_));
            result.set("display",J::of(display_mode_name(display_))); result.set("rt_available",J::of(rt_ok_));
            result.set("undo_depth",J::of(double(undo_stack_.size()))); result.set("redo_depth",J::of(double(redo_stack_.size())));
            result.set("last_screenshot",J::of(last_screenshot_path_));
            {
                auto frame=J::make_object();
                frame.set("active_profile",J::of(alu_.active_profile));
                frame.set("rails",J::of(double(alu_.rails.size())));
                frame.set("connectors",J::of(double(alu_.connectors.size())));
                frame.set("mounts",J::of(double(alu_.mounts.size())));
                frame.set("open_joints",J::of(double(alu_open_joints().size())));
                auto rails=J::make_array();
                for(const auto& r:alu_.rails){
                    auto o=J::make_object(); o.set("id",J::of(double(r.id))); o.set("profile",J::of(r.profile));
                    o.set("length_mm",J::of(r.length_mm)); o.set("origin",vec(r.place.origin)); o.set("axis",vec(r.place.axis));
                    o.set("function",J::of(r.function));
                    uint32_t solid=0xffffffffu; for(const auto& [aid,sid]:alu_solids_) if(aid==r.id){solid=sid;break;}
                    o.set("body",J::of(double(solid)));
                    rails.push(o);
                }
                frame.set("rail_records",rails);
                result.set("frame",frame);
            }
            auto capabilities=J::make_object();
            capabilities.set("transport",J::of("same-user Unix socket; four-byte big-endian length + UTF-8 JSON"));
            capabilities.set("maximum_frame_bytes",J::of(double(AgentBridge::max_frame_bytes)));
            capabilities.set("geometry_preview",J::of("validation report only; does not display a ghost mesh"));
            capabilities.set("synchronous_geometry",J::of(true));
            capabilities.set("cancel_inflight_geometry",J::of(false));
            capabilities.set("exact_edit_export",J::of(false));
            capabilities.set("native_nurbs",J::of("one active double-precision untrimmed rational patch; native .carbon-surface; derived open display mesh"));
            capabilities.set("manual_command_input",J::of("begin by name; finite numeric string; enter; cancel; viewport picking remains manual"));
            capabilities.set("workshop_revision",J::of("mutations require geometry and Workshop record revisions; structured replacement validates atomically with one record undo; geometry materializes explicitly"));
            auto operations=J::make_array();
            for(const char* operation:{"transform","delete","offset_face","chamfer","boolean","hole","pocket","extrude","split","mirror","linear_pattern","circular_pattern"})operations.push(J::of(operation));
            capabilities.set("typed_operations",std::move(operations));
            capabilities.set("sketch_features",J::of("lines, circles and slots with solved relations; a flat list of sketch+extrude features replayed from the seed; arcs and tangency are not solved; replay is synchronous"));
            {
                auto part=J::make_object();
                part.set("sketch_open",J::of(sketch_active_));
                part.set("features",J::of(double(part_.features.size())));
                part.set("detached",J::of(part_detached_));
                part.set("path",J::of(part_path_));
                result.set("part",std::move(part));
            }
            result.set("capabilities",std::move(capabilities));
            auto materials=J::make_array();
            for(int i=0;i<kMaterialCount;++i){auto row=J::make_object();row.set("id",J::of(double(i)));row.set("name",J::of(kMaterials[i].name));materials.push(std::move(row));}
            for(size_t i=0;i<emesh_.imported_materials.size();++i){const auto& m=emesh_.imported_materials[i];auto row=J::make_object();row.set("id",J::of(double(kMaterialCount+i)));row.set("name",J::of(m.name));row.set("imported",J::of(true));row.set("albedo_linear",vec(m.albedo));row.set("roughness",J::of(double(m.roughness)));row.set("metallic",J::of(double(m.metallic)));row.set("texture",J::of(m.texture));row.set("texture_flattened",J::of(m.texture_state==ImportedTexture::Flattened));materials.push(std::move(row));}
            result.set("materials",std::move(materials));
            auto commands=J::make_array();
            for(const auto& entry:shortcuts_.entries()) {
                auto row=J::make_object(); row.set("name",J::of(entry.id)); row.set("label",J::of(entry.name));
                row.set("shortcut",J::of(Shortcuts::label(entry.binding))); commands.push(std::move(row));
            }
            result.set("commands",std::move(commands));
        } else if(method=="carbon_entities") {
            auto k=kind(p.str("kind","body"));
            auto offset=uint(p,"offset"), limit=std::clamp(uint(p,"limit",100),1u,500u);
            size_t count=k==EditMode::Object?emesh_.solid_count:k==EditMode::Face?emesh_.faces.size():k==EditMode::Edge?emesh_.edges.size():emesh_.pos.size();
            auto rows=J::make_array();
            for(size_t i=offset;i<count && i<size_t(offset)+limit;++i) {
                auto row=J::make_object(); row.set("id",J::of(double(i)));
                if(k==EditMode::Point)row.set("position",vec(emesh_.pos[i]));
                else if(k==EditMode::Edge) {
                    const auto& edge=emesh_.edges[i]; row.set("start",vec(emesh_.pos[edge.v0])); row.set("end",vec(emesh_.pos[edge.v1]));
                    row.set("length_mm",J::of(glm::length(glm::dvec3(emesh_.pos[edge.v1])-glm::dvec3(emesh_.pos[edge.v0]))));
                    row.set("feature",J::of(edge.feature));
                } else if(k==EditMode::Face) {
                    const auto& face=emesh_.faces[i]; row.set("body",J::of(double(face.solid)));
                    row.set("center",vec(face.center)); row.set("normal",vec(face.normal)); row.set("planar",J::of(face.planar));
                    row.set("triangle_count",J::of(double(face.tris.size())));
                } else {
                    auto vertices=emesh_.solid_verts(uint32_t(i)); glm::dvec3 lo(std::numeric_limits<double>::max()), hi(-std::numeric_limits<double>::max());
                    for(auto v:vertices) {lo=glm::min(lo,glm::dvec3(emesh_.pos[v]));hi=glm::max(hi,glm::dvec3(emesh_.pos[v]));}
                    row.set("present",J::of(!vertices.empty()));
                    if(!vertices.empty()){row.set("bounds_min",vec(lo));row.set("bounds_max",vec(hi));}
                    row.set("hidden",J::of(i<solid_hidden_.size()&&solid_hidden_[i])); row.set("locked",J::of(i<solid_locked_.size()&&solid_locked_[i]));
                    row.set("frame_entity",J::of(double(alu_of_solid(uint32_t(i)))));
                }
                rows.push(std::move(row));
            }
            result.set("entities",std::move(rows)); result.set("total",J::of(double(count)));
            result.set("next_offset",J::of(double(std::min(count,size_t(offset)+limit))));
        } else if(method=="carbon_select") {
            check_revision();idle(); auto k=kind(p.str("kind","body"));auto selected=ids(p,"ids");
            for(auto id:selected) {
                if(k==EditMode::Object)check_body(id);
                else if(k==EditMode::Face){if(id>=emesh_.faces.size())throw std::runtime_error("Missing face");check_body(emesh_.faces[id].solid);}
                else if(k==EditMode::Edge){if(id>=emesh_.edges.size())throw std::runtime_error("Missing edge");const auto& e=emesh_.edges[id];check_body(emesh_.tri_solid[e.t0]);}
                else if(id>=emesh_.pos.size())throw std::runtime_error("Missing point");
            }
            sel_=std::move(selected);sel_kind_=edit_mode_=k;hover_=-1;++selection_epoch_;
        } else if(method=="carbon_view") {
            const auto preset=p.str("preset");
            const std::vector<std::string> names={"front","back","right","left","top","bottom","iso"};
            auto preset_it=std::find(names.begin(),names.end(),preset);
            if(!preset.empty()&&preset_it==names.end())throw std::runtime_error("Unknown view preset");
            const auto display=p.str("display");
            const std::vector<std::string> modes={"wireframe","ghosted","shaded","rendered"};
            auto display_it=std::find(modes.begin(),modes.end(),display);
            if(!display.empty()&&display_it==modes.end())throw std::runtime_error("Unknown display mode");
            const bool ortho=boolean(p,"ortho"),grid=boolean(p,"grid"),snap=boolean(p,"snap",snap_on_);
            const auto layout=uint(p,"layout",1);
            if(layout!=1&&layout!=2&&layout!=4)throw std::runtime_error("Layout must be 1, 2, or 4");
            const auto frame=p.str("frame");
            if(!frame.empty()&&frame!="all"&&frame!="selection")throw std::runtime_error("Frame must be all or selection");
            // Only publish after every proposed field has passed validation.
            if(!preset.empty()){camera_.set_view_preset(ViewPreset(preset_it-names.begin()));camera_.snap();}
            if(!display.empty())display_=DisplayMode(display_it-modes.begin());
            if(p.get("ortho"))camera_.set_ortho(ortho);
            if(p.get("grid"))show_grid_=grid;
            if(p.get("snap"))snap_on_=snap; // VIEW > SNAP
            result.set("snap",J::of(snap_on_));
            if(p.get("layout"))set_view_layout(int(layout));
            if(frame=="all")refit();else if(frame=="selection")refit_selection();
        } else if(method=="carbon_ui") {
            const bool visible=boolean(p,"visible",show_ui_);
            const bool shortcuts=boolean(p,"shortcuts",ui_.shortcuts_open()),drawer=boolean(p,"material_drawer",environment_open_),
                workshop=boolean(p,"workshop",workshop_.visible),drawings=boolean(p,"drawings",drawing_export_.visible),nurbs=boolean(p,"nurbs",nurbs_open_);
            const auto* space=p.get("gizmo_space");int mode=gizmo_space_;
            if(space){
                if(space->kind!=J::Kind::String)throw std::runtime_error("gizmo_space must be face, world, or object");
                const std::vector<std::string> spaces={"face","world","object"};auto found=std::find(spaces.begin(),spaces.end(),space->string);
                if(found==spaces.end())throw std::runtime_error("gizmo_space must be face, world, or object");
                idle();mode=int(found-spaces.begin());
            }
            if(shortcuts!=ui_.shortcuts_open())ui_.toggle_shortcuts();
            show_ui_=visible;environment_open_=drawer;workshop_.visible=workshop;drawing_export_.visible=drawings;nurbs_open_=nurbs;gizmo_space_=mode;
            result.set("visible",J::of(show_ui_));
            result.set("shortcuts",J::of(ui_.shortcuts_open()));result.set("material_drawer",J::of(environment_open_));
            result.set("workshop",J::of(workshop_.visible));result.set("drawings",J::of(drawing_export_.visible));result.set("nurbs",J::of(nurbs_open_));
            result.set("gizmo_space",J::of(mode==0?"face":mode==1?"world":"object"));
        } else if(method=="carbon_environment") {
            // Validate the complete proposed state before applying any value.
            auto bounded=[&](const char* key,float current,float low,float high){double value=num(p,key,current);if(value<low||value>high)throw std::runtime_error(std::string(key)+" out of range");return float(value);};
            const float rotation=bounded("rotation",env_rot_deg_,0,360), strength=bounded("strength",env_gain_,0,3), saturation=bounded("saturation",env_sat_,0,2), fill=bounded("fill",env_ambient_,0,.35f), backdrop=bounded("backdrop",env_backdrop_,0,2), floor=bounded("floor_size",env_ground_scale_,.1f,10), height=bounded("dome_height",env_ground_z_scale_,.25f,4), level=bounded("floor_level",env_ground_z_offset_,-10,10);
            const bool ground=boolean(p,"ground",env_ground_),denoise=boolean(p,"denoise",render_denoise_);
            int hdri=hdri_.active(); if(p.get("hdri")){hdri=int(uint(p,"hdri"));if(hdri>=int(hdri_.entries().size()))throw std::runtime_error("Unknown HDRI index");}
            env_rot_deg_=rotation;env_gain_=strength;env_sat_=saturation;env_ambient_=fill;env_backdrop_=backdrop;env_ground_scale_=floor;env_ground_z_scale_=height;env_ground_z_offset_=level;env_ground_=ground;render_denoise_=denoise;if(hdri>=0)hdri_.set_active(hdri);
            auto entries=J::make_array();for(size_t i=0;i<hdri_.entries().size();++i){auto row=J::make_object();row.set("id",J::of(double(i)));row.set("name",J::of(hdri_.entries()[i].name));entries.push(std::move(row));}result.set("hdris",std::move(entries));
        } else if(method=="carbon_open") {
            check_revision();idle();auto path=p.str("path");if(!std::filesystem::path(path).is_absolute()||!std::filesystem::is_regular_file(path))throw std::runtime_error("Absolute source file path required");
            if(dirty_)throw std::runtime_error("Save the current document before replacing it");
            auto previous=geometry_rev_;load_file(path);
            if(!pending_step_.active()&&geometry_rev_==previous)throw std::runtime_error("Import did not publish geometry: "+hint_);
            result.set("pending",J::of(pending_step_.active()));
        } else if(method=="carbon_save_copy") {
            check_revision();idle();auto path=p.str("path");auto ext=std::filesystem::path(path).extension().string();
            if(!std::filesystem::path(path).is_absolute()||std::filesystem::symlink_status(path).type()!=std::filesystem::file_type::not_found)throw std::runtime_error("Choose a new absolute output path without an existing file or symlink");
            // "<name>-blender" with no extension is the rendering hand-off
            // package (BLENDER.md), written as a new directory.
            if(ext.empty()&&std::filesystem::path(path).filename().string().ends_with("-blender")){
                if(!export_blender_package(path))throw std::runtime_error(hint_);
                result.set("path",J::of(path));result.set("package",J::of("2photon.carbon-blender/v1"));
                result.set("ok",J::of(true));result.set("revision",J::of(double(geometry_rev_)));return result;
            }
            if(ext!=".stl"&&ext!=".ply"&&ext!=".aluframe"&&ext!=".obj"&&ext!=".off"&&ext!=".glb"&&ext!=".3mf"&&ext!=".carbon-part")throw std::runtime_error("Supported output extensions: .stl .ply .aluframe .obj .off .glb .3mf .carbon-part");
            // The shared save implementation updates frame asset references and
            // dirty state. Save Copy must preserve the live source binding and
            // its document records, including relative source asset paths.
            auto prior_frame=alu_;auto prior_map=alu_solids_;
            const bool prior_dirty=dirty_,prior_quit=quit_after_save_;
            auto restore=[&](){alu_=std::move(prior_frame);alu_solids_=std::move(prior_map);dirty_=prior_dirty;quit_after_save_=prior_quit;};
            bool saved=false;quit_after_save_=false;
            try{saved=write_mesh_file(path,false);}catch(...){restore();throw;}
            restore();
            if(!saved)throw std::runtime_error("Save failed: "+hint_);
            result.set("path",J::of(path));result.set("document_remains_dirty",J::of(dirty_));
        } else if(method=="carbon_primitive") {
            check_revision();idle();double scale=unit(p);auto dimensions=p.get("dimensions");if(!dimensions)throw std::runtime_error("dimensions required");auto d=vector(*dimensions)*scale;
            if(glm::any(glm::lessThanEqual(d,glm::dvec3(0)))||glm::any(glm::greaterThan(d,glm::dvec3(1e7))))throw std::runtime_error("Dimensions must be positive and <=10000000 mm");
            const std::vector<std::string> names={"box","cylinder","sphere","cone","plane"};auto it=std::find(names.begin(),names.end(),p.str("kind"));if(it==names.end())throw std::runtime_error("Unknown primitive");
            add_primitive(int(it-names.begin()),float(d.x),float(d.y),float(d.z));
        } else if(method=="carbon_geometry") {
            check_revision();idle();const auto* input=p.get("operation");if(!input)throw std::runtime_error("operation required");
            geom::GeometryOp op;std::string error;if(!geom::parse_operation(*input,&op,&error))return fail("invalid_operation",error);
            // Parametric rail/component records must not silently diverge from
            // their meshes. Manual Frame commands are the authoritative edits.
            if(!alu_.empty())return fail("frame_document","Use rail/mount commands for a frame document; export a mesh copy for destructive solid edits");
            std::visit([&](const auto& value){
                using T=std::decay_t<decltype(value)>;
                if constexpr(requires{value.bodies;})for(auto id:value.bodies)check_body(id);
                if constexpr(requires{value.targets;})for(auto id:value.targets)check_body(id);
                if constexpr(std::is_same_v<T,geom::BooleanBodies>){for(auto id:value.lhs)check_body(id);for(auto id:value.rhs)check_body(id);}
                if constexpr(std::is_same_v<T,geom::OffsetFace>){if(value.face>=emesh_.faces.size())throw std::runtime_error("Missing face");check_body(emesh_.faces[value.face].solid);}
                if constexpr(std::is_same_v<T,geom::ChamferEdges>)for(auto id:value.edges){if(id>=emesh_.edges.size())throw std::runtime_error("Missing edge");check_body(emesh_.tri_solid[emesh_.edges[id].t0]);}
            },op);
            if(boolean(p,"preview")) {
                auto evaluated=geom::evaluate(emesh_,op);
                if(!evaluated.ok())return fail("geometry_validation_failed",geom::status_label(evaluated.status));
                result.set("validated",J::of(true));result.set("status",J::of(geom::status_label(evaluated.status)));
                result.set("evaluation_ms",J::of(evaluated.timing.total_ms));result.set("preview_kind",J::of("validation only; committed document unchanged"));
                if(evaluated.ok()){result.set("bounds_min",vec(evaluated.mesh.bmin));result.set("bounds_max",vec(evaluated.mesh.bmax));result.set("triangles",J::of(double(evaluated.mesh.tris.size())));}
            } else if(!commit_geom_op(op,"AGENT EDIT"))return fail("geometry_failed",hint_);
        } else if(method=="carbon_command") {
            check_revision();
            auto name=p.str("name");
            const std::vector<std::pair<std::string,Cmd>> commands={
                {"move",Cmd::Move},{"copy",Cmd::Copy},{"rotate",Cmd::Rotate},{"rotate3d",Cmd::Rotate3D},{"scale",Cmd::Scale},{"scale1d",Cmd::Scale1D},
                {"pushpull",Cmd::PushPull},{"hole",Cmd::Hole},{"pocket",Cmd::Inset},{"chamfer",Cmd::Chamfer},{"union",Cmd::Union},{"subtract",Cmd::Subtract},{"intersect",Cmd::Intersect},{"split",Cmd::Split},{"mirror",Cmd::Mirror},{"linear_pattern",Cmd::LinPattern},{"circular_pattern",Cmd::CircPattern},
                {"sketch",Cmd::SkPlane},{"line",Cmd::SkLine},{"rectangle",Cmd::SkRect},{"circle",Cmd::SkCircle},{"slot",Cmd::SkSlot},{"arc",Cmd::SkArc},{"offset",Cmd::SkOffset},{"trim",Cmd::SkTrim},{"spline",Cmd::SkSpline},{"polygon",Cmd::SkPolygon},{"skfillet",Cmd::SkFillet},{"project",Cmd::SkProject},{"extrude",Cmd::Extrude},{"rail",Cmd::FrRail},{"bracket",Cmd::FrBracket},{"mount",Cmd::FrMount},{"gap",Cmd::FrGap}};
            // Connector palette entries and the profile cycle are named too, so
            // a script can do what the sidebar buttons do.
            static const std::map<std::string,std::string> connectors={{"angle",std::string("angle-set")},{"cube",std::string("cube")},{"cap",std::string("cap")},{"foot",std::string("foot")}};
            const auto connector=connectors.find(name);
            auto command=std::find_if(commands.begin(),commands.end(),[&](const auto& x){return x.first==name;});
            if(!name.empty()&&command==commands.end()&&connector==connectors.end()&&name!="profile")throw std::runtime_error("Unknown manual command");
            const auto* value=p.get("number");
            if(value){
                if(value->string.empty()||value->string.size()>128)throw std::runtime_error("number must be a short numeric-entry string");
                char* tail=nullptr;errno=0;double typed=std::strtod(value->string.c_str(),&tail);
                while(tail&&*tail==' ')++tail;
                if(errno==ERANGE||!std::isfinite(typed)||std::abs(typed)>1e7||tail==value->string.c_str()||!tail||*tail)
                    throw std::runtime_error("number must contain one finite scalar with absolute value <=10000000");
            }
            const bool enter=boolean(p,"enter");
            if(name=="profile"){
                idle();
                if(alu_cat_state_==1&&!alu_cat_.profiles.empty()){
                    size_t at=0;for(size_t i=0;i<alu_cat_.profiles.size();++i)if(alu_cat_.profiles[i].key==alu_.active_profile)at=i;
                    alu_.active_profile=alu_cat_.profiles[(at+1)%alu_cat_.profiles.size()].key;
                }
            } else if(connector!=connectors.end()){
                if(!(is_frame_cmd(cmd_)&&cmd_stage_==0))idle();
                start_connector(connector->second);
            } else if(!name.empty()){idle();start_command(command->second);}
            if(value)numbuf_=value->string;
            if(enter){
                if(is_sketch_cmd(cmd_))sketch_enter();else if(is_geom_cmd(cmd_))geom_enter();else if(is_frame_cmd(cmd_))frame_enter();else if(cmd_!=Cmd::None){if(!numbuf_.empty())apply_numeric();else if(preview_active_)advance_command();}
                else if(sketch_idle())sketch_idle_enter();
            }
            result.set("hint",J::of(hint_));result.set("active",J::of(cmd_!=Cmd::None));
        } else if(method=="carbon_cancel") {
            cancel_step_load();if(transform_active())cancel_command(true);else{sel_.clear();hover_=-1;++selection_epoch_;}
        } else if(method=="carbon_undo" || method=="carbon_redo") {
            check_revision();idle();if(method=="carbon_undo"){if(undo_stack_.empty())throw std::runtime_error("Nothing to undo");undo();}else{if(redo_stack_.empty())throw std::runtime_error("Nothing to redo");redo();}
        } else if(method=="carbon_input") {
            // Scripted pointer/keyboard input through the SAME callbacks the
            // window system uses (ImGui's GLFW backend chains into App's
            // handlers), so a review script exercises the real pick, marquee,
            // command and numeric-entry paths. Coordinates are logical window
            // pixels, origin top-left. One event per request; the UI thread
            // services one request per frame, so sequencing is implicit.
            const auto action=p.str("action");
            const int mods=(int)num(p,"mods",0);
            // `world` [x,y,z] in scene units projects through the live camera
            // to the window pixel a person would have to point at.
            auto resolve=[&](double* x,double* y){
                if(const auto* w=p.get("world")){
                    const glm::dvec3 wp=vector(*w);
                    const glm::vec4 c=last_vp_*glm::vec4(glm::vec3(wp),1.0f);
                    if(c.w<=1e-6f)throw std::runtime_error("world point is behind the camera");
                    const glm::vec3 ndc=glm::vec3(c)/c.w;
                    *x=(ndc.x*0.5f+0.5f)*last_viewport_.x; *y=(0.5f-ndc.y*0.5f)*last_viewport_.y;
                    return true;
                }
                return false;
            };
            if(action=="drop") {
                // Files dropped where the pointer is (or at `world`): the same
                // path as a drop from the desktop (App::drop_files).
                double x=num(p,"x",agent_cursor_x_), y=num(p,"y",agent_cursor_y_);
                resolve(&x,&y);
                agent_cursor_=true; agent_cursor_x_=x; agent_cursor_y_=y;
                std::vector<std::string> files;
                if(const auto* a=p.get("paths"); a && a->is_array())
                    for(const auto& v:a->array) if(!v.string.empty()) files.push_back(v.string);
                if(files.empty()) throw std::runtime_error("drop needs paths");
                drop_files(files); // the status hint says what happened
            } else if(action=="move") {
                double x=num(p,"x"), y=num(p,"y");
                resolve(&x,&y);
                agent_cursor_=true; agent_cursor_x_=x; agent_cursor_y_=y;
                ImGui_ImplGlfw_CursorEnterCallback(window_,GLFW_TRUE);
                ImGui_ImplGlfw_CursorPosCallback(window_,x,y);
            } else if(action=="button") {
                const int button=(int)num(p,"button",0);
                if(button<0||button>7) throw std::runtime_error("button must be 0..7");
                double bx=num(p,"x"), by=num(p,"y");
                if(resolve(&bx,&by)||(p.get("x")&&p.get("y"))) {
                    agent_cursor_=true; agent_cursor_x_=bx; agent_cursor_y_=by;
                    ImGui_ImplGlfw_CursorEnterCallback(window_,GLFW_TRUE);
                    ImGui_ImplGlfw_CursorPosCallback(window_,agent_cursor_x_,agent_cursor_y_);
                }
                ImGui_ImplGlfw_MouseButtonCallback(window_,button,boolean(p,"down",true)?GLFW_PRESS:GLFW_RELEASE,mods);
            } else if(action=="key") {
                const int key=key_code(p.str("key"));
                if(key<0) throw std::runtime_error("Unknown key name");
                ImGui_ImplGlfw_KeyCallback(window_,key,glfwGetKeyScancode(key),boolean(p,"down",true)?GLFW_PRESS:GLFW_RELEASE,mods);
            } else if(action=="text") {
                const auto text=p.str("text");
                if(text.empty()||text.size()>256) throw std::runtime_error("text must be 1..256 bytes");
                for(unsigned char c:text) {
                    if(c<0x20||c>=0x7f) throw std::runtime_error("text must be printable ASCII");
                    ImGui_ImplGlfw_CharCallback(window_,c);
                }
            } else if(action=="scroll") {
                ImGui_ImplGlfw_ScrollCallback(window_,0.0,num(p,"dy",0));
            } else if(action=="release") {
                agent_cursor_=false; // hand the pointer back to the window system
            } else throw std::runtime_error("action must be move, button, key, text, scroll or release");
            double cx=0,cy=0; cursor_pos(&cx,&cy);
            auto cursor=J::make_array(); cursor.push(J::of(cx)); cursor.push(J::of(cy));
            result.set("cursor",cursor);
            result.set("ui_wants_mouse",J::of(ui_.wants_mouse()));
            result.set("ui_wants_keyboard",J::of(ui_.wants_keyboard()));
            result.set("command_active",J::of(transform_active()));
            result.set("hint",J::of(hint_));
        } else if(method=="carbon_screenshot") {
            screenshot_pending_=true;result.set("pending",J::of(true));result.set("previous_path",J::of(last_screenshot_path_));
        } else if(method=="carbon_drawing") {
            drawing_export_.poll();
            const auto action=p.str("action","status");
            if(action!="start")for(const auto& key:p.keys)if(key!="action")throw std::runtime_error("Only drawing start accepts export options");
            if(action=="show")drawing_export_.visible=true;
            else if(action=="cancel")drawing_export_.cancel();
            else if(action=="start"){
                check_revision();idle();
                DrawingExportOptions options;
                options.output_directory=p.str("output_directory");options.title=p.str("title");
                options.client=p.str("client");options.studio=p.str("studio");options.revision=p.str("revision_label");
                options.stamp_path=p.str("stamp_path");options.notes=p.str("notes");options.png=boolean(p,"png",true);
                if(!std::filesystem::path(options.output_directory).is_absolute())throw std::runtime_error("Absolute drawing output directory required");
                if(!options.stamp_path.empty()&&!std::filesystem::path(options.stamp_path).is_absolute())throw std::runtime_error("Absolute stamp image path required");
                std::string error;
                if(!drawing_export_.start(emesh_,options,&solid_hidden_,current_path_,ui_bom_detail_,&error))return fail("drawing_start_failed",error);
                result.set("accepted",J::of(true));
            }else if(action!="status")throw std::runtime_error("Drawing action must be show, start, status, or cancel");
            result.set("visible",J::of(drawing_export_.visible));result.set("busy",J::of(drawing_export_.busy()));
            result.set("succeeded",J::of(drawing_export_.succeeded()));result.set("status",J::of(drawing_export_.status()));
            result.set("output_directory",J::of(drawing_export_.output_path()));result.set("job_id",J::of(double(drawing_export_.job_id())));
        } else if(method=="carbon_nurbs") {
            const auto action=p.str("action","status");
            const std::map<std::string,std::set<std::string>> action_fields={
                {"panel",{"action"}},{"status",{"action","offset","limit"}},
                {"new",{"action","width","height","units","expected_revision"}},
                {"open",{"action","path","expected_revision"}},{"save",{"action","path","expected_revision"}},
                {"set_pole",{"action","index","position","weight","units","expected_revision"}},
                {"publish",{"action","new_surface","expected_revision"}}
            };
            auto spec=action_fields.find(action);
            if(spec==action_fields.end())throw std::runtime_error("Unknown native NURBS action");
            for(const auto& key:p.keys)if(!spec->second.count(key))throw std::runtime_error("Parameter not supported for this NURBS action: "+key);
            if(action!="panel"&&action!="status"){check_revision();idle();}
            if(action=="panel")nurbs_open_=true;
            else if(action=="open"){
                const auto path=p.str("path");
                if(!std::filesystem::path(path).is_absolute()||!std::filesystem::is_regular_file(path))throw std::runtime_error("Existing absolute native-surface path required");
                if(!open_nurbs(path))return fail("nurbs_open_failed",hint_);
            }else if(action=="save"){
                const auto path=p.str("path");
                if(!nurbs_panel_.active)throw std::runtime_error("No active native surface");
                if(!std::filesystem::path(path).is_absolute()||std::filesystem::path(path).extension()!=".carbon-surface"||
                   std::filesystem::symlink_status(path).type()!=std::filesystem::file_type::not_found)
                    throw std::runtime_error("Choose a new absolute .carbon-surface path without an existing file or symlink");
                std::string error;if(!nurbs::save(nurbs_panel_.surface,path,&error))return fail("nurbs_save_failed",error);
                result.set("path",J::of(path));
            }else if(action=="new"||action=="set_pole"||action=="publish"){
                NurbsPanel previous=nurbs_panel_;
                bool new_surface=false;
                if(action=="new"){
                    const auto scale=unit(p),width=num(p,"width")*scale,height=num(p,"height")*scale;
                    if(width<=0||height<=0||width>1e7||height>1e7)throw std::runtime_error("Positive native patch width and height <=10000000 mm required");
                    nurbs_panel_.restore_surface(nurbs::planar_patch(width,height),true);new_surface=true;
                }else if(action=="set_pole"){
                    const auto index=uint(p,"index",0xfffffffeu);const auto* position=p.get("position");
                    if(!nurbs_panel_.active||index>=nurbs_panel_.surface.poles.size()||!position)throw std::runtime_error("Existing pole index and position required");
                    const auto point=vector(*position)*unit(p);
                    const auto weight=num(p,"weight",nurbs_panel_.surface.poles[index].weight);
                    std::string error;
                    if(!nurbs_panel_.set_pole(index,{point,weight},&error))return fail("nurbs_pole_failed",error);
                }else{
                    if(!nurbs_panel_.active)throw std::runtime_error("No active native surface");
                    new_surface=boolean(p,"new_surface");
                }
                if(!publish_nurbs(new_surface)){
                    const auto error=nurbs_panel_.status;nurbs_panel_=std::move(previous);return fail("nurbs_publish_failed",error);
                }
                nurbs_open_=true;
            }
            result.set("active",J::of(nurbs_panel_.active));result.set("panel_visible",J::of(nurbs_open_));
            result.set("representation",J::of("native untrimmed rational B-spline patch; display is an open triangle mesh"));
            const bool linked=nurbs_state_.solid!=EditMesh::kNone&&nurbs_geometry_revision_==geometry_rev_;
            result.set("display_linked",J::of(linked));if(linked)result.set("display_body",J::of(double(nurbs_state_.solid)));
            if(nurbs_panel_.active){
                const auto& surface=nurbs_panel_.surface;
                result.set("units",J::of(surface.units));result.set("degree_u",J::of(double(surface.degree_u)));result.set("degree_v",J::of(double(surface.degree_v)));
                result.set("count_u",J::of(double(surface.count_u)));result.set("count_v",J::of(double(surface.count_v)));
                const auto offset=uint(p,"offset"),limit=std::clamp(uint(p,"limit",128),1u,500u);
                auto poles=J::make_array();
                for(size_t i=offset;i<surface.poles.size()&&i<size_t(offset)+limit;++i){auto pole=J::make_object();pole.set("index",J::of(double(i)));pole.set("position",vec(surface.poles[i].position));pole.set("weight",J::of(surface.poles[i].weight));poles.push(std::move(pole));}
                result.set("poles",std::move(poles));result.set("pole_count",J::of(double(surface.poles.size())));
                result.set("next_offset",J::of(double(std::min(surface.poles.size(),size_t(offset)+limit))));
            }
        } else if(method=="carbon_measure") {
            auto points=p.get("points");
            if(points){
                if(!points->is_array()||points->array.size()!=2)throw std::runtime_error("Measure requires two points");double scale=unit(p);
                auto delta=(vector(points->array[1])-vector(points->array[0]))*scale;result.set("distance_mm",J::of(glm::length(delta)));result.set("delta_mm",vec(delta));
            }else{
                std::vector<uint32_t> vertices;selection_verts(&vertices);if(vertices.empty())throw std::runtime_error("Select geometry or provide two points");
                glm::dvec3 lo(std::numeric_limits<double>::max()),hi(-std::numeric_limits<double>::max());for(auto id:vertices){lo=glm::min(lo,glm::dvec3(emesh_.pos[id]));hi=glm::max(hi,glm::dvec3(emesh_.pos[id]));}
                result.set("bounds_min_mm",vec(lo));result.set("bounds_max_mm",vec(hi));result.set("size_mm",vec(hi-lo));result.set("basis",J::of("mesh vertex coordinates"));
            }
        } else if(method=="carbon_material") {
            check_revision();idle();auto bodies=ids(p,"ids");auto preset=uint(p,"preset");if(preset>=kMaterialCount)throw std::runtime_error("Material preset unavailable");for(auto id:bodies)check_body(id);
            // A material on bodies sketch features made is stored on those features.
            const bool owned=part_owns(bodies);
            backup_=emesh_;part_publishing_=owned;push_undo();part_publishing_=false;
            if(owned)part_note_material(bodies,uint8_t(preset));
            emesh_.set_material_solids(bodies,uint8_t(preset));rebuild_render_data();dirty_=true;
        } else if(method=="carbon_workshop") {
            auto action=p.str("action","show");std::string error;
            const bool mutating=action!="show"&&action!="report"&&action!="document";
            std::set<std::string> allowed={"action"};
            if(mutating){allowed.insert("expected_revision");allowed.insert("expected_record_revision");}
            if(action=="load"||action=="save_copy")allowed.insert("path");
            if(action=="replace_document")allowed.insert("document");
            if(action=="light"){allowed.insert("instance");allowed.insert("enabled");allowed.insert("source_solid");}
            for(const auto& key:p.keys)if(!allowed.count(key))throw std::runtime_error("Unsupported parameter for this Workshop action: "+key);
            if(mutating){
                check_revision();idle();const auto* expected=p.get("expected_record_revision");
                if(!expected||expected->kind!=J::Kind::Number||expected->number!=double(workshop_.record_revision()))
                    throw std::runtime_error("Stale or missing expected_record_revision; inspect carbon_workshop document again");
            }
            if((action=="load"||action=="save_copy")&&!std::filesystem::path(p.str("path")).is_absolute())throw std::runtime_error("Absolute Workshop path required");
            if(action=="show")workshop_.visible=true;
            else if(action=="load"){if(!workshop_.load(p.str("path"),&error))throw std::runtime_error(error);}
            else if(action=="replace_document"){
                const auto* document=p.get("document");if(!document||!document->is_object())throw std::runtime_error("replace_document requires a structured document object");
                if(!workshop_.replace_document(*document,workshop_.record_revision(),&error))throw std::runtime_error(error);
            }
            else if(action=="snapshot"){const auto* catalog=alu_catalog();if(!catalog||!workshop_.snapshot_frame(alu_,*catalog,&error))throw std::runtime_error(error.empty()?"No frame catalog":error);}
            else if(action=="show_in_viewport"){workshop_.show_in_viewport();result.set("pending",J::of(true));}
            else if(action=="light"){
                const auto instance=num(p,"instance");
                if(instance<1||instance>9007199254740991.0||std::floor(instance)!=instance||!p.get("enabled"))throw std::runtime_error("light requires an exact positive instance ID and enabled boolean");
                const bool enabled=boolean(p,"enabled");std::optional<uint32_t> source;
                if(p.get("source_solid"))source=uint(p,"source_solid");
                if(!workshop_.set_light(rechner::Id(instance),enabled,source,&error))throw std::runtime_error(error);
            }
            else if(action=="undo_light"||action=="undo_record"){if(!workshop_.undo_record_change())throw std::runtime_error("No Workshop record edit to undo");}
            else if(action=="redo_light"||action=="redo_record"){if(!workshop_.redo_record_change())throw std::runtime_error("No Workshop record edit to redo");}
            else if(action=="save_copy"){if(!workshop_.save_copy(p.str("path"),&error))throw std::runtime_error(error);}
            else if(action!="report"&&action!="document")throw std::runtime_error("Unknown workshop action");
            if(action=="document")result.set("document",workshop_.document_json());
            result.set("record_revision",J::of(double(workshop_.record_revision())));
            result.set("status",J::of(workshop_.status()));result.set("viewport_pending",J::of(workshop_.viewport_pending()));
            result.set("viewport_bound",J::of(workshop_bound_));
            result.set("report",J::of(rechner::workshop_report_markdown(workshop_.document(),workshop_.report())));
        } else if(method=="carbon_catalog") {
            auto query=p.str("query");if(query.size()>=item_query_.size())throw std::runtime_error("Query too long");
            const auto offset=uint(p,"offset"),limit=std::clamp(uint(p,"limit",100),1u,500u);
            std::copy(query.begin(),query.end(),item_query_.begin());item_query_[query.size()]='\0';apply_item_catalog_filters();
            const auto& items=item_browser_.rows();auto rows=J::make_array();
            for(size_t i=offset;i<items.size()&&i<size_t(offset)+limit;++i){const auto& item=items[i];auto row=J::make_object();row.set("definition_id",J::of(item.definition_id));row.set("part_number",J::of(item.part_number));row.set("name",J::of(item.name));row.set("ready_assets",J::of(double(item.importable_asset_count)));rows.push(std::move(row));}
            result.set("items",std::move(rows));result.set("total",J::of(double(items.size())));result.set("next_offset",J::of(double(std::min(items.size(),size_t(offset)+limit))));
        } else if(method=="carbon_tree") {
            // The component tree of the assembly shown in the viewport, through
            // the same App functions the sidebar rows, the HOLD tool and the
            // keys use. `status` also reports this frame's click targets.
            const auto action=p.str("action","status");
            const std::map<std::string,std::set<std::string>> action_fields={
                {"status",{"action"}},
                {"activate",{"action","instance","expected_revision"}},
                {"select",{"action","instance","add","expected_revision"}},
                {"open",{"action","instance","stack","open","expected_revision"}},
                {"visible",{"action","instance","visible","expected_revision"}},
                {"hold",{"action","instance","holder","kind","origin","axis","expected_revision"}},
                {"value",{"action","instance","value","expected_revision"}},
                {"limit",{"action","instance","lower","upper","expected_revision"}},
                {"reparent",{"action","instance","holder","expected_revision"}}};
            const auto spec=action_fields.find(action);
            if(spec==action_fields.end())throw std::runtime_error("Unknown tree action");
            for(const auto& key:p.keys)if(!spec->second.count(key))throw std::runtime_error("Parameter not supported for this tree action: "+key);
            auto component=[&](const char* key){
                const double n=num(p,key);
                if(n<0||n>9007199254740991.0||std::floor(n)!=n)throw std::runtime_error(std::string(key)+" must be a component ID");
                return rechner::Id(n);
            };
            if(action!="status"){
                check_revision();
                if(!workshop_bound_)throw std::runtime_error("No assembly is shown in the viewport");
                const rechner::Id id=p.get("instance")?component("instance"):0;
                if(action!="activate"&&action!="open"&&!workshop_.document().instance(id))throw std::runtime_error("No such component");
                bool ok=true;
                if(action=="activate")tree_activate(id);
                else if(action=="select")tree_select(id,boolean(p,"add"));
                else if(action=="open"){
                    const bool open=boolean(p,"open",true);const auto stack=p.str("stack");
                    if(!stack.empty()){if(open)tree_view_.open_stacks.insert(stack);else tree_view_.open_stacks.erase(stack);}
                    else if(open)tree_view_.open.insert(id);else tree_view_.open.erase(id);
                }
                else if(action=="visible")tree_set_visible({id},boolean(p,"visible",true));
                else if(action=="value"){
                    const double value=num(p,"value");
                    ok=tree_edit([=](rechner::AssemblyDocument& doc,std::string* e){return rechner::tree_set_position(&doc,id,value,e);},"VALUE SET");
                }
                else if(action=="limit"){
                    const bool limited=p.get("lower")&&p.get("upper");
                    const double lower=num(p,"lower"),upper=num(p,"upper");
                    ok=tree_edit([=](rechner::AssemblyDocument& doc,std::string* e){return rechner::tree_set_limit(&doc,id,limited,lower,upper,e);},limited?"LIMITS SET":"NO LIMITS");
                }
                else if(action=="reparent"){
                    const rechner::Id holder=component("holder");
                    ok=tree_edit([=](rechner::AssemblyDocument& doc,std::string* e){return rechner::tree_reparent(&doc,id,holder,e);},"HELD BY ITS NEW PARENT");
                }
                else if(action=="hold"){
                    rechner::HoldKind kind;
                    if(!rechner::parse_hold_kind(p.str("kind"),&kind))throw std::runtime_error("kind must be rigid, revolute or slider");
                    const bool move_under=p.get("holder")!=nullptr;
                    const rechner::Id holder=move_under?component("holder"):0;
                    glm::dvec3 origin(0.0),axis(0.0,0.0,1.0);
                    if(kind!=rechner::HoldKind::Rigid){
                        if(!p.get("origin")||!p.get("axis"))throw std::runtime_error("A revolute or slider link needs origin and axis in world coordinates");
                        origin=vector(*p.get("origin"));axis=vector(*p.get("axis"));
                    }
                    ok=tree_edit([=](rechner::AssemblyDocument& doc,std::string* e){
                        return (!move_under||rechner::tree_reparent(&doc,id,holder,e))&&rechner::tree_hold(&doc,id,kind,origin,axis,e);
                    },std::string("HELD ")+rechner::hold_word(kind));
                }
                if(!ok)return fail("tree_refused",hint_);
            }
            result.set("tree",tree_status_json());
            result.set("hint",J::of(hint_));
        } else if(method=="carbon_part") {
            // Sketch features through the same App functions the panel and the
            // pointer use. `status` also reports this frame's click targets so
            // a scripted session can aim real pointer events at chips and rows.
            const auto action=p.str("action","status");
            const std::map<std::string,std::set<std::string>> action_fields={
                {"status",{"action"}},
                {"sketch",{"action","plane","face","offset","units","expected_revision"}},
                {"relation",{"action","row","expected_revision"}},
                {"discard",{"action","expected_revision"}},
                {"apply",{"action","expected_revision"}},
                {"edit_sketch",{"action","feature","expected_revision"}},
                {"set",{"action","feature","relation","value","distance","through","mode","name","units","expected_revision"}},
                {"remove",{"action","feature","expected_revision"}},
                {"save",{"action","path","expected_revision"}},
                {"open",{"action","path","expected_revision"}}};
            const auto spec=action_fields.find(action);
            if(spec==action_fields.end())throw std::runtime_error("Unknown part action");
            for(const auto& key:p.keys)if(!spec->second.count(key))throw std::runtime_error("Parameter not supported for this part action: "+key);
            if(action!="status")check_revision();
            auto scale=[&](){return p.get("units")?unit(p):1.0;};
            if(action=="sketch"){
                idle();
                if(sketch_has_content())throw std::runtime_error("A sketch is open; extrude or discard it first");
                sketch::PlaneRef ref;uint32_t body=EditMesh::kNone;
                if(p.get("face")){
                    const auto face=uint(p,"face");
                    if(face>=emesh_.faces.size()||!emesh_.faces[face].planar)throw std::runtime_error("face must be an existing planar face");
                    check_body(emesh_.faces[face].solid);
                    ref=part_plane_for_face(face);body=emesh_.faces[face].solid;
                }else{
                    const auto name=p.str("plane");
                    if(name!="xy"&&name!="xz"&&name!="yz")throw std::runtime_error("plane must be xy, xz or yz (or pass face)");
                    ref.kind=sketch::PlaneKind::Origin;ref.axis=name=="xy"?0:name=="xz"?1:2;
                }
                ref.offset=num(p,"offset",0.0)*scale();
                if(!sketch_begin(ref,body))return fail("sketch_failed",hint_);
            }else if(action=="relation"){
                if(!sketch_idle())throw std::runtime_error("Open a sketch and finish the active tool first");
                if(!sk_apply_text(p.str("row")))return fail("relation_refused",hint_);
            }else if(action=="discard"){
                if(transform_active())cancel_command(false);
                sketch_clear();
            }else if(action=="apply"){
                idle();if(!part_apply_sketch())return fail("apply_refused",hint_);
            }else if(action=="edit_sketch"){
                idle();if(!part_edit_sketch(uint(p,"feature")))return fail("edit_refused",hint_);
            }else if(action=="set"){
                idle();
                const auto feature=uint(p,"feature");
                const sketch::Feature* f=part_.feature(feature);
                if(!f)throw std::runtime_error("No such feature");
                if(!part_editable())throw std::runtime_error("The feature list is detached by a direct edit; undo it first");
                bool ok=true;
                if(p.get("relation")){
                    const auto relation=uint(p,"relation");const auto* r=f->sketch.relation(relation);
                    if(!r||!sketch::is_dimension(r->kind)||!p.get("value"))throw std::runtime_error("relation must be a dimension of that feature and value is required");
                    ok=part_set_dimension(feature,relation,r->kind==sketch::RelationKind::Angle?num(p,"value"):num(p,"value")*scale());
                }else if(p.get("mode")){
                    const std::vector<std::string> modes={"new","add","cut","intersect"};const auto it=std::find(modes.begin(),modes.end(),p.str("mode"));
                    if(it==modes.end())throw std::runtime_error("mode must be new, add, cut or intersect");
                    ok=part_set_mode(feature,sketch::FeatureMode(it-modes.begin()));
                }else if(p.get("distance")||p.get("through")){
                    ok=part_set_depth(feature,p.get("distance")?num(p,"distance")*scale():f->distance,boolean(p,"through",false));
                }else if(p.get("name")){
                    ok=part_rename(feature,p.str("name"));
                }else throw std::runtime_error("set needs relation+value, distance, through, mode or name");
                if(!ok)return fail("edit_refused",hint_);
            }else if(action=="remove"){
                idle();if(!part_remove_feature(uint(p,"feature")))return fail("remove_refused",hint_);
            }else if(action=="save"){
                idle();const auto path=p.str("path");
                if(!std::filesystem::path(path).is_absolute()||std::filesystem::path(path).extension()!=".carbon-part"||
                   std::filesystem::symlink_status(path).type()!=std::filesystem::file_type::not_found)
                    throw std::runtime_error("Choose a new absolute .carbon-part path without an existing file or symlink");
                if(!part_save(path,false))return fail("save_failed",hint_);
                result.set("saved",J::of(path));
            }else if(action=="open"){
                idle();const auto path=p.str("path");
                if(!std::filesystem::path(path).is_absolute()||!std::filesystem::is_regular_file(path))throw std::runtime_error("Existing absolute .carbon-part path required");
                if(dirty_)throw std::runtime_error("Save the current document before replacing it");
                if(!part_open(path))return fail("open_failed",hint_);
            }
            const auto status=part_status_json();
            for(size_t i=0;i<status.keys.size();++i)result.set(status.keys[i],status.array[i]);
            result.set("hint",J::of(hint_));
        } else return fail("method_not_found","Unknown Carbon tool");
        result.set("ok",J::of(true));result.set("revision",J::of(double(geometry_rev_)));return result;
    }catch(const std::exception& error){return fail("request_rejected",error.what());}
}
} // namespace photon
