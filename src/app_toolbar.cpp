// The toolbar and the prompt line (DESIGN.md "Chrome is a thin margin"). One
// row of glyphs at the top of the viewport holds every tool: the modelling
// tools while no sketch is open, the sketch tools and constraints while one
// is. A glyph's word and key are its tooltip; nothing else is written on the
// chrome. The prompt line at the bottom says what the running command wants,
// or the last result for a few seconds.
#include "app.hpp"
#include "theme.hpp"
#include "ui_icons.hpp"

#include <imgui.h>

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace photon {

using icons::Icon;

namespace {

constexpr float kButton = 32.0f; // square hit box
constexpr float kGlyph = 20.0f;  // drawn glyph
constexpr float kGap = 10.0f;    // between groups

struct Tool {
    Icon icon;
    const char* verb; // command-line verb it runs
    const char* tip;  // its word
    const char* key;  // its key, or nullptr
};

// Tools that share one button: the button shows the last one used, the
// chevron beside it lists them all.
struct Group {
    const char* id;
    std::vector<Tool> tools;
};

const std::vector<std::vector<Group>>& model_rows() {
    static const std::vector<std::vector<Group>> rows = {
        {{"sketch", {{Icon::Sketch, "sketch", "Sketch", "Q"}}}},
        {{"extrude", {{Icon::Extrude, "extrude", "Extrude", "E"}}},
         {"revolve", {{Icon::Revolve, "revolve", "Revolve", "Shift+R"}}},
         {"sweep", {{Icon::Sweep, "sweep", "Sweep", "Shift+W"}}},
         {"loft", {{Icon::Loft, "loft", "Loft", "Shift+L"}}}},
        {{"primitive",
          {{Icon::Box, "box", "Box", "Shift+B"},
           {Icon::Cylinder, "cylinder", "Cylinder", nullptr},
           {Icon::Sphere, "sphere", "Sphere", nullptr},
           {Icon::Cone, "cone", "Cone", nullptr},
           {Icon::Torus, "torus", "Torus", nullptr}}}},
        {{"fillet", {{Icon::Fillet, "fillet", "Fillet", "Shift+F"}}},
         {"chamfer", {{Icon::Chamfer, "chamfer", "Chamfer", "X"}}},
         {"shell", {{Icon::Shell, "shell", "Shell", "Shift+S"}}},
         {"draft", {{Icon::Draft, "draft", "Draft", nullptr}}},
         {"hole", {{Icon::Hole, "hole", "Hole", "D"}}},
         {"presspull", {{Icon::PushPull, "presspull", "Push / pull", "P"}}}},
        {{"combine",
          {{Icon::Union, "union", "Join bodies", "U"},
           {Icon::Subtract, "subtract", "Cut bodies", nullptr},
           {Icon::Intersect, "intersect", "Intersect bodies", nullptr}}},
         {"split", {{Icon::Split, "split", "Split", nullptr}}},
         {"mirror", {{Icon::Mirror, "mirror", "Mirror", nullptr}}},
         {"pattern",
          {{Icon::Pattern, "array", "Pattern", nullptr}, {Icon::Polar, "polar", "Circular pattern", nullptr}}}},
        {{"curve",
          {{Icon::Curve, "curve", "Curve through points", "Shift+C"},
           {Icon::ControlCurve, "controlcurve", "Control-point curve", nullptr},
           {Icon::Helix, "helix", "Helix", nullptr}}},
         {"surface",
          {{Icon::Surface, "loftsrf", "Loft surface", nullptr},
           {Icon::Patch, "patch", "Patch", nullptr},
           {Icon::PlanarSurface, "planarsrf", "Planar surface", nullptr},
           {Icon::ExtrudeCurve, "extrudecrv", "Extrude curve", nullptr},
           {Icon::RevolveSurface, "revolvesrf", "Revolve curve", nullptr},
           {Icon::Join, "join", "Join surfaces", nullptr},
           {Icon::Cap, "cap", "Cap", nullptr},
           {Icon::Thicken, "thicken", "Thicken", nullptr},
           {Icon::OffsetSurface, "offsetsrf", "Offset surface", nullptr}}}},
        {{"frame", {{Icon::Rail, "rail", "Frame: lay rails", "W"}}}},
    };
    return rows;
}

void tooltip(const char* tip, const char* key) {
    using namespace theme;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 5.0f));
    ImGui::BeginTooltip();
    ImGui::TextColored(lin(INK), "%s", tip);
    if (key) {
        ImGui::SameLine(0.0f, 10.0f);
        ImGui::TextColored(lin(MUTE), "%s", key);
    }
    ImGui::EndTooltip();
    ImGui::PopStyleVar();
}

} // namespace

// One glyph button. Idle glyphs sit a step below the ink, hover lifts them,
// the running tool sits in a solid well. Disabled glyphs are faint.
bool App::toolbar_button(const char* id, Icon icon, bool active, bool enabled, const char* tip,
                         const char* key) {
    using namespace theme;
    ImGui::PushID(id);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##b", ImVec2(kButton, kButton));
    const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (active)
        dl->AddRectFilled(p, ImVec2(p.x + kButton, p.y + kButton), u32(BG_HOVER), 4.0f);
    else if (hovered && enabled)
        dl->AddRectFilled(p, ImVec2(p.x + kButton, p.y + kButton), u32(BG_RAISED), 4.0f);
    const ImU32 ink = !enabled ? u32(FAINT) : (active || hovered) ? u32(INK) : u32(rgb(0xc4, 0xc4, 0xc4));
    icons::draw(dl, icon, ImVec2(p.x + kButton * 0.5f, p.y + kButton * 0.5f), kGlyph, ink);
    if (hovered && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort | ImGuiHoveredFlags_AllowWhenDisabled))
        tooltip(tip, key);
    ui_target(std::string("tool:") + id);
    ImGui::PopID();
    return clicked && enabled;
}

// Is the command a verb starts running right now?
bool App::verb_running(const std::string& verb) const {
    auto cad = [&](CadTool t) { return cmd_ == Cmd::Cad && cad_tool_ == t; };
    static const std::vector<std::pair<const char*, Cmd>> cmds = {
        {"sketch", Cmd::SkPlane}, {"extrude", Cmd::Extrude},    {"chamfer", Cmd::Chamfer},
        {"hole", Cmd::Hole},      {"presspull", Cmd::PushPull}, {"union", Cmd::Union},
        {"subtract", Cmd::Subtract}, {"intersect", Cmd::Intersect}, {"split", Cmd::Split},
        {"mirror", Cmd::Mirror},  {"array", Cmd::LinPattern},   {"polar", Cmd::CircPattern},
        {"move", Cmd::Move},      {"line", Cmd::SkLine},        {"rectangle", Cmd::SkRect},
        {"circle", Cmd::SkCircle}, {"slot", Cmd::SkSlot},       {"arc", Cmd::SkArc},
        {"trim", Cmd::SkTrim},    {"offset", Cmd::SkOffset},  {"rail", Cmd::FrRail},
        {"spline", Cmd::SkSpline}, {"polygon", Cmd::SkPolygon}, {"project", Cmd::SkProject},
    };
    for (const auto& [v, c] : cmds)
        if (verb == v) return cmd_ == c;
    static const std::vector<std::pair<const char*, CadTool>> tools = {
        {"fillet", CadTool::Fillet},     {"shell", CadTool::Shell},         {"draft", CadTool::Draft},
        {"revolve", CadTool::Revolve},   {"sweep", CadTool::Sweep},         {"loft", CadTool::Loft},
        {"box", CadTool::Box},           {"cylinder", CadTool::Cylinder},   {"sphere", CadTool::Sphere},
        {"cone", CadTool::Cone},         {"torus", CadTool::Torus},         {"curve", CadTool::Curve},
        {"controlcurve", CadTool::ControlCurve}, {"helix", CadTool::Helix}, {"loftsrf", CadTool::LoftSrf},
        {"planarsrf", CadTool::PlanarSrf}, {"patch", CadTool::Patch},       {"extrudecrv", CadTool::ExtrudeCrv},
        {"revolvesrf", CadTool::RevolveSrf}, {"thicken", CadTool::Thicken}, {"offsetsrf", CadTool::OffsetSrf},
    };
    for (const auto& [v, t] : tools)
        if (verb == v) return cad(t);
    return false;
}

// Run a verb from a button: a running command is put away first (the line
// would otherwise read the verb as its value); a second click on the running
// tool just puts it away.
void App::toolbar_run(const std::string& verb) {
    if (verb_running(verb)) {
        cancel_command(true);
        return;
    }
    if (cmd_ != Cmd::None) cancel_command(true);
    if (verb == "rail") {
        start_command(Cmd::FrRail);
        return;
    }
    run_command(verb);
}

// CARBON_ICON_SHEET=1: every glyph at toolbar and double size, idle and lit,
// for reviewing the icon set (not part of the product UI).
void draw_icon_sheet() {
    using namespace theme;
    static const bool on = std::getenv("CARBON_ICON_SHEET") != nullptr;
    if (!on) return;
    ImGui::SetNextWindowPos(ImVec2(330.0f, 120.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(1240.0f, 760.0f), ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, lin(BG_PANEL));
    ImGui::Begin("##iconsheet", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = ImGui::GetWindowPos();
    const int count = (int)icons::Icon::Chevron + 1;
    for (int i = 1; i < count; ++i) {
        const int col = (i - 1) % 14, row = (i - 1) / 14;
        const float x = o.x + 30.0f + col * 86.0f, y = o.y + 30.0f + row * 120.0f;
        icons::draw(dl, (icons::Icon)i, ImVec2(x, y), 18.0f, u32(rgb(0xc4, 0xc4, 0xc4)));
        icons::draw(dl, (icons::Icon)i, ImVec2(x + 34.0f, y), 18.0f, u32(INK));
        icons::draw(dl, (icons::Icon)i, ImVec2(x + 17.0f, y + 52.0f), 40.0f, u32(INK));
    }
    ImGui::End();
    ImGui::PopStyleColor();
}

void App::draw_tool_palette() {
    using namespace theme;
    const bool sketching = sketch_active_ && cmd_ != Cmd::SkPlane;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(1.0f, 1.0f));
    // Flow layout: glyphs left to right, wrapping at the sidebar's width; a
    // group starts with a wider gap.
    const float flow_avail = ImGui::GetContentRegionAvail().x;
    float flow_used = 0.0f;
    bool flow_first = true, group_start = true;
    // A group that does not fit the rest of the line starts the next one, so
    // related tools stay side by side.
    auto gap = [&](float group_w = 0.0f) {
        group_start = true;
        if (!flow_first && group_w > 0.0f && flow_used + 8.0f + group_w > flow_avail && group_w <= flow_avail)
            flow_used = flow_avail + 1.0f; // forces the next item onto a new line
    };
    auto group_w = [&](int buttons, int chevrons = 0) {
        return (float)buttons * kButton + (float)(buttons - 1) * 1.0f + (float)chevrons * 9.0f;
    };
    auto same = [&](bool /*first_in_group*/, float w = kButton) {
        const float g = group_start ? 8.0f : 1.0f;
        if (!flow_first && flow_used + g + w <= flow_avail) {
            ImGui::SameLine(0.0f, g);
            flow_used += g + w;
        } else {
            flow_used = w; // a new line
        }
        flow_first = false;
        group_start = false;
    };

    const bool framing = !cad_mode_ && (!alu_.empty() || is_frame_cmd(cmd_));
    if (!sketching && framing) {
        // --- a frame: lay rails, seat brackets, mount parts, set gaps, connect -----------
        struct FrTool {
            Icon icon;
            Cmd cmd;
            const char* kind; // connector palette kind, or nullptr
            const char* tip;
            const char* key;
        };
        static const FrTool tools[] = {
            {Icon::Rail, Cmd::FrRail, nullptr, "Rail", "W"},
            {Icon::Bracket, Cmd::FrBracket, nullptr, "Brackets on open joints", "J"},
            {Icon::Mount, Cmd::FrMount, nullptr, "Mount a part on a slot", "N"},
            {Icon::RailGap, Cmd::FrGap, nullptr, "Gap between two rails", "Alt+D"},
        };
        static const FrTool connectors[] = {
            {Icon::Bracket, Cmd::FrConnect, "angle-set", "Angle bracket set", nullptr},
            {Icon::ConnCube, Cmd::FrConnect, "cube", "Cube connector", nullptr},
            {Icon::ConnCap, Cmd::FrConnect, "cap", "End cap", nullptr},
            {Icon::ConnFoot, Cmd::FrConnect, "foot", "Levelling foot", nullptr},
        };
        gap(group_w((int)std::size(tools)));
        for (size_t i = 0; i < std::size(tools); ++i) {
            same(i == 0);
            const FrTool& t = tools[i];
            if (toolbar_button(t.tip, t.icon, cmd_ == t.cmd, true, t.tip, t.key)) {
                const bool again = cmd_ == t.cmd;
                if (is_frame_cmd(cmd_) && cmd_stage_ == 0) cancel_command(false);
                else if (cmd_ != Cmd::None) cancel_command(true);
                if (!again) start_command(t.cmd);
            }
        }
        gap(group_w((int)std::size(connectors)));
        for (size_t i = 0; i < std::size(connectors); ++i) {
            same(i == 0);
            const FrTool& t = connectors[i];
            const bool on = cmd_ == Cmd::FrConnect && connect_kind_ == t.kind;
            const bool have = connector_part(t.kind) != nullptr;
            if (toolbar_button(t.kind, t.icon, on, have, have ? t.tip : "Not in this profile line's catalog", nullptr)) {
                if (on) cancel_command(false);
                else start_connector(t.kind);
            }
        }
    } else if (!sketching) {
        for (const auto& row : model_rows()) {
            int chevrons = 0;
            for (const Group& g : row) chevrons += g.tools.size() > 1 ? 1 : 0;
            gap(group_w((int)row.size(), chevrons));
            bool first = true;
            for (const Group& g : row) {
                same(first, g.tools.size() > 1 ? kButton + 9.0f : kButton);
                first = false;
                int& pick = toolbar_pick_[g.id];
                pick = std::clamp(pick, 0, (int)g.tools.size() - 1);
                // A group shows its running member, else the last one used.
                for (int i = 0; i < (int)g.tools.size(); ++i)
                    if (verb_running(g.tools[(size_t)i].verb)) pick = i;
                const Tool& t = g.tools[(size_t)pick];
                if (toolbar_button(g.id, t.icon, verb_running(t.verb), true, t.tip, t.key)) toolbar_run(t.verb);
                if (g.tools.size() > 1) {
                    // The chevron: a narrow strip that lists the group.
                    ImGui::SameLine(0.0f, 0.0f);
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    ImGui::PushID(g.id);
                    const bool open = ImGui::InvisibleButton("##more", ImVec2(9.0f, kButton));
                    const bool hov = ImGui::IsItemHovered();
                    ImGui::PopID();
                    ImDrawList* dl = ImGui::GetWindowDrawList();
                    const ImU32 c = u32(hov ? INK : MUTE);
                    const float cx = p.x + 4.0f, cy = p.y + kButton * 0.5f;
                    dl->AddTriangleFilled(ImVec2(cx - 2.5f, cy - 1.5f), ImVec2(cx + 2.5f, cy - 1.5f),
                                          ImVec2(cx, cy + 2.0f), c);
                    ui_target(std::string("tool:") + g.id + ":more");
                    if (open) ImGui::OpenPopup(g.id);
                    ImGui::PushStyleColor(ImGuiCol_PopupBg, lin(BG_PANEL));
                    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 6.0f));
                    if (ImGui::BeginPopup(g.id)) {
                        for (int i = 0; i < (int)g.tools.size(); ++i) {
                            const Tool& m = g.tools[(size_t)i];
                            ImGui::PushID(i);
                            const ImVec2 rp = ImGui::GetCursorScreenPos();
                            const bool chosen =
                                ImGui::Selectable("##row", false, 0, ImVec2(180.0f, 24.0f));
                            ImDrawList* pdl = ImGui::GetWindowDrawList();
                            icons::draw(pdl, m.icon, ImVec2(rp.x + 12.0f, rp.y + 12.0f), 16.0f, u32(INK));
                            pdl->AddText(ImVec2(rp.x + 30.0f, rp.y + 4.0f), u32(INK), m.tip);
                            if (m.key) {
                                const float kw = ImGui::CalcTextSize(m.key).x;
                                pdl->AddText(ImVec2(rp.x + 180.0f - kw - 4.0f, rp.y + 4.0f), u32(MUTE), m.key);
                            }
                            ui_target(std::string("tool:") + m.verb);
                            if (chosen) {
                                pick = i;
                                toolbar_run(m.verb);
                            }
                            ImGui::PopID();
                        }
                        ImGui::EndPopup();
                    }
                    ImGui::PopStyleVar();
                    ImGui::PopStyleColor();
                }
            }
        }
    } else {
        // --- sketch: draw, edit, constrain, leave ---------------------------------------
        auto run_cmd = [&](Cmd c) {
            const bool again = cmd_ == c;
            if (cmd_ != Cmd::None) cancel_command(true);
            if (!again) start_command(c);
        };
        struct SkTool {
            Icon icon;
            Cmd cmd;
            const char* tip;
            const char* key;
        };
        static const SkTool draw[] = {
            {Icon::Line, Cmd::SkLine, "Line", "L"},
            {Icon::Rectangle, Cmd::SkRect, "Rectangle", "B"},
            {Icon::Circle, Cmd::SkCircle, "Circle", "K"},
            {Icon::Arc, Cmd::SkArc, "Arc (A while drawing a line: tangent arc)", "A"},
            {Icon::Slot, Cmd::SkSlot, "Slot", "T"},
            {Icon::Spline, Cmd::SkSpline, "Spline", nullptr},
            {Icon::Polygon, Cmd::SkPolygon, "Polygon (type the sides)", nullptr},
        };
        static const SkTool edit[] = {
            {Icon::SketchFillet, Cmd::SkFillet, "Fillet a corner", nullptr},
            {Icon::Trim, Cmd::SkTrim, "Trim", "Alt+T"},
            {Icon::Offset, Cmd::SkOffset, "Offset", "Alt+O"},
            {Icon::Project, Cmd::SkProject, "Project body edges", nullptr},
        };
        gap(group_w((int)std::size(draw)));
        for (size_t i = 0; i < std::size(draw); ++i) {
            same(i == 0);
            if (toolbar_button(draw[i].tip, draw[i].icon, cmd_ == draw[i].cmd, true, draw[i].tip, draw[i].key))
                run_cmd(draw[i].cmd);
        }
        gap(group_w((int)std::size(edit) + 1)); // and the construction toggle
        for (size_t i = 0; i < std::size(edit); ++i) {
            same(i == 0);
            if (toolbar_button(edit[i].tip, edit[i].icon, cmd_ == edit[i].cmd, true, edit[i].tip, edit[i].key))
                run_cmd(edit[i].cmd);
        }
        same(false);
        if (toolbar_button("construction", Icon::Construction, sketch_construction_, true,
                           sketch_construction_ ? "Construction: on" : "Construction", nullptr))
            sketch_construction_ = !sketch_construction_;
        // Constraints act on what is selected; with nothing that fits, the
        // button arms itself and the next picks complete it.
        gap(group_w(13));
        using RK = sketch::RelationKind;
        struct Con {
            Icon icon;
            RK kind;
            const char* tip;
            const char* key;
        };
        static const Con cons[] = {
            {Icon::Dimension, RK::Distance, "Dimension", "D"},
            {Icon::Coincident, RK::Coincident, "Coincident", "C"},
            {Icon::Horizontal, RK::Horizontal, "Horizontal", "H"},
            {Icon::Vertical, RK::Vertical, "Vertical", "V"},
            {Icon::Parallel, RK::Parallel, "Parallel", "P"},
            {Icon::Perpendicular, RK::Perpendicular, "Perpendicular", "N"},
            {Icon::Tangent, RK::Tangent, "Tangent", "G"},
            {Icon::Equal, RK::Equal, "Equal", "="},
            {Icon::Concentric, RK::Concentric, "Concentric", "O"},
            {Icon::Midpoint, RK::Midpoint, "Midpoint", "M"},
            {Icon::Symmetric, RK::Symmetric, "Symmetric (two points, then the line)", "S"},
            {Icon::Collinear, RK::Collinear, "Collinear", "I"},
            {Icon::Fix, RK::Fix, "Fix in place", "J"},
        };
        for (size_t i = 0; i < std::size(cons); ++i) {
            same(i == 0);
            const bool armed = sk_arm_ == (int)cons[i].kind;
            // (a constraint the selection already fits applies on the click)
            if (toolbar_button(cons[i].tip, cons[i].icon, armed, cmd_ == Cmd::None || armed, cons[i].tip,
                               cons[i].key)) {
                if (armed) {
                    sk_arm_ = -1;
                    hint_.clear();
                } else if (!sk_try_armed((int)cons[i].kind)) {
                    sk_arm_ = (int)cons[i].kind;
                    sk_sel_.clear();
                    hint_ = std::string("PICK FOR ") + sketch::relation_word(cons[i].kind);
                    for (char& ch : hint_) ch = (char)std::toupper((unsigned char)ch);
                }
            }
        }
        gap(group_w(4));
        if (toolbar_button("sk-look", Icon::LookAt, false, true, "Look at sketch", nullptr)) {
            // Face the sketch plane square on, from the side the eye is on now.
            glm::vec3 n(sketch_frame_.z);
            const glm::vec3 o(sketch_frame_.origin);
            if (glm::dot(camera_.position() - o, n) < 0.0f) n = -n;
            const glm::vec3 pv = camera_.pivot() - n * glm::dot(camera_.pivot() - o, n);
            camera_.look_along(n, glm::vec3(sketch_frame_.y), &pv);
        }
        same(false);
        const bool can_extrude = !sketch_profile().empty() && !transform_active();
        if (toolbar_button("sk-extrude", Icon::Extrude, cmd_ == Cmd::Extrude, can_extrude, "Extrude", "E"))
            run_cmd(Cmd::Extrude);
        if (cad_mode_) {
            same(false);
            if (toolbar_button("sk-finish", Icon::Finish, false, cmd_ == Cmd::None, "Finish sketch", "Enter")) {
                sk_arm_ = -1;
                run_command("finish");
            }
        }
        same(false);
        if (toolbar_button("sk-discard", Icon::Discard, false, true, "Discard sketch", "Esc Esc")) {
            if (cmd_ != Cmd::None) cancel_command(true);
            sk_arm_ = -1;
            sketch_clear();
            hint_ = "SKETCH DISCARDED";
        }
    }
    // The running command's options, under the tools.
    if (cmd_ == Cmd::Extrude) draw_extrude_options();
    ImGui::PopStyleVar();
}

// Right click in the viewport: the few commands that fit what is selected,
// each with its glyph and key, so the next step is one click from where you
// are looking. Opens a moment after a still right click (a drag orbits, a
// double click re-pivots).
void App::draw_context_menu() {
    using namespace theme;
    if (ctx_menu_armed_ && glfwGetTime() - ctx_menu_t_ > 0.30) {
        ctx_menu_armed_ = false;
        if (!transform_active() || sketch_active_) {
            ImGui::SetNextWindowPos(ImVec2(ctx_menu_x_, ctx_menu_y_));
            ImGui::OpenPopup("##viewctx");
        }
    }
    ImGui::PushStyleColor(ImGuiCol_PopupBg, lin(BG_PANEL));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 6.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 6.0f);
    if (ImGui::BeginPopup("##viewctx")) {
        auto row = [&](Icon icon, const char* label, const char* key) {
            ImGui::PushID(label);
            const ImVec2 rp = ImGui::GetCursorScreenPos();
            const bool chosen = ImGui::Selectable("##row", false, 0, ImVec2(190.0f, 24.0f));
            const bool hov = ImGui::IsItemHovered();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            icons::draw(dl, icon, ImVec2(rp.x + 12.0f, rp.y + 12.0f), 16.0f, u32(hov ? INK : rgb(0xc4, 0xc4, 0xc4)));
            dl->AddText(ImVec2(rp.x + 30.0f, rp.y + 4.0f), u32(INK), label);
            if (key) {
                const float kw = ImGui::CalcTextSize(key).x;
                dl->AddText(ImVec2(rp.x + 190.0f - kw - 4.0f, rp.y + 4.0f), u32(MUTE), key);
            }
            ui_target(std::string("ctx:") + label);
            ImGui::PopID();
            return chosen;
        };
        auto sep = [&]() {
            ImGui::Dummy(ImVec2(0.0f, 1.0f));
            ImGui::Separator();
            ImGui::Dummy(ImVec2(0.0f, 1.0f));
        };
        auto cmd = [&](Cmd c) {
            if (cmd_ != Cmd::None) cancel_command(true);
            start_command(c);
        };
        if (sketch_active_ && cmd_ != Cmd::SkPlane) {
            if (row(Icon::Line, "Line", "L")) cmd(Cmd::SkLine);
            if (row(Icon::Rectangle, "Rectangle", "B")) cmd(Cmd::SkRect);
            if (row(Icon::Circle, "Circle", "K")) cmd(Cmd::SkCircle);
            if (row(Icon::Arc, "Arc", "A")) cmd(Cmd::SkArc);
            if (row(Icon::Slot, "Slot", "T")) cmd(Cmd::SkSlot);
            if (row(Icon::Spline, "Spline", nullptr)) cmd(Cmd::SkSpline);
            if (row(Icon::Polygon, "Polygon", nullptr)) cmd(Cmd::SkPolygon);
            sep();
            if (row(Icon::SketchFillet, "Fillet a corner", nullptr)) cmd(Cmd::SkFillet);
            if (row(Icon::Trim, "Trim", nullptr)) cmd(Cmd::SkTrim);
            if (!emesh_.empty() && row(Icon::Project, "Project edges", nullptr)) cmd(Cmd::SkProject);
            sep();
            if (!sketch_profile().empty() && row(Icon::Extrude, "Extrude", "E")) cmd(Cmd::Extrude);
            if (cad_mode_ && row(Icon::Finish, "Finish sketch", nullptr)) run_command("finish");
            if (row(Icon::Discard, "Discard sketch", nullptr)) {
                if (cmd_ != Cmd::None) cancel_command(true);
                sketch_clear();
                hint_ = "SKETCH DISCARDED";
            }
        } else {
            const bool any = !sel_.empty();
            if (any && sel_kind_ == EditMode::Face) {
                if (row(Icon::Sketch, "Sketch on face", "Q")) toolbar_run("sketch");
                if (row(Icon::PushPull, "Push / pull", "P")) toolbar_run("presspull");
                if (row(Icon::Hole, "Hole", "D")) toolbar_run("hole");
                if (cad_mode_ && row(Icon::Shell, "Shell", "Shift+S")) toolbar_run("shell");
                if (cad_mode_ && row(Icon::Draft, "Draft", nullptr)) toolbar_run("draft");
                if (cad_mode_ && row(Icon::DeleteFace, "Delete face", nullptr)) toolbar_run("deleteface");
            } else if (any && sel_kind_ == EditMode::Edge) {
                if (cad_mode_ && row(Icon::Fillet, "Fillet", "Shift+F")) toolbar_run("fillet");
                if (row(Icon::Chamfer, "Chamfer", "X")) toolbar_run("chamfer");
            } else if (any) {
                if (row(Icon::Move, "Move", "M")) toolbar_run("move");
                if (row(Icon::Mirror, "Mirror", nullptr)) toolbar_run("mirror");
                if (row(Icon::Pattern, "Pattern", nullptr)) toolbar_run("array");
                if (sel_.size() >= 2 && row(Icon::Union, "Join bodies", "U")) toolbar_run("union");
                if (sel_.size() >= 2 && row(Icon::Subtract, "Cut bodies", nullptr)) toolbar_run("subtract");
                if (row(Icon::Split, "Split", nullptr)) toolbar_run("split");
                sep();
                if (row(Icon::Discard, "Delete", "Del")) toolbar_run("delete");
            } else {
                if (row(Icon::Sketch, "Sketch", "Q")) toolbar_run("sketch");
                if (row(Icon::Box, "Box", "Shift+B")) toolbar_run("box");
                if (row(Icon::Cylinder, "Cylinder", nullptr)) toolbar_run("cylinder");
                if (row(Icon::Curve, "Curve", "Shift+C")) toolbar_run("curve");
            }
            if (!cad_last_command_.empty()) {
                sep();
                const std::string label = "Repeat " + cad_last_command_;
                if (row(Icon::Next, label.c_str(), "Enter")) toolbar_run(cad_last_command_);
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

// The prompt: what the running command wants (ink), or the last result
// (muted), fading four seconds after the command ends. False: nothing to say.
bool App::prompt_line(std::string* text, float* alpha, bool* running) {
    const double now = ImGui::GetTime();
    if (hint_ != hint_last_) {
        hint_last_ = hint_;
        hint_t0_ = now;
    }
    if (hint_.empty()) return false;
    *running = cmd_ != Cmd::None || sketch_active_;
    const double age = now - hint_t0_;
    *alpha = 1.0f;
    if (!*running) {
        if (age > 4.0) return false;
        if (age > 3.2) *alpha = (float)((4.0 - age) / 0.8);
    }
    *text = hint_;
    return true;
}

} // namespace photon
