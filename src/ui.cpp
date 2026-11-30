#include "ui.hpp"

#include "hdri.hpp"
#include "materials.hpp"
#include "theme.hpp"
#include "vk_util.hpp"

#include <GLFW/glfw3.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <functional>

namespace photon {

namespace {
void check_vk(VkResult r) {
    if (r != VK_SUCCESS)
        std::fprintf(stderr, "[carbon] ImGui Vulkan error %d\n", (int)r);
}

// First font file that exists from a candidate list (system font sets differ).
const char* first_font(std::initializer_list<const char*> candidates) {
    for (const char* p : candidates)
        if (FILE* f = std::fopen(p, "rb")) {
            std::fclose(f);
            return p;
        }
    return nullptr;
}
} // namespace

void Ui::init(VkContext& ctx, GLFWwindow* window) {
    device_ = ctx.device();

    // Sized for the font atlas + one thumbnail per HDRI in a LARGE library —
    // running out corrupts every binding after it (garbled text was the tell).
    VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 512},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 64},
        {VK_DESCRIPTOR_TYPE_SAMPLER, 64},
    };
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pci.maxSets = 512;
    pci.poolSizeCount = (uint32_t)(sizeof(sizes) / sizeof(sizes[0]));
    pci.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(device_, &pci, nullptr, &pool_));

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    // NO keyboard nav: every key belongs to the viewport (shortcuts).

    float xs = 1.0f, ys = 1.0f;
    glfwGetWindowContentScale(window, &xs, &ys);
    dpi_ = (xs > 0.1f) ? xs : 1.0f;

    ImFontConfig fcfg;
    fcfg.OversampleH = 2;
    fcfg.OversampleV = 2;
    fcfg.PixelSnapH = true;

    // Numeric instruments retain a mono face; menus and properties use a
    // legible system sans face with a portable fallback.
    const char* mono = first_font({
        "/usr/share/fonts/TTF/JetBrainsMonoNLNerdFontMono-Regular.ttf",
        "/usr/share/fonts/TTF/JetBrainsMonoNerdFontMono-Regular.ttf",
        "/usr/share/fonts/TTF/JetBrainsMono-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
    });
    if (mono) {
        font_mono_ = io.Fonts->AddFontFromFileTTF(mono, 14.0f * dpi_, &fcfg);
        font_big_ = io.Fonts->AddFontFromFileTTF(mono, 24.0f * dpi_, &fcfg);
    }
    if (!font_mono_) font_mono_ = io.Fonts->AddFontDefault();
    if (!font_big_) font_big_ = font_mono_;
    const char* sans = first_font({
        "/usr/share/fonts/inter/InterVariable.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
    });
    ImFont* interface_font = sans ? io.Fonts->AddFontFromFileTTF(sans, 14.0f * dpi_, &fcfg) : nullptr;
    io.FontDefault = interface_font ? interface_font : font_mono_;
    io.FontGlobalScale = 1.0f / dpi_;

    apply_theme();

    ImGui_ImplGlfw_InitForVulkan(window, /*install_callbacks=*/true);

    VkFormat color_format = ctx.color_format();
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &color_format;

    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = VK_API_VERSION_1_3;
    info.Instance = ctx.instance();
    info.PhysicalDevice = ctx.physical_device();
    info.Device = device_;
    info.QueueFamily = ctx.graphics_queue_family();
    info.Queue = ctx.graphics_queue();
    info.DescriptorPool = pool_;
    info.MinImageCount = VkContext::FRAMES_IN_FLIGHT;
    info.ImageCount = ctx.swapchain_image_count();
    info.UseDynamicRendering = true;
    info.PipelineInfoMain.PipelineRenderingCreateInfo = rendering;
    info.CheckVkResultFn = check_vk;
    ImGui_ImplVulkan_Init(&info);

    inited_ = true;
}

void Ui::apply_theme() {
    using namespace theme;
    ImGuiStyle& st = ImGui::GetStyle();

    // Flat, solid, near-black. Small radii, no borders around controls: a
    // control is a value step on the panel, not an outlined box.
    st.WindowRounding = 4.0f;
    st.ChildRounding = 3.0f;
    st.FrameRounding = 3.0f;
    st.GrabRounding = 3.0f;
    st.PopupRounding = 4.0f;
    st.TabRounding = 3.0f;
    st.ScrollbarRounding = 3.0f;

    st.WindowBorderSize = 0.0f;
    st.ChildBorderSize = 0.0f;
    st.FrameBorderSize = 0.0f;
    st.PopupBorderSize = 1.0f;
    st.TabBorderSize = 0.0f;

    st.WindowPadding = ImVec2(8, 6);
    st.FramePadding = ImVec2(7, 3);
    st.ItemSpacing = ImVec2(6, 4);
    st.ItemInnerSpacing = ImVec2(5, 4);
    st.ScrollbarSize = 8.0f;
    st.GrabMinSize = 8.0f;
    st.DisabledAlpha = 0.38f;

    const ImVec4 orange = lin(ORANGE);
    const ImVec4 transp(0, 0, 0, 0);
    auto ink_a = [](float a) { ImVec4 v = lin(INK); v.w = a; return v; };

    // Orange appears ONLY where something is SELECTED (plus the view cube).
    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = lin(INK);
    c[ImGuiCol_TextDisabled] = lin(MUTE);
    c[ImGuiCol_TextSelectedBg] = ImVec4(orange.x, orange.y, orange.z, 0.25f);
    c[ImGuiCol_WindowBg] = lin(BG_PANEL);
    c[ImGuiCol_ChildBg] = transp;
    c[ImGuiCol_PopupBg] = lin(BG_WELL);
    c[ImGuiCol_MenuBarBg] = lin(BG_WELL);
    c[ImGuiCol_FrameBg] = lin(BG_CANVAS);          // input wells sink
    c[ImGuiCol_FrameBgHovered] = lin(BG_RAISED);
    c[ImGuiCol_FrameBgActive] = lin(BG_HOVER);
    c[ImGuiCol_Button] = lin(BG_RAISED);           // flat solid buttons
    c[ImGuiCol_ButtonHovered] = lin(BG_HOVER);
    c[ImGuiCol_ButtonActive] = ink_a(0.16f);
    c[ImGuiCol_Header] = transp;
    c[ImGuiCol_HeaderHovered] = ink_a(0.05f);
    c[ImGuiCol_HeaderActive] = ink_a(0.09f);
    c[ImGuiCol_TitleBg] = lin(BG_PANEL);
    c[ImGuiCol_TitleBgActive] = lin(BG_PANEL);
    c[ImGuiCol_Border] = lin(HAIRLINE);
    c[ImGuiCol_BorderShadow] = transp;
    c[ImGuiCol_Separator] = lin(HAIRLINE);
    c[ImGuiCol_SeparatorHovered] = lin(MUTE);
    c[ImGuiCol_SeparatorActive] = lin(INK);
    c[ImGuiCol_CheckMark] = lin(INK);
    c[ImGuiCol_SliderGrab] = lin(INK);             // instruments draw in ink, not accent
    c[ImGuiCol_SliderGrabActive] = lin(INK);
    c[ImGuiCol_ScrollbarBg] = transp;
    c[ImGuiCol_ScrollbarGrab] = lin(BG_HOVER);
    c[ImGuiCol_ScrollbarGrabHovered] = lin(MUTE);
    c[ImGuiCol_ScrollbarGrabActive] = lin(INK);
    c[ImGuiCol_Tab] = transp;
    c[ImGuiCol_TabHovered] = lin(BG_HOVER);
    c[ImGuiCol_TabActive] = lin(BG_RAISED);
    c[ImGuiCol_TableHeaderBg] = lin(BG_RAISED);
    c[ImGuiCol_TableBorderLight] = lin(HAIRLINE);
    c[ImGuiCol_TableBorderStrong] = lin(HAIRLINE);
    c[ImGuiCol_TableRowBgAlt] = ink_a(0.025f);
    c[ImGuiCol_NavHighlight] = transp;
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.55f);
}

bool Ui::segment(const char* label, bool active, const ImVec2& size,
                 const theme::C* active_ink) {
    using namespace theme;
    ImGui::PushStyleColor(ImGuiCol_Button, active ? lin(BG_HOVER) : ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, lin(active ? BG_HOVER : BG_RAISED));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, lin(BG_HOVER));
    ImGui::PushStyleColor(ImGuiCol_Text, active ? lin(active_ink ? *active_ink : INK) : lin(MUTE));
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return clicked;
}

void Ui::begin_frame() {
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
    // Tab belongs to Carbon (OBJ -> PNT -> EDG -> FACE, extrude modes). ImGui's
    // basic tabbing would otherwise jump into the next text field of whatever
    // panel was clicked last and swallow the keys that follow.
    ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, true);
}

void Ui::end_frame(VkCommandBuffer cmd) {
    ImGui::PopItemFlag();
    ImGui::Render();
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
}

namespace {

// All-caps label with faux letter-spacing (ImGui has no tracking; a hair of
// extra advance per glyph reads as the OP-1's 0.12em label style).
void tracked_text(ImDrawList* dl, ImVec2 pos, ImU32 col, const char* txt, float extra = 1.5f) {
    ImFont* f = ImGui::GetFont();
    float size = ImGui::GetFontSize();
    char one[2] = {0, 0};
    float x = pos.x;
    for (const char* p = txt; *p; ++p) {
        one[0] = *p;
        dl->AddText(f, size, ImVec2(x, pos.y), col, one);
        x += f->CalcTextSizeA(size, FLT_MAX, 0.0f, one).x + extra;
    }
}

float tracked_width(const char* txt, float extra = 1.5f) {
    ImFont* f = ImGui::GetFont();
    float size = ImGui::GetFontSize();
    char one[2] = {0, 0};
    float x = 0.0f;
    for (const char* p = txt; *p; ++p) {
        one[0] = *p;
        x += f->CalcTextSizeA(size, FLT_MAX, 0.0f, one).x + extra;
    }
    return x;
}

} // namespace

// Horizontal height grip under a panel: drag to resize, right-click to reset
// to the automatic height. current = the height in effect this frame, so the
// first drag starts from what you see, not from zero.
static void height_grip(const char* id, float* h, float current, float minv, float maxv) {
    using namespace theme;
    ImGui::PushID(id);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float w = ImGui::GetContentRegionAvail().x;
    ImGui::InvisibleButton("##hgrip", ImVec2(std::max(w, 40.0f), 7.0f));
    bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
    if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float cx = p.x + w * 0.5f, cy = p.y + 3.0f;
    dl->AddLine(ImVec2(cx - 14.0f, cy), ImVec2(cx + 14.0f, cy),
                u32(hot ? MUTE : BG_RAISED), hot ? 2.0f : 1.0f);
    if (ImGui::IsItemActive()) {
        float d = ImGui::GetIO().MouseDelta.y;
        if (d != 0.0f) *h = std::clamp((*h > 0.0f ? *h : current) + d, minv, maxv);
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) *h = 0.0f; // back to auto
    ImGui::PopID();
}

bool Ui::knob(const char* label, float* v, float vmin, float vmax, theme::C col,
              const char* fmt, bool wrap, float reset_to) {
    using namespace theme;
    const float size = 46.0f;
    ImGui::PushID(label);
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##knob", ImVec2(size, size + 30.0f));
    bool active = ImGui::IsItemActive();
    bool changed = false;
    if (reset_to < 1e8f && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        *v = reset_to; // right-click: back to the default
        changed = true;
    }
    if (active) {
        float dy = ImGui::GetIO().MouseDelta.y;
        if (dy != 0.0f) {
            float range = vmax - vmin;
            *v -= dy * range / 220.0f; // full sweep ~ one sidebar height of drag
            if (wrap) {
                while (*v < vmin) *v += range;
                while (*v >= vmax) *v -= range;
            } else {
                *v = std::clamp(*v, vmin, vmax);
            }
            changed = true;
        }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 c2(p.x + size * 0.5f, p.y + size * 0.5f);
    const float tick_r = size * 0.5f;
    const float dash = 6.0f;
    // Four cardinal tick dashes (the cluster screen's muted crosses).
    ImU32 tick = u32(BG_HOVER);
    dl->AddLine(ImVec2(c2.x, c2.y - tick_r), ImVec2(c2.x, c2.y - tick_r + dash), tick, 1.0f);
    dl->AddLine(ImVec2(c2.x, c2.y + tick_r - dash), ImVec2(c2.x, c2.y + tick_r), tick, 1.0f);
    dl->AddLine(ImVec2(c2.x - tick_r, c2.y), ImVec2(c2.x - tick_r + dash, c2.y), tick, 1.0f);
    dl->AddLine(ImVec2(c2.x + tick_r - dash, c2.y), ImVec2(c2.x + tick_r, c2.y), tick, 1.0f);

    // Needle from the dot: 12 o'clock = vmin, clockwise. Wrapping knobs sweep
    // the full circle; bounded ones get the classic 270-degree pot throw.
    float t = (vmax > vmin) ? (*v - vmin) / (vmax - vmin) : 0.0f;
    float ang = wrap ? (t * 6.2831853f - 1.5707963f)
                     : ((t * 1.5f + 0.75f) * 3.14159265f - 1.5707963f);
    ImVec2 dir(std::cos(ang), std::sin(ang));
    ImU32 kc = u32(active ? ORANGE : col);
    dl->AddCircleFilled(c2, 3.5f, kc);
    dl->AddLine(c2, ImVec2(c2.x + dir.x * (tick_r - 8.0f), c2.y + dir.y * (tick_r - 8.0f)),
                kc, 1.6f);

    // Label + value beneath, mono caps.
    char buf[32];
    std::snprintf(buf, sizeof(buf), fmt, *v);
    ImVec2 ls = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(c2.x - ls.x * 0.5f, p.y + size + 2.0f), u32(MUTE), label);
    ImVec2 vs = ImGui::CalcTextSize(buf);
    dl->AddText(ImVec2(c2.x - vs.x * 0.5f, p.y + size + 16.0f), kc, buf);
    ImGui::PopID();
    return changed;
}

namespace {
// The modeling tool roster: label, tooltip, action. Order MUST match
// ToolIconKind (tool_icon's `kind` = index into this table).
struct ToolDef { const char* l; const char* tip; SidebarAction a; };
const ToolDef kTools[] = {
    {"LINE", "SKETCH LINE / POLYLINE (L)", SidebarAction::SkLine},
    {"RECT", "SKETCH RECTANGLE (B)", SidebarAction::SkRect},
    {"CIRC", "SKETCH CIRCLE (K)", SidebarAction::SkCircle},
    {"SLOT", "SKETCH SLOT (T)", SidebarAction::SkSlot},
    {"ARC", "SKETCH ARC — CONTINUES POLYLINE (A)", SidebarAction::SkArc},
    {"OFFS", "OFFSET PROFILE (ALT+O)", SidebarAction::SkOffset},
    {"TRIM", "TRIM — LAST LOOP CUTS THE OTHERS (ALT+T)", SidebarAction::SkTrim},
    {"EXTR", "EXTRUDE PROFILE, +ADD / −CUT (E)", SidebarAction::Extrude},
    {"PUSH", "PUSH/PULL FACE (P)", SidebarAction::PushPull},
    {"HOLE", "HOLE — DRILL ON FACE (D)", SidebarAction::Hole},
    {"INSET", "INSET / POCKET / BOSS (I)", SidebarAction::Inset},
    {"CHMF", "CHAMFER EDGES (X)", SidebarAction::Chamfer},
    {"UNION", "BOOLEAN UNION (U)", SidebarAction::BoolUnion},
    {"SUB", "BOOLEAN SUBTRACT (ALT+U)", SidebarAction::BoolSubtract},
    {"INTER", "BOOLEAN INTERSECT (ALT+I)", SidebarAction::BoolIntersect},
    {"MIRR", "MIRROR ACROSS A FACE (ALT+M)", SidebarAction::Mirror},
    {"SPLIT", "SPLIT WITH A FACE PLANE (V)", SidebarAction::Split},
    {"ARRAY", "LINEAR ARRAY (ALT+P)", SidebarAction::LinPattern},
    {"POLAR", "POLAR ARRAY, WORLD Z (ALT+C)", SidebarAction::CircPattern},
};
constexpr int kToolCount = (int)(sizeof(kTools) / sizeof(kTools[0]));
} // namespace

void Ui::material_controls(SidebarState& s) {
    using namespace theme;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // Materials — fixed presets only, by design (materials.hpp). A swatch of
    // the albedo + the name per button; no parameters, nothing to tweak.
    // Applies to the selection (face/object mode), or everything if none.
    if (ImGui::CollapsingHeader("MATERIAL", ImGuiTreeNodeFlags_DefaultOpen)) {
        float mat_auto = (float)((kMaterialCount + 1) / 2) *
                             (ImGui::GetFrameHeight() + 4.0f) + 4.0f;
        float mh = (s.panel_mat_h && *s.panel_mat_h > 0.0f)
                       ? std::clamp(*s.panel_mat_h, 40.0f, 400.0f)
                       : mat_auto;
        ImGui::BeginChild("##matgrid", ImVec2(0, mh), ImGuiChildFlags_None);
        float bw = (ImGui::GetContentRegionAvail().x - 4.0f) / 2.0f;
        for (int i = 0; i < kMaterialCount; ++i) {
            if (i % 2) ImGui::SameLine(0, 4.0f);
            ImGui::PushID(2000 + i);
            ImVec2 p = ImGui::GetCursorScreenPos();
            if (ImGui::Button("##mat", ImVec2(bw, 0))) s.clicked_material = i;
            // Dragging a swatch toward the viewport paints the object under
            // the cursor on release (the app resolves the drop).
            if (ImGui::IsItemActive() &&
                ImGui::IsMouseDragging(ImGuiMouseButton_Left, 6.0f))
                s.drag_material = i;
            ImVec2 bs = ImGui::GetItemRectSize();
            const glm::vec3& a = kMaterials[i].albedo;
            ImU32 sw = ImGui::ColorConvertFloat4ToU32(
                ImVec4(srgb_to_linear(a.x), srgb_to_linear(a.y), srgb_to_linear(a.z), 1.0f));
            float my = p.y + bs.y * 0.5f;
            dl->AddRectFilled(ImVec2(p.x + 6, my - 4), ImVec2(p.x + 14, my + 4), sw);
            dl->AddText(ImVec2(p.x + 19, p.y + (bs.y - ImGui::GetFontSize()) * 0.5f),
                        u32(MUTE), kMaterials[i].name);
            ImGui::PopID();
        }
        ImGui::EndChild();
        if (s.panel_mat_h) height_grip("mat", s.panel_mat_h, mh, 40.0f, 400.0f);
    }
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::Separator();


}

void Ui::sidebar(SidebarState& s, bool* open, float* width_px) {
    const std::vector<uint32_t> empty_selection;
    const int reveal_id = selection_reveal_.update(s.file_name,
        s.selected_solids ? *s.selected_solids : empty_selection, s.selection_epoch);
    std::string reveal_group;
    bool reveal = false;
    for (const auto& row : s.solids) if ((int)row.id == reveal_id) {
        reveal = true; reveal_group = row.group; break;
    }
    if (reveal) *open = true;

    using namespace theme;
    ImGuiIO& io = ImGui::GetIO();
    if (!*open) {
        sidebar_w_ = 0.0f;
        // Collapsed: a tiny reopen tab hugging the window's left edge — the one
        // piece of chrome that never hides, so the sidebar is always one click
        // away (H toggles the same flag).
        const float tw = 16.0f, th = 48.0f;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1, 1));
        ImGui::SetNextWindowPos(ImVec2(0, (io.DisplaySize.y - th) * 0.5f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(tw, th), ImGuiCond_Always);
        ImGui::Begin("##sidebartab", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                         ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                         ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoFocusOnAppearing);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetWindowPos();
        dl->AddRectFilled(p, ImVec2(p.x + tw, p.y + th), u32(BG_PANEL), 3.0f, ImDrawFlags_RoundCornersRight);
        ImVec2 gs = ImGui::CalcTextSize(">");
        dl->AddText(ImVec2(p.x + (tw - gs.x) * 0.5f, p.y + (th - gs.y) * 0.5f), u32(MUTE), ">");
        ImGui::SetCursorScreenPos(p);
        if (ImGui::InvisibleButton("##opentab", ImVec2(tw, th))) *open = true;
        ImGui::End();
        ImGui::PopStyleVar();
        return;
    }
    if (*width_px <= 0.0f)
        *width_px = std::min(300.0f, 0.35f * io.DisplaySize.x); // first run default
    *width_px = std::clamp(*width_px, 220.0f, io.DisplaySize.x * 0.5f);
    const float W = *width_px;
    sidebar_w_ = W;
    ImGui::SetNextWindowPos(ImVec2(0, menu_h_), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(W, io.DisplaySize.y - menu_h_), ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, lin(BG_PANEL));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::Begin("##sidebar", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddLine(ImVec2(W - 0.5f, menu_h_), ImVec2(W - 0.5f, io.DisplaySize.y),
                u32(HAIRLINE), 1.0f);

    // Collapse chevron, floating top-right (the menu bar owns the branding).
    {
        ImVec2 keep = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(W - 26.0f, menu_h_ + 6.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, lin(MUTE));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        if (ImGui::Button("<", ImVec2(18, 18))) *open = false;
        ImGui::PopStyleColor(2);
        ImGui::SetCursorScreenPos(keep);
    }

    // FRAME — the aluminum-rail construction workspace (ALUFRAME.md) leads
    // the sidebar: Carbon is first a rail builder, then a mesh editor.
    // Rails/brackets/mounts are parametric records; the BOM is always live.
    if (s.alu_available && ImGui::CollapsingHeader("FRAME", ImGuiTreeNodeFlags_DefaultOpen)) {
        // Four verbs in one row when the sidebar is wide enough for the
        // words, two rows of two when it is not; labels never truncate.
        const float avail = ImGui::GetContentRegionAvail().x;
        const int per_row = avail < 300.0f ? 2 : 4;
        const float bw = (avail - (per_row - 1) * 4.0f) / per_row;
        struct FB { const char* l; const char* tip; SidebarAction a; };
        const FB fbs[4] = {
            {"RAIL", "PLACE RAILS IN A RUN / RE-LENGTH THE SELECTED RAIL (W)", SidebarAction::FrRail},
            {"BRACKET", "ANGLE BRACKETS ON OPEN JOINTS (J)", SidebarAction::FrBracket},
            {"MOUNT", "MOUNT A PART'S HOLE ON A T-SLOT (N)", SidebarAction::FrMount},
            {"GAP", "SET THE CLEAR GAP BETWEEN TWO SELECTED PARALLEL RAILS (ALT+D)", SidebarAction::FrGap},
        };
        for (int i = 0; i < 4; ++i) {
            if (i % per_row) ImGui::SameLine(0, 4.0f);
            if (ImGui::Button(fbs[i].l, ImVec2(bw, 0))) s.action = fbs[i].a;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s", fbs[i].tip);
        }
        // Connector palette: one word per kind, placed by clicking a rail end
        // (or an open joint for the angle set). Kinds the catalog lacks for
        // the active line are disabled, never hidden.
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("CONNECT");
            struct CK { const char* l; const char* kind; const char* tip; };
            const CK cks[4] = {
                {"ANGLE", "angle-set", "ANGLE BRACKET SET: CLICK AN OPEN JOINT, OR ENTER FOR THE NEWEST"},
                {"CUBE", "cube", "CUBE CONNECTOR: CLICK A RAIL END"},
                {"CAP", "cap", "END CAP: CLICK A RAIL END"},
                {"FOOT", "foot", "LEVELING FOOT: CLICK THE BOTTOM END OF A POST"},
            };
            const float label_w = ImGui::GetItemRectSize().x;
            const bool inline_label = avail >= 300.0f;
            const float cw = inline_label
                                 ? (avail - label_w - 6.0f - 3 * 2.0f) / 4.0f
                                 : (avail - 4.0f) / 2.0f;
            for (int i = 0; i < 4; ++i) {
                if (inline_label) ImGui::SameLine(0, i == 0 ? 6.0f : 2.0f);
                else if (i % 2) ImGui::SameLine(0, 4.0f);
                ImGui::BeginDisabled(!s.connector_kinds[i]);
                if (ImGui::Button(cks[i].l, ImVec2(cw, 0))) {
                    s.action = SidebarAction::FrConnect;
                    s.connector_kind = cks[i].kind;
                }
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", s.connector_kinds[i] ? cks[i].tip
                                                                 : "NOT IN THE CATALOG FOR THIS PROFILE LINE");
            }
        }
        // Active profile: one cycle button, no dropdown ceremony.
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("PROFILE");
        ImGui::SameLine();
        {
            std::string name = s.alu_profile;
            if (name.rfind("Profile ", 0) == 0 || name.rfind("PROFILE ", 0) == 0) name.erase(0, 8);
            if (ImGui::Button(name.c_str(), ImVec2(-1, 0))) s.action = SidebarAction::FrCycleProfile;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("CLICK TO CYCLE THE RAIL PROFILE");
        }
        if (s.alu_rails + s.alu_brackets + s.alu_mounts + s.alu_parts > 0) {
            ImGui::PushStyleColor(ImGuiCol_Text, lin(MUTE));
            if (s.alu_parts)
                ImGui::Text("%d RAILS / %d COMPONENTS", s.alu_rails, s.alu_parts);
            else ImGui::Text("%d RAILS \xC2\xB7 %d BRACKETS \xC2\xB7 %d MOUNTS", s.alu_rails,
                            s.alu_brackets, s.alu_mounts);
            if (s.alu_open_joints > 0 && !s.alu_parts) {
                ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Text, lin(ORANGE));
                ImGui::Text("\xC2\xB7 %d OPEN", s.alu_open_joints);
                ImGui::PopStyleColor();
            }
            if (!s.alu_bom_line.empty())
                ImGui::TextUnformatted(s.alu_bom_line.c_str());
            if (s.alu_parts) ImGui::TextWrapped("BOM EXPORT COUNTS FRAME RECORDS; IMPORTED COMPONENTS ARE SEPARATE.");
            ImGui::PopStyleColor();
            if (ImGui::Button("EXPORT BOM (CSV + MD)", ImVec2(-1, 0)))
                s.action = SidebarAction::FrExportBom;
        }
        ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::Separator();

    // Object tree (toggleable panel). A bound assembly shows its component
    // tree in the same place; the app owns those rows.
    if (s.tree_panel) {
        if (ImGui::CollapsingHeader((s.tree_title + "###treepanel").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
            float h = std::clamp((float)std::max(s.tree_rows, 1) * ImGui::GetTextLineHeightWithSpacing() + 8.0f,
                                 60.0f, io.DisplaySize.y * 0.58f);
            if (s.panel_obj_h && *s.panel_obj_h > 0.0f)
                h = std::clamp(*s.panel_obj_h, 60.0f, io.DisplaySize.y * 0.7f);
            ImGui::BeginChild("##comptree", ImVec2(0, h), ImGuiChildFlags_None);
            s.tree_panel();
            ImGui::EndChild();
            if (s.panel_obj_h)
                height_grip("obj", s.panel_obj_h, h, 60.0f, io.DisplaySize.y * 0.7f);
        }
    } else {
    if (reveal) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
    if (ImGui::CollapsingHeader("OBJECTS", ImGuiTreeNodeFlags_DefaultOpen)) {
        // Size to the rows (objects + folders) so an empty document does not
        // leave a well of nothing; the grip below still overrides.
        size_t rows = s.solids.size();
        {
            std::set<std::string> folders;
            for (const auto& row : s.solids) {
                size_t start = 0;
                while (start < row.group.size()) {
                    size_t end = row.group.find('/', start);
                    folders.insert(row.group.substr(0, end));
                    if (end == std::string::npos) break;
                    start = end + 1;
                }
            }
            rows += folders.size();
        }
        float h = std::clamp((float)std::max<size_t>(rows, 1) * ImGui::GetTextLineHeightWithSpacing() + 8.0f,
                             40.0f, 240.0f);
        if (s.panel_obj_h && *s.panel_obj_h > 0.0f)
            h = std::clamp(*s.panel_obj_h, 60.0f, io.DisplaySize.y * 0.7f);
        ImGui::BeginChild("##objtree", ImVec2(0, h), ImGuiChildFlags_None);
        auto draw_row = [&](const SolidRow& row) {
            bool selected = false;
            if (s.selected_solids)
                for (uint32_t id : *s.selected_solids)
                    if (id == row.id) selected = true;
            ImGui::PushID((int)row.id);
            // Tiny isometric wire cube before the row (drawn over the indent).
            {
                ImVec2 gp = ImGui::GetCursorScreenPos();
                ImDrawList* gdl = ImGui::GetWindowDrawList();
                float s2 = 4.0f;
                ImVec2 ctr(gp.x + 6.0f, gp.y + ImGui::GetTextLineHeight() * 0.55f);
                ImU32 gc = u32(selected ? ORANGE : MUTE);
                ImVec2 top(ctr.x, ctr.y - s2 * 1.2f), bot(ctr.x, ctr.y + s2 * 1.2f);
                ImVec2 l0(ctr.x - s2, ctr.y - s2 * 0.5f), l1(ctr.x - s2, ctr.y + s2 * 0.6f);
                ImVec2 r0(ctr.x + s2, ctr.y - s2 * 0.5f), r1(ctr.x + s2, ctr.y + s2 * 0.6f);
                gdl->AddLine(top, l0, gc, 1.0f);
                gdl->AddLine(top, r0, gc, 1.0f);
                gdl->AddLine(l0, ImVec2(ctr.x, ctr.y + 0.2f), gc, 1.0f);
                gdl->AddLine(r0, ImVec2(ctr.x, ctr.y + 0.2f), gc, 1.0f);
                gdl->AddLine(l0, l1, gc, 1.0f);
                gdl->AddLine(r0, r1, gc, 1.0f);
                gdl->AddLine(ImVec2(ctr.x, ctr.y + 0.2f), bot, gc, 1.0f);
                gdl->AddLine(l1, bot, gc, 1.0f);
                gdl->AddLine(r1, bot, gc, 1.0f);
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 16.0f);
            }
            ImGui::PushStyleColor(ImGuiCol_Text,
                                  selected ? lin(ORANGE) : (row.visible ? lin(INK) : lin(MUTE)));
            float row_w = ImGui::GetContentRegionAvail().x;
            if (ImGui::Selectable(row.label.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick,
                                  ImVec2(row_w - 64.0f, 0))) {
                s.clicked_solid = (int)row.id;
                s.clicked_shift = io.KeyShift;
            }
            ImGui::PopStyleColor();
            if (reveal && (int)row.id == reveal_id) ImGui::SetScrollHereY(0.5f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", row.label.c_str());
            // Eye + lock toggles, then the tri count, right-aligned.
            ImGui::SameLine(ImGui::GetContentRegionMax().x - 60.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, row.visible ? lin(INK) : lin(MUTE));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
            if (ImGui::SmallButton(row.visible ? "O" : "-"))
                s.toggled_visible = (int)row.id;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(row.visible ? "hide" : "show");
            ImGui::PopStyleColor(2);
            ImGui::SameLine(0, 2.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, row.locked ? lin(ORANGE) : lin(MUTE));
            ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
            if (ImGui::SmallButton(row.locked ? "L" : "l"))
                s.toggled_locked = (int)row.id;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip(row.locked ? "unlock" : "lock");
            ImGui::PopStyleColor(2);
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%u", row.tris);
            ImVec2 ts = ImGui::CalcTextSize(buf);
            ImGui::SameLine(ImGui::GetContentRegionMax().x - ts.x - 2);
            ImGui::TextDisabled("%s", buf);
            ImGui::PopID();
        };
        struct Folder {
            std::map<std::string, Folder> children;
            std::vector<const SolidRow*> rows;
        } root;
        for (const auto& row : s.solids) {
            Folder* folder = &root;
            size_t start = 0;
            while (start < row.group.size()) {
                size_t end = row.group.find('/', start);
                folder = &folder->children[row.group.substr(start, end - start)];
                if (end == std::string::npos) break;
                start = end + 1;
            }
            folder->rows.push_back(&row);
        }
        std::function<void(const Folder&, const std::string&)> draw_folder;
        draw_folder = [&](const Folder& folder, const std::string& parent) {
            for (const auto& [name, child] : folder.children) {
                const std::string path = parent.empty() ? name : parent + "/" + name;
                ImGui::PushID(path.c_str());
                if (reveal && SelectionReveal::contains(path, reveal_group))
                    ImGui::SetNextItemOpen(true, ImGuiCond_Always);
                const bool open = ImGui::TreeNodeEx("##folder", ImGuiTreeNodeFlags_SpanAvailWidth,
                                                   "%s", name.c_str());
                if (ImGui::BeginPopupContextItem("folder-actions")) {
                    if (ImGui::MenuItem("SHOW / HIDE GROUP")) s.toggled_group = path;
                    ImGui::EndPopup();
                }
                if (open) { draw_folder(child, path); ImGui::TreePop(); }
                ImGui::PopID();
            }
            for (const auto* row : folder.rows) draw_row(*row);
        };
        draw_folder(root, "");
        ImGui::EndChild();
        if (s.panel_obj_h)
            height_grip("obj", s.panel_obj_h, h, 60.0f, io.DisplaySize.y * 0.7f);
    }
    }
    ImGui::Separator();

    // Tool grid — every modeling tool as a wireframe-cube diagram (the tool
    // applied to a cube). kTools order matches ToolIconKind; kind = index.
    if (ImGui::CollapsingHeader("TOOLS", ImGuiTreeNodeFlags_DefaultOpen)) {
        const float avail = ImGui::GetContentRegionAvail().x;
        const float tile = ImGui::GetFontSize() * 3.8f;
        const int per_row = std::clamp((int)(avail / tile + 0.5f), 5, 8);
        const float bw =
            std::min((avail - (float)(per_row - 1) * 4.0f) / (float)per_row,
                     ImGui::GetFontSize() * 4.0f);
        for (int i = 0; i < kToolCount; ++i) {
            if (i % per_row) ImGui::SameLine(0, 4.0f);
            if (tool_icon(kTools[i].l, kTools[i].tip, i, bw)) s.action = kTools[i].a;
        }
        ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::Separator();

    // Embedded item24 catalog: bounded SQLite pages, never a full in-memory
    // inventory. Native Solid Edge assets remain discoverable but only rows
    // with a ready STEP can be inserted in this Linux build.
    if (ImGui::CollapsingHeader("COMPONENTS · ITEM")) {
        if (s.item_query && s.item_query_capacity > 0) {
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::InputTextWithHint("##item-search", "SEARCH SKU / NAME...",
                                         s.item_query, s.item_query_capacity))
                s.item_filters_changed = true;
        }
        if (s.item_category) {
            const int max_category = (int)s.item_categories.size();
            *s.item_category = std::clamp(*s.item_category, 0, max_category);
            const char* preview = *s.item_category == 0
                                      ? "ALL CATEGORIES"
                                      : s.item_categories[(size_t)*s.item_category - 1].c_str();
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##item-category", preview)) {
                if (ImGui::Selectable("ALL CATEGORIES", *s.item_category == 0)) {
                    *s.item_category = 0;
                    s.item_filters_changed = true;
                }
                for (int i = 0; i < max_category; ++i) {
                    const bool selected = *s.item_category == i + 1;
                    if (ImGui::Selectable(s.item_categories[(size_t)i].c_str(), selected)) {
                        *s.item_category = i + 1;
                        s.item_filters_changed = true;
                    }
                }
                ImGui::EndCombo();
            }
        }
        if (s.item_ready_only) {
            if (ImGui::Checkbox("READY CAD ONLY", s.item_ready_only))
                s.item_filters_changed = true;
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("STEP THAT CARBON CAN INSERT NOW; NATIVE .PAR/.ASM STAY LISTED");
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("REFRESH")) s.action = SidebarAction::ItemRefresh;

        if (!s.item_catalog_available) {
            ImGui::PushStyleColor(ImGuiCol_Text, lin(MUTE));
            ImGui::TextWrapped("%s", s.item_catalog_status.empty()
                                         ? "ITEM CATALOG INDEX NOT FOUND"
                                         : s.item_catalog_status.c_str());
            ImGui::PopStyleColor();
        } else {
            ImGui::BeginChild("##item-results", ImVec2(0, 200.0f), ImGuiChildFlags_None);
            for (int i = 0; i < (int)s.item_rows.size(); ++i) {
                const ComponentRow& row = s.item_rows[(size_t)i];
                const bool selected = row.definition_id == s.item_selected;
                ImGui::PushID(i);
                ImGui::PushStyleColor(ImGuiCol_Text, selected ? lin(ORANGE) : lin(INK));
                if (ImGui::Selectable(row.name.c_str(), selected,
                                      ImGuiSelectableFlags_AllowDoubleClick)) {
                    s.clicked_item = i;
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
                        row.ready_asset_count > 0)
                        s.action = SidebarAction::ItemInsert;
                }
                ImGui::PopStyleColor();
                if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                    ImGui::SetDragDropPayload("CARBON_ITEM24_PART",
                                              row.definition_id.c_str(),
                                              row.definition_id.size() + 1);
                    ImGui::TextUnformatted(row.name.c_str());
                    ImGui::TextDisabled("%s", row.part_number.c_str());
                    ImGui::EndDragDropSource();
                }
                ImGui::PushStyleColor(ImGuiCol_Text,
                                      row.ready_asset_count > 0 ? lin(GREEN) : lin(MUTE));
                ImGui::Text("%s · %s%s%s",
                            row.part_number.empty() ? "NO SKU" : row.part_number.c_str(),
                            row.category.c_str(),
                            row.ready_asset_count > 0 ? " · READY" : " · NATIVE CAD",
                            row.ambiguous ? " · CHECK ID" : "");
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                    ImGui::SetTooltip("%d CAD ASSET(S), %d READY FOR DIRECT IMPORT",
                                      row.asset_count, row.ready_asset_count);
                ImGui::Separator();
                ImGui::PopID();
            }
            if (s.item_rows.empty()) ImGui::TextDisabled("NO MATCHING COMPONENTS");
            ImGui::EndChild();

            ImGui::BeginDisabled(!s.item_can_previous);
            if (ImGui::Button("< PREV")) s.action = SidebarAction::ItemPrevious;
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::Text("PAGE %zu", s.item_page);
            ImGui::SameLine();
            ImGui::BeginDisabled(!s.item_can_next);
            if (ImGui::Button("NEXT >")) s.action = SidebarAction::ItemNext;
            ImGui::EndDisabled();

            const ComponentRow* chosen = nullptr;
            for (const ComponentRow& row : s.item_rows)
                if (row.definition_id == s.item_selected) chosen = &row;
            const bool can_insert = chosen && chosen->ready_asset_count > 0;
            ImGui::BeginDisabled(!can_insert);
            if (ImGui::Button("INSERT SELECTED CAD", ImVec2(-1, 0)))
                s.action = SidebarAction::ItemInsert;
            ImGui::EndDisabled();
            if (chosen && !can_insert)
                ImGui::TextDisabled("EXACT NATIVE CAD · SOLID EDGE CONVERSION REQUIRED");
        }
        ImGui::Dummy(ImVec2(0, 4));
    }
    ImGui::Separator();


    // Material drag ghost: a little swatch rides the cursor toward the drop.
    if (s.drag_material >= 0 && s.drag_material < kMaterialCount) {
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        const ImVec2 mp = ImGui::GetMousePos();
        const glm::vec3& a = kMaterials[s.drag_material].albedo;
        const ImU32 sw = ImGui::ColorConvertFloat4ToU32(
            ImVec4(srgb_to_linear(a.x), srgb_to_linear(a.y), srgb_to_linear(a.z), 1.0f));
        fg->AddRectFilled(ImVec2(mp.x + 10, mp.y + 10), ImVec2(mp.x + 26, mp.y + 26), sw);
        fg->AddRect(ImVec2(mp.x + 10, mp.y + 10), ImVec2(mp.x + 26, mp.y + 26),
                    u32(INK), 0.0f, 0, 1.0f);
        fg->AddText(ImVec2(mp.x + 30, mp.y + 12), u32(INK),
                    kMaterials[s.drag_material].name);
    }

    ImGui::Dummy(ImVec2(0, 28.0f)); // keep scrolled content clear of the footer

    // Stats footer, pinned: display · snap · ortho · tris · fps. Drawn on its
    // own readable strip so overflowing sections never collide with it.
    {
        float y = io.DisplaySize.y - ImGui::GetFontSize() - 10.0f;
        float x = 10.0f;
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        fg->AddRectFilled(ImVec2(0, y - 8.0f), ImVec2(W, io.DisplaySize.y), u32(BG_PANEL));
        fg->AddLine(ImVec2(0, y - 7.5f), ImVec2(W, y - 7.5f), u32(HAIRLINE), 1.0f);
        auto chunk = [&](const char* txt, C col) {
            tracked_text(fg, ImVec2(x, y), u32(col), txt);
            x += tracked_width(txt) + 12.0f;
        };
        chunk(display_mode_name(*s.display), INK);
        chunk(*s.snap_on ? "SNAP ON" : "SNAP OFF", *s.snap_on ? GREEN : MUTE);
        if (s.units) chunk(s.unit_label, MUTE);
        if (s.ortho) chunk("ORTHO", MUTE);
        char buf[32];
        if (s.tri_count >= 1000000)
            std::snprintf(buf, sizeof(buf), "%.1FM TRI", s.tri_count / 1e6);
        else if (s.tri_count >= 1000)
            std::snprintf(buf, sizeof(buf), "%.1FK TRI", s.tri_count / 1e3);
        else
            std::snprintf(buf, sizeof(buf), "%zu TRI", s.tri_count);
        chunk(buf, MUTE);
        std::snprintf(buf, sizeof(buf), "%.0FFPS", s.fps);
        chunk(buf, MUTE);
    }

    // Resize grip: the right edge drags (remembered across sessions).
    ImGui::SetNextWindowPos(ImVec2(W - 4.0f, menu_h_), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(8.0f, io.DisplaySize.y), ImGuiCond_Always);
    ImGui::Begin("##sidebar_grip", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoScrollbar);
    ImGui::SetCursorScreenPos(ImVec2(W - 4.0f, 0));
    ImGui::InvisibleButton("##grip", ImVec2(8.0f, io.DisplaySize.y));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive())
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (ImGui::IsItemActive()) *width_px += ImGui::GetIO().MouseDelta.x;
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) *width_px = 300.0f; // default
    ImGui::End();
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

// ===========================================================================
// CAMERA ORIENTATION CUBE — ported from Photon (3Photon's op1_wireframe alien
// cube), recolored to Carbon ink/orange and remapped for the Z-up CAD world.
// Cube space: x = world X, y = world Z (up), z = world -Y (front toward the
// viewer at identity) — so F/R/T labels match the Rhino-style view presets.
// ===========================================================================
namespace {

struct Mat3 {
    float m[3][3];
};
Mat3 make_iso_view(float az, float el) {
    float ca = std::cos(az), sa = std::sin(az);
    float ce = std::cos(el), se = std::sin(el);
    float ry[3][3] = {{ca, 0, -sa}, {0, 1, 0}, {sa, 0, ca}};
    float rx[3][3] = {{1, 0, 0}, {0, ce, se}, {0, -se, ce}};
    Mat3 v{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            float s = 0;
            for (int k = 0; k < 3; ++k) s += rx[i][k] * ry[k][j];
            v.m[i][j] = s;
        }
    return v;
}
inline void iso_rot(const Mat3& v, float x, float y, float z, float& rx, float& ry, float& rz) {
    rx = v.m[0][0] * x + v.m[0][1] * y + v.m[0][2] * z;
    ry = v.m[1][0] * x + v.m[1][1] * y + v.m[1][2] * z;
    rz = v.m[2][0] * x + v.m[2][1] * y + v.m[2][2] * z;
}
inline ImVec2 iso_project(const Mat3& v, float x, float y, float z, float cx, float cy,
                          float scale) {
    float rx, ry, rz;
    iso_rot(v, x, y, z, rx, ry, rz);
    return ImVec2(cx + rx * scale, cy - ry * scale);
}

const float CUBE_V[8][3] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1},
                            {-1, -1, 1},  {1, -1, 1},  {1, 1, 1},  {-1, 1, 1}};
const int CUBE_E[12][2] = {{0, 1}, {1, 2}, {2, 3}, {3, 0}, {4, 5}, {5, 6},
                           {6, 7}, {7, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
struct CubeFace {
    int idx[4];
    float n[3];
    char label;
};
const CubeFace CUBE_F[6] = {
    {{4, 5, 6, 7}, {0, 0, 1}, 'F'}, {{1, 0, 3, 2}, {0, 0, -1}, 0},
    {{5, 1, 2, 6}, {1, 0, 0}, 'R'}, {{0, 4, 7, 3}, {-1, 0, 0}, 0},
    {{7, 6, 2, 3}, {0, 1, 0}, 'T'}, {{0, 1, 5, 4}, {0, -1, 0}, 0},
};

void dash_line(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col, float thick) {
    float dx = b.x - a.x, dy = b.y - a.y;
    float len = std::sqrt(dx * dx + dy * dy);
    if (len <= 0.5f) return;
    float ux = dx / len, uy = dy / len;
    int n = (int)(len / 7.0f);
    if (n < 1) n = 1;
    for (int i = 0; i <= n; ++i) {
        float s0 = i * 7.0f;
        if (s0 >= len) break;
        float s1 = std::min(s0 + 4.0f, len);
        dl->AddLine(ImVec2(a.x + ux * s0, a.y + uy * s0), ImVec2(a.x + ux * s1, a.y + uy * s1),
                    col, thick);
    }
}

const char* const ALIEN_FRONT[8] = {
    "..X.....X..", "...X...X...", "..XXXXXXX..", ".XX.XXX.XX.",
    "XXXXXXXXXXX", "X.XXXXXXX.X", "X.X.....X.X", "...XX.XX..."};
const char* const ALIEN_BACK[8] = {
    "..X.....X..", "...X...X...", "..XXXXXXX..", ".XXXXXXXXX.",
    "XXXXXXXXXXX", "XXXXXXXXXXX", "XXXXXXXXXXX", "...XX.XX..."};

void op1_alien(ImDrawList* dl, const Mat3& v, float cx, float cy, float scale, float sfrac,
               ImU32 col, bool behind, ImVec2* bb_min, ImVec2* bb_max) {
    const char* const* grid = behind ? ALIEN_BACK : ALIEN_FRONT;
    const int gw = 11, gh = 8;
    const float s = (2.0f * sfrac) / gw;
    const float h = s * 0.5f;
    ImVec2 mn{1e9f, 1e9f}, mx{-1e9f, -1e9f};
    auto P = [&](float x, float y) {
        ImVec2 q = iso_project(v, x, y, 0.0f, cx, cy, scale);
        mn.x = std::min(mn.x, q.x); mn.y = std::min(mn.y, q.y);
        mx.x = std::max(mx.x, q.x); mx.y = std::max(mx.y, q.y);
        return q;
    };
    for (int gy = 0; gy < gh; ++gy)
        for (int gx = 0; gx < gw; ++gx) {
            if (grid[gy][gx] != 'X') continue;
            float fx = (gx - (gw - 1) * 0.5f) * s;
            float fy = -(gy - (gh - 1) * 0.5f) * s;
            ImVec2 a = P(fx - h, fy - h), b = P(fx + h, fy - h), cc = P(fx + h, fy + h),
                   d = P(fx - h, fy + h);
            dl->AddQuadFilled(a, b, cc, d, col);
            dl->AddCircleFilled(iso_project(v, fx, fy, 0.0f, cx, cy, scale), 0.7f, col, 6);
        }
    if (bb_min) *bb_min = mn;
    if (bb_max) *bb_max = mx;
}

bool point_in_quad(const ImVec2 q[4], float px, float py) {
    bool inside = false;
    int j = 3;
    for (int i = 0; i < 4; ++i) {
        float yi = q[i].y, yj = q[j].y, xi = q[i].x, xj = q[j].x;
        if (((yi > py) != (yj > py)) && (px < (xj - xi) * (py - yi) / (yj - yi + 1e-10f) + xi))
            inside = !inside;
        j = i;
    }
    return inside;
}

inline int opposite_preset(int p) {
    switch (p) {
        case 0: return 1; case 1: return 0;
        case 2: return 3; case 3: return 2;
        case 4: return 5; case 5: return 4;
    }
    return p;
}

} // namespace

// --- platonic wireframe buttons ---------------------------------------------
// Tiny spinning wireframe solids used as controls: tetra, octa, hexa, icosa.
// Edge lists derive from vertex distances once, at first use.
namespace {
struct PlatonicMesh {
    std::vector<glm::vec3> v;
    std::vector<std::pair<int, int>> e;
};
const PlatonicMesh& platonic(int kind) {
    static PlatonicMesh cache[4];
    PlatonicMesh& m = cache[kind & 3];
    if (!m.v.empty()) return m;
    const float phi = 1.6180339887f;
    switch (kind & 3) {
        case 0: // tetrahedron
            m.v = {{1, 1, 1}, {1, -1, -1}, {-1, 1, -1}, {-1, -1, 1}};
            break;
        case 1: // octahedron
            m.v = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
            break;
        case 2: // hexahedron
            for (int i = 0; i < 8; ++i)
                m.v.push_back({i & 1 ? 1.f : -1.f, i & 2 ? 1.f : -1.f, i & 4 ? 1.f : -1.f});
            break;
        default: // icosahedron
            for (float a : {-1.f, 1.f})
                for (float b : {-phi, phi}) {
                    m.v.push_back({0, a, b});
                    m.v.push_back({a, b, 0});
                    m.v.push_back({b, 0, a});
                }
            break;
    }
    for (auto& p : m.v) p = glm::normalize(p);
    // Edges = closest vertex pairs (platonic solids: one edge length).
    float best = 1e9f;
    for (size_t i = 0; i < m.v.size(); ++i)
        for (size_t j = i + 1; j < m.v.size(); ++j)
            best = std::min(best, glm::distance(m.v[i], m.v[j]));
    for (size_t i = 0; i < m.v.size(); ++i)
        for (size_t j = i + 1; j < m.v.size(); ++j)
            if (glm::distance(m.v[i], m.v[j]) < best * 1.1f)
                m.e.push_back({(int)i, (int)j});
    return m;
}
} // namespace

bool Ui::platonic_button(const char* label, int kind, bool active, float w,
                         bool show_label) {
    using namespace theme;
    const PlatonicMesh& m = platonic(kind);
    const float icon_h = w;
    const float h = icon_h + (show_label ? ImGui::GetFontSize() + 4.0f : 0.0f);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::PushID(label);
    bool clicked = ImGui::InvisibleButton("##solid", ImVec2(w, h));
    ImGui::PopID();
    bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Nearly imperceptible idle drift, dephased per solid; hover spins it up.
    // Phase accumulates (rather than scaling absolute time) so the hover
    // speed change never makes the solid jump to a different angle.
    static float phase[8] = {};
    const int slot = kind & 7;
    phase[slot] += ImGui::GetIO().DeltaTime * (hovered ? 0.9f : 0.03f);
    float spin = phase[slot] + (float)kind * 1.7f;
    float tilt = 0.5f;
    float cs = std::cos(spin), sn = std::sin(spin);
    float ct = std::cos(tilt), st = std::sin(tilt);
    float cx = p0.x + w * 0.5f, cy = p0.y + icon_h * 0.5f;
    float sc = w * 0.34f;

    if (active || hovered)
        dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), u32(active ? BG_HOVER : BG_RAISED), 3.0f);
    const ImU32 col = u32(active ? INK : (hovered ? INK : MUTE));
    for (auto& ed : m.e) {
        glm::vec2 q[2];
        for (int k = 0; k < 2; ++k) {
            const glm::vec3& v = m.v[k == 0 ? ed.first : ed.second];
            float x = v.x * cs - v.y * sn;
            float y = v.x * sn + v.y * cs;
            float z = y * st + v.z * ct; // tilt toward the eye
            q[k] = {cx + x * sc, cy - z * sc};
        }
        dl->AddLine(ImVec2(q[0].x, q[0].y), ImVec2(q[1].x, q[1].y), col, 1.0f);
    }
    if (show_label) {
        ImVec2 ts = ImGui::CalcTextSize(label);
        dl->AddText(ImVec2(cx - ts.x * 0.5f, p0.y + icon_h + 2.0f),
                    u32(active ? INK : MUTE), label);
    }
    return clicked;
}


// --- tool icons ---------------------------------------------------------------
// Every modeling tool drawn as "the tool applied to a wireframe cube": one
// static isometric diagram per tool. Base geometry stays in the gray ramp;
// the tool's effect is the ink line — and the single ORANGE accent only while
// hovered (four-color rule). No idle animation; hover adds a gentle wobble.
namespace {

// Kind ids for Ui::tool_icon — order matches the sidebar grid table.
enum ToolIconKind {
    TI_Line, TI_Rect, TI_Circle, TI_Slot, TI_Arc, TI_Offset, TI_Trim,
    TI_Extrude, TI_PushPull, TI_Hole, TI_Inset, TI_Chamfer,
    TI_Union, TI_Subtract, TI_Intersect, TI_Mirror, TI_Split,
    TI_LinArr, TI_PolarArr
};

struct IcoView {
    float cs, sn, ct, st, cx, cy, sc;
    ImVec2 pt(const glm::vec3& p) const {
        const float rx = p.x * cs - p.y * sn;
        const float ry = p.x * sn + p.y * cs;
        const float rz = ry * st + p.z * ct;
        return ImVec2(cx + rx * sc, cy - rz * sc);
    }
};

void ico_line(ImDrawList* dl, const IcoView& v, const glm::vec3& a,
              const glm::vec3& b, ImU32 col, float th = 1.0f) {
    dl->AddLine(v.pt(a), v.pt(b), col, th);
}

void ico_dashed(ImDrawList* dl, const IcoView& v, const glm::vec3& a,
                const glm::vec3& b, ImU32 col) {
    const int n = 9; // odd: starts and ends with ink
    for (int i = 0; i < n; i += 2) {
        const glm::vec3 p = a + (b - a) * ((float)i / n);
        const glm::vec3 q = a + (b - a) * ((float)(i + 1) / n);
        dl->AddLine(v.pt(p), v.pt(q), col, 1.0f);
    }
}

void ico_cube(ImDrawList* dl, const IcoView& v, const glm::vec3& c,
              const glm::vec3& h, ImU32 col, bool dashed = false) {
    const glm::vec3 s[2] = {c - h, c + h};
    auto P = [&](int x, int y, int z) { return glm::vec3(s[x].x, s[y].y, s[z].z); };
    const int e[12][6] = {{0,0,0, 1,0,0}, {1,0,0, 1,1,0}, {1,1,0, 0,1,0}, {0,1,0, 0,0,0},
                          {0,0,1, 1,0,1}, {1,0,1, 1,1,1}, {1,1,1, 0,1,1}, {0,1,1, 0,0,1},
                          {0,0,0, 0,0,1}, {1,0,0, 1,0,1}, {1,1,0, 1,1,1}, {0,1,0, 0,1,1}};
    for (auto& ed : e) {
        if (dashed)
            ico_dashed(dl, v, P(ed[0], ed[1], ed[2]), P(ed[3], ed[4], ed[5]), col);
        else
            ico_line(dl, v, P(ed[0], ed[1], ed[2]), P(ed[3], ed[4], ed[5]), col);
    }
}

// Polyline of 2D points lifted onto the z = zh plane.
void ico_flat(ImDrawList* dl, const IcoView& v, const glm::vec2* pts, int n,
              float zh, ImU32 col, bool closed, float th = 1.0f) {
    for (int i = 0; i + 1 < n + (closed ? 1 : 0); ++i) {
        const glm::vec2& a = pts[i];
        const glm::vec2& b = pts[(i + 1) % n];
        ico_line(dl, v, {a.x, a.y, zh}, {b.x, b.y, zh}, col, th);
    }
}

void ico_circle(ImDrawList* dl, const IcoView& v, const glm::vec2& c, float r,
                float zh, ImU32 col, float a0 = 0.0f, float a1 = 6.2831853f) {
    const int n = 20;
    for (int i = 0; i < n; ++i) {
        const float t0 = a0 + (a1 - a0) * i / n;
        const float t1 = a0 + (a1 - a0) * (i + 1) / n;
        ico_line(dl, v, {c.x + r * std::cos(t0), c.y + r * std::sin(t0), zh},
                 {c.x + r * std::cos(t1), c.y + r * std::sin(t1), zh}, col);
    }
}

void ico_rect(ImDrawList* dl, const IcoView& v, float hx, float hy, float zh,
              ImU32 col, float th = 1.0f) {
    const glm::vec2 r[4] = {{-hx, -hy}, {hx, -hy}, {hx, hy}, {-hx, hy}};
    ico_flat(dl, v, r, 4, zh, col, true, th);
}

} // namespace

bool Ui::tool_icon(const char* label, const char* tip, int kind, float w,
                   bool show_label) {
    using namespace theme;
    const float icon_h = w;
    const float h = icon_h + (show_label ? ImGui::GetFontSize() + 4.0f : 0.0f);
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::PushID(label);
    bool clicked = ImGui::InvisibleButton("##tool", ImVec2(w, h));
    ImGui::PopID();
    const bool hovered = ImGui::IsItemHovered();
    if (hovered && tip && *tip) ImGui::SetTooltip("%s", tip);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    IcoView v;
    const float t = (float)ImGui::GetTime();
    const float spin = 0.62f + (hovered ? 0.10f * std::sin(2.0f * t) : 0.0f);
    const float tilt = 0.55f;
    v.cs = std::cos(spin);
    v.sn = std::sin(spin);
    v.ct = std::cos(tilt);
    v.st = std::sin(tilt);
    v.cx = p0.x + w * 0.5f;
    v.cy = p0.y + icon_h * 0.58f;
    v.sc = w * 0.185f;

    // Monochrome: a muted cube with the operation stroked in ink. The four
    // encoder colors belong to the edit modes, not to tool families.
    const ImU32 base = u32a(MUTE, hovered ? 1.0f : 0.75f);
    const ImU32 fx = u32(INK);
    if (hovered) dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), u32(BG_RAISED), 3.0f);

    switch (kind) {
        case TI_Line: {
            ico_cube(dl, v, {0, 0, 0}, {1, 1, 1}, base);
            const glm::vec2 p[4] = {{-0.65f, -0.45f}, {-0.15f, 0.5f},
                                    {0.25f, -0.35f}, {0.7f, 0.45f}};
            ico_flat(dl, v, p, 4, 1.0f, fx, false, 1.5f);
            break;
        }
        case TI_Rect:
            ico_cube(dl, v, {0, 0, 0}, {1, 1, 1}, base);
            ico_rect(dl, v, 0.55f, 0.55f, 1.0f, fx, 1.5f);
            break;
        case TI_Circle:
            ico_cube(dl, v, {0, 0, 0}, {1, 1, 1}, base);
            ico_circle(dl, v, {0, 0}, 0.55f, 1.0f, fx);
            break;
        case TI_Slot:
            ico_cube(dl, v, {0, 0, 0}, {1, 1, 1}, base);
            ico_line(dl, v, {-0.4f, 0.3f, 1.0f}, {0.4f, 0.3f, 1.0f}, fx, 1.5f);
            ico_line(dl, v, {-0.4f, -0.3f, 1.0f}, {0.4f, -0.3f, 1.0f}, fx, 1.5f);
            ico_circle(dl, v, {0.4f, 0.0f}, 0.3f, 1.0f, fx, -1.5708f, 1.5708f);
            ico_circle(dl, v, {-0.4f, 0.0f}, 0.3f, 1.0f, fx, 1.5708f, 4.7124f);
            break;
        case TI_Arc:
            ico_cube(dl, v, {0, 0, 0}, {1, 1, 1}, base);
            ico_circle(dl, v, {0.0f, -0.75f}, 1.1f, 1.0f, fx, 0.6109f, 2.5307f);
            break;
        case TI_Offset:
            ico_cube(dl, v, {0, 0, 0}, {1, 1, 1}, base);
            ico_rect(dl, v, 0.7f, 0.7f, 1.0f, fx, 1.5f);
            ico_rect(dl, v, 0.35f, 0.35f, 1.0f, base);
            break;
        case TI_Trim: {
            ico_cube(dl, v, {0, 0, 0}, {1, 1, 1}, base);
            const glm::vec2 L[6] = {{-0.7f, -0.7f}, {0.7f, -0.7f}, {0.7f, 0.05f},
                                    {0.05f, 0.05f}, {0.05f, 0.7f}, {-0.7f, 0.7f}};
            ico_flat(dl, v, L, 6, 1.0f, fx, true, 1.5f);
            ico_dashed(dl, v, {0.05f, 0.7f, 1.0f}, {0.7f, 0.7f, 1.0f}, base);
            ico_dashed(dl, v, {0.7f, 0.05f, 1.0f}, {0.7f, 0.7f, 1.0f}, base);
            break;
        }
        case TI_Extrude: {
            ico_cube(dl, v, {0, 0, 0}, {1, 1, 1}, base);
            ico_rect(dl, v, 0.5f, 0.5f, 2.0f, fx, 1.5f);
            for (float sx : {-0.5f, 0.5f})
                for (float sy : {-0.5f, 0.5f})
                    ico_line(dl, v, {sx, sy, 1.0f}, {sx, sy, 2.0f}, fx);
            break;
        }
        case TI_PushPull: {
            ico_cube(dl, v, {0, 0, 0}, {1, 1, 1}, base);
            ico_rect(dl, v, 1.0f, 1.0f, 1.85f, fx, 1.5f);
            for (float sx : {-1.0f, 1.0f})
                for (float sy : {-1.0f, 1.0f})
                    ico_line(dl, v, {sx, sy, 1.0f}, {sx, sy, 1.85f}, fx);
            break;
        }
        case TI_Hole:
            ico_cube(dl, v, {0, 0, 0}, {1, 1, 1}, base);
            ico_circle(dl, v, {0, 0}, 0.42f, 1.0f, fx);
            ico_dashed(dl, v, {0, 0, 1.5f}, {0, 0, -1.0f}, fx);
            break;
        case TI_Inset:
            ico_cube(dl, v, {0, 0, 0}, {1, 1, 1}, base);
            ico_rect(dl, v, 0.5f, 0.5f, 1.0f, fx, 1.5f);
            for (float sx : {-1.0f, 1.0f})
                for (float sy : {-1.0f, 1.0f})
                    ico_line(dl, v, {sx, sy, 1.0f}, {sx * 0.5f, sy * 0.5f, 1.0f}, base);
            break;
        case TI_Chamfer: {
            // Cube with the +x top edge cut at 45 degrees.
            const float k = 0.5f;
            for (float sy : {-1.0f, 1.0f}) {
                ico_line(dl, v, {-1, sy, 1}, {k, sy, 1}, base);      // top
                ico_line(dl, v, {1, sy, k}, {1, sy, -1}, base);      // +x side
                ico_line(dl, v, {k, sy, 1}, {1, sy, k}, fx);         // chamfer
                ico_line(dl, v, {-1, sy, -1}, {1, sy, -1}, base);    // bottom x
                ico_line(dl, v, {-1, sy, 1}, {-1, sy, -1}, base);    // -x vert
            }
            for (float sx : {-1.0f, 1.0f}) {
                ico_line(dl, v, {sx, -1, -1}, {sx, 1, -1}, base);
            }
            ico_line(dl, v, {-1, -1, 1}, {-1, 1, 1}, base);
            ico_line(dl, v, {k, -1, 1}, {k, 1, 1}, fx);
            ico_line(dl, v, {1, -1, k}, {1, 1, k}, fx);
            break;
        }
        case TI_Union:
            ico_cube(dl, v, {-0.4f, 0, 0}, {0.65f, 0.65f, 0.65f}, fx);
            ico_cube(dl, v, {0.4f, 0, 0}, {0.65f, 0.65f, 0.65f}, fx);
            break;
        case TI_Subtract:
            ico_cube(dl, v, {-0.4f, 0, 0}, {0.65f, 0.65f, 0.65f}, fx);
            ico_cube(dl, v, {0.4f, 0, 0}, {0.65f, 0.65f, 0.65f}, base, true);
            break;
        case TI_Intersect:
            ico_cube(dl, v, {-0.4f, 0, 0}, {0.65f, 0.65f, 0.65f}, base, true);
            ico_cube(dl, v, {0.4f, 0, 0}, {0.65f, 0.65f, 0.65f}, base, true);
            ico_cube(dl, v, {0, 0, 0}, {0.25f, 0.65f, 0.65f}, fx);
            break;
        case TI_Mirror: {
            ico_cube(dl, v, {-0.62f, 0, -0.05f}, {0.42f, 0.42f, 0.42f}, base);
            ico_cube(dl, v, {0.62f, 0, -0.05f}, {0.42f, 0.42f, 0.42f}, fx, true);
            const glm::vec3 q[4] = {{0, -1, -1.05f}, {0, 1, -1.05f},
                                    {0, 1, 1.05f}, {0, -1, 1.05f}};
            for (int i = 0; i < 4; ++i) ico_line(dl, v, q[i], q[(i + 1) % 4], fx);
            break;
        }
        case TI_Split: {
            ico_cube(dl, v, {0, 0, 0}, {0.85f, 0.85f, 0.85f}, base);
            const glm::vec3 q[4] = {{-1.2f, -1.2f, 0.05f}, {1.2f, -1.2f, 0.05f},
                                    {1.2f, 1.2f, 0.05f}, {-1.2f, 1.2f, 0.05f}};
            for (int i = 0; i < 4; ++i) ico_line(dl, v, q[i], q[(i + 1) % 4], fx, 1.5f);
            break;
        }
        case TI_LinArr:
            ico_cube(dl, v, {-0.85f, 0, -0.1f}, {0.34f, 0.34f, 0.34f}, fx);
            ico_cube(dl, v, {0.0f, 0, -0.1f}, {0.34f, 0.34f, 0.34f}, base);
            ico_cube(dl, v, {0.85f, 0, -0.1f}, {0.34f, 0.34f, 0.34f}, base);
            break;
        case TI_PolarArr: {
            ico_dashed(dl, v, {0, 0, -1.2f}, {0, 0, 1.3f}, fx);
            for (int i = 0; i < 3; ++i) {
                const float a = 1.5708f + (float)i * 2.0944f;
                ico_cube(dl, v, {0.9f * std::cos(a), 0.9f * std::sin(a), -0.3f},
                         {0.34f, 0.34f, 0.34f}, i == 0 ? fx : base);
            }
            break;
        }
        default:
            ico_cube(dl, v, {0, 0, 0}, {1, 1, 1}, base);
            break;
    }

    if (show_label) {
        ImVec2 ts = ImGui::CalcTextSize(label);
        dl->AddText(ImVec2(v.cx - ts.x * 0.5f, p0.y + icon_h + 2.0f),
                    u32(hovered ? INK : MUTE), label);
    }
    return clicked;
}

// Viewport overlays, square buttons throughout: the four-color MODE strip
// down the viewport's left edge and the DISPLAY platonic icons at the top
// right. Both sit on translucent canvas chips so they read over any model.
void Ui::selection_details(SidebarState& s) {
    const auto primary = s.selected_solids && !s.selected_solids->empty() ? s.selected_solids->back() : UINT32_MAX;
    const SolidRow* row = nullptr;
    for (const auto& candidate : s.solids) if (candidate.id == primary) { row = &candidate; break; }
    if (!row && (!s.inspection || !s.inspection->valid)) return;
    using namespace theme;
    const auto& io = ImGui::GetIO();
    const float available = io.DisplaySize.x - sidebar_w_ - 28.0f;
    const float width = std::min(280.0f, available);
    if (width < 120.0f) return;
    const float y = menu_h_ + ImGui::GetFontSize() * 2.4f + 24.0f; // under the display strip
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - width - 12.0f, y), ImGuiCond_Always);
    ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0),
        ImVec2(width, std::max(80.0f, io.DisplaySize.y - y - 12.0f)));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, lin(BG_PANEL));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 3.0f));
    ImGui::Begin("##selection", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoSavedSettings);
    ImGui::PushTextWrapPos(0.0f);
    if (row) {
        // Name in selection orange, then the facts as two muted lines.
        if (!s.selection_title.empty()) {
            ImGui::TextColored(lin(ORANGE), "%s", s.selection_title.c_str());
            if (!s.selection_note.empty()) ImGui::TextDisabled("%s", s.selection_note.c_str());
        } else {
            ImGui::TextColored(lin(ORANGE), "%s", row->label.c_str());
            if (s.selected_solids && s.selected_solids->size() > 1)
                ImGui::TextDisabled("+%zu MORE SELECTED", s.selected_solids->size() - 1);
        }
        const char* mat = row->material == -2 ? "MIXED" :
            row->material >= 0 && row->material < kMaterialCount ? kMaterials[row->material].name :
            !row->material_name.empty() ? row->material_name.c_str() : "NO MATERIAL";
        ImGui::TextDisabled("%s \xC2\xB7 %u TRI%s%s", mat, row->tris,
                            row->visible ? "" : " \xC2\xB7 HIDDEN", row->locked ? " \xC2\xB7 LOCKED" : "");
        if (!row->group.empty()) ImGui::TextDisabled("IN %s", row->group.c_str());
        const std::string& src = row->source.empty() ? s.file_name : row->source;
        if (!src.empty()) ImGui::TextDisabled("%s", src.c_str());
        if (row->taggable) {
            // Function tag: one word the BOM reads. Segments, not a form.
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("FUNCTION");
            const char* labels[3] = {"FIXED", "SLIDES", "POWERED"};
            const char* keys[3] = {"fixed", "slides", "powered"};
            for (int i = 0; i < 3; ++i) {
                ImGui::SameLine(0, i == 0 ? 6.0f : 2.0f);
                const bool active = row->function == keys[i];
                if (segment(labels[i], active)) {
                    s.set_function = active ? 0 : i + 1; // click the active one to clear
                    s.set_function_solid = row->id;
                }
            }
        }
        if (!row->details.empty()) {
            // Sourcing / provenance is a record, not the headline.
            ImGui::Separator();
            if (ImGui::TreeNode("SOURCING")) {
                ImGui::TextWrapped("%s", row->details.c_str());
                ImGui::TreePop();
            }
        }
    }
    if (row && s.component_inspector) {
        if (ImGui::TreeNode("COMPONENT")) {
            s.component_inspector(row->id);
            ImGui::TreePop();
        }
    }
    if (s.inspection && s.inspection->valid) {
        const auto& m = *s.inspection;
        const auto size = (m.maximum - m.minimum) / double(s.unit_scale);
        ImGui::Separator();
        ImGui::TextDisabled("SIZE %s", s.unit_label);
        if (font_mono_) ImGui::PushFont(font_mono_);
        ImGui::Text("X %9.3f", size.x);
        ImGui::Text("Y %9.3f", size.y);
        ImGui::Text("Z %9.3f", size.z);
        if (m.distance >= 0) ImGui::Text("L %9.3f", m.distance / s.unit_scale);
        if (m.area >= 0) ImGui::Text("A %9.3f %s\xC2\xB2", m.area / (s.unit_scale * s.unit_scale), s.unit_label);
        if (m.angle_degrees >= 0) ImGui::Text("\xE2\x88\xA0 %8.2f\xC2\xB0", m.angle_degrees);
        if (font_mono_) ImGui::PopFont();
    }
    ImGui::PopTextWrapPos();
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
}

void Ui::viewport_overlays(SidebarState& s) {
    selection_details(s);
    using namespace theme;
    ImGuiIO& io = ImGui::GetIO();
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;

    // One compact strip, top-left of the viewport: transform axes, the
    // sketch plane to pin, and the construction toggle. Segments, not boxes.
    if (s.gizmo_space) {
        ImGui::SetNextWindowPos(ImVec2(sidebar_w_ + 12.0f, menu_h_ + 8.0f), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, lin(BG_PANEL));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 3.0f));
        ImGui::Begin("##coordinate_toolbar", nullptr, flags);
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("AXES");
        const char* spaces[] = {s.face_selected ? "Face" : "Auto", "World", "Object"};
        for (int i = 0; i < 3; ++i) {
            ImGui::SameLine(0, i == 0 ? 6.0f : 2.0f);
            if (segment(spaces[i], *s.gizmo_space == i)) *s.gizmo_space = i;
            if (i == 2 && ImGui::IsItemHovered())
                ImGui::SetTooltip("Frame derived from a planar face of the object");
        }
        // SKETCH asks for a plane in the viewport (an origin plane or a flat
        // face); the three segments pin an origin plane directly. The one a
        // sketch is pinned to stays lit until that sketch is finished.
        ImGui::SameLine(0, 14.0f);
        if (segment("SKETCH", s.sketch_picking || (s.sketch_open && s.sketch_plane_active < 0)))
            s.action = SidebarAction::SkPlane;
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("PICK A WORK PLANE: XY / XZ / YZ OR A FLAT FACE (Q)");
        const char* planes[] = {"XY", "XZ", "YZ"};
        for (int i = 0; i < 3; ++i) {
            ImGui::SameLine(0, i == 0 ? 6.0f : 2.0f);
            if (segment(planes[i], s.sketch_plane_active == i)) s.sketch_plane = i;
        }
        if (s.sketch_construction) {
            ImGui::SameLine(0, 14.0f);
            ImGui::Checkbox("Construction", s.sketch_construction);
        }
        ImGui::End();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor();
    }
    const float side = ImGui::GetFontSize() * 2.4f; // square tiles

    // The catalog already publishes a typed drag payload. While that payload
    // is active, expose the actual 3D viewport as its delivery target. The
    // temporary target exists only during the drag, so normal camera/editor
    // mouse input is unaffected.
    const ImGuiPayload* active_payload = ImGui::GetDragDropPayload();
    if (active_payload && active_payload->IsDataType("CARBON_ITEM24_PART")) {
        const ImVec2 drop_pos(sidebar_w_, menu_h_);
        const ImVec2 drop_size(std::max(1.0f, io.DisplaySize.x - sidebar_w_),
                               std::max(1.0f, io.DisplaySize.y - menu_h_));
        ImGui::SetNextWindowPos(drop_pos, ImGuiCond_Always);
        ImGui::SetNextWindowSize(drop_size, ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        const ImGuiWindowFlags drop_flags =
            ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground;
        ImGui::Begin("##item24-viewport-drop", nullptr, drop_flags);
        ImGui::InvisibleButton("##item24-drop-target", ImGui::GetContentRegionAvail());
        const bool hovered = ImGui::IsItemHovered();
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* delivered =
                    ImGui::AcceptDragDropPayload("CARBON_ITEM24_PART")) {
                if (delivered->IsDelivery() && delivered->Data && delivered->DataSize > 1) {
                    s.item_dropped_definition =
                        static_cast<const char*>(delivered->Data);
                    s.action = SidebarAction::ItemDrop;
                }
            }
            ImGui::EndDragDropTarget();
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImU32 outline = u32(hovered ? ORANGE : MUTE);
        dl->AddRect(drop_pos, ImVec2(drop_pos.x + drop_size.x, drop_pos.y + drop_size.y),
                    outline, 0.0f, 0, hovered ? 3.0f : 1.0f);
        const char* label = hovered ? "DROP TO PLACE WITH SNAPPING" : "DRAG INTO VIEWPORT";
        const ImVec2 text_size = ImGui::CalcTextSize(label);
        dl->AddText(ImVec2(drop_pos.x + (drop_size.x - text_size.x) * 0.5f,
                           drop_pos.y + 18.0f), outline, label);
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }

    // MODE: OBJ / PNT / EDG / FACE, vertically centered on the left edge. The
    // active mode is a solid segment with its encoder color; idle modes are
    // muted text on the panel — no borders.
    if (s.edit_mode) {
        struct MC { const char* l; C col; };
        const MC mc[4] = {{"OBJ", INK}, {"PNT", BLUE}, {"EDG", GREEN}, {"FACE", ORANGE}};
        const float mw = ImGui::GetFontSize() * 3.1f; // "FACE" fits
        const float h = 4.0f * side + 3.0f * 2.0f + 8.0f;
        ImGui::SetNextWindowPos(
            ImVec2(sidebar_w_ + 12.0f, (io.DisplaySize.y - h) * 0.5f),
            ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, lin(BG_PANEL));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 4.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
        ImGui::Begin("##modestrip", nullptr, flags);
        for (int i = 0; i < 4; ++i) {
            const bool active = ((int)*s.edit_mode == i);
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            if (segment(mc[i].l, active, ImVec2(mw, side), &mc[i].col))
                *s.edit_mode = (EditMode)i;
            if (active) // encoder color bar on the active segment's left edge
                ImGui::GetWindowDrawList()->AddRectFilled(
                    ImVec2(p0.x, p0.y + 4.0f), ImVec2(p0.x + 2.0f, p0.y + side - 4.0f),
                    u32(mc[i].col), 1.0f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("TAB CYCLES");
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
    }

    // DISPLAY: square platonic icons, top-right of the viewport.
    if (s.display) {
        const char* dm[4] = {"WIREFRAME", "GHOSTED", "SHADED", "RENDERED"};
        const float w = 4.0f * side + 3.0f * 2.0f + 8.0f;
        ImGui::SetNextWindowPos(
            ImVec2(io.DisplaySize.x - w - 12.0f, menu_h_ + 8.0f), ImGuiCond_Always);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, lin(BG_PANEL));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4.0f, 4.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));
        ImGui::Begin("##displaystrip", nullptr, flags);
        for (int i = 0; i < 4; ++i) {
            if (i) ImGui::SameLine(0, 2.0f);
            if (platonic_button(dm[i], i, ((int)*s.display == i), side,
                                /*show_label=*/false))
                *s.display = (DisplayMode)i;
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s \xc2\xb7 CTRL+TAB CYCLES", dm[i]);
        }
        ImGui::End();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
    }
}


// --- top menu bar -------------------------------------------------------------
// FILE / EDIT / VIEW / MODEL / HELP. Every action a shortcut can reach lives
// here too, and HELP carries a searchable palette of everything — type a few
// letters, click the row, it runs. The bar doubles as the window header.
float Ui::main_menu(SidebarState& s, bool* sidebar_open) {
    using namespace theme;
    float bar_h = 0.0f;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 7.0f));
    if (ImGui::BeginMainMenuBar()) {
        // The Carbon 6C mark, redrawn as vectors from the app icon (superscript
        // 6 + big C on a dark rounded badge) so it stays crisp at menu-bar size.
        {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const float fh = ImGui::GetFrameHeight();
            const float bh = ImGui::GetFontSize() * 1.55f;
            ImVec2 p = ImGui::GetCursorScreenPos();
            p.x += 8.0f;
            p.y += (fh - bh) * 0.5f;
            dl->AddRectFilled(p, ImVec2(p.x + bh, p.y + bh), u32(BG_CANVAS),
                              bh * 0.22f);
            dl->AddRect(p, ImVec2(p.x + bh, p.y + bh), u32(BG_RAISED), bh * 0.22f,
                        0, 1.0f);
            ImFont* f = font_mono_ ? font_mono_ : ImGui::GetFont();
            dl->AddText(f, bh * 0.40f, ImVec2(p.x + bh * 0.12f, p.y + bh * 0.10f),
                        u32(INK), "6");
            dl->AddText(f, bh * 0.82f, ImVec2(p.x + bh * 0.38f, p.y + bh * 0.16f),
                        u32(INK), "C");
            ImGui::Dummy(ImVec2(bh + 14.0f, fh));
            ImGui::SameLine(0.0f, 0.0f);
        }
        ImGui::PushStyleColor(ImGuiCol_Text, lin(INK));
        ImGui::TextUnformatted("CARBON ");
        ImGui::PopStyleColor();

        if (ImGui::BeginMenu("FILE")) {
            if (ImGui::MenuItem("NEW")) s.action = SidebarAction::NewExact;
            if (ImGui::MenuItem("OPEN...", "CTRL+O")) s.action = SidebarAction::Open;
            if (ImGui::MenuItem("OPEN RECOVERY", nullptr, false, s.has_recovery))
                s.action = SidebarAction::OpenRecovery;
            ImGui::Separator();
            if (ImGui::MenuItem("SAVE", "CTRL+S")) s.action = SidebarAction::Save;
            if (ImGui::MenuItem("SAVE AS...", "CTRL+SHIFT+S"))
                s.action = SidebarAction::SaveAs;
            ImGui::Separator();
            if (ImGui::MenuItem("TECHNICAL DRAWINGS / 5K VIEWS...", "F7")) s.action = SidebarAction::DrawingExport;
            if (ImGui::MenuItem("EXPORT STEP (EXACT)...")) s.action = SidebarAction::ExportStep;
            if (ImGui::MenuItem("EXPORT IGES (EXACT)...")) s.action = SidebarAction::ExportIges;
            if (ImGui::MenuItem("EXPORT STL...")) s.action = SidebarAction::ExportStl;
            if (ImGui::MenuItem("EXPORT PLY...")) s.action = SidebarAction::ExportPly;
            if (ImGui::MenuItem("EXPORT OBJ...")) s.action = SidebarAction::ExportObj;
            if (ImGui::MenuItem("EXPORT OFF...")) s.action = SidebarAction::ExportOff;
            if (ImGui::MenuItem("EXPORT GLB...")) s.action = SidebarAction::ExportGlb;
            if (ImGui::MenuItem("EXPORT 3MF...")) s.action = SidebarAction::Export3mf;
            if (ImGui::MenuItem("EXPORT BLENDER PACKAGE"))
                s.action = SidebarAction::ExportBlender;
            if (ImGui::MenuItem("SCREENSHOT", "F12")) s.action = SidebarAction::Screenshot;
            ImGui::Separator();
            if (ImGui::MenuItem("QUIT", "CTRL+Q")) s.action = SidebarAction::Quit;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("EDIT")) {
            if (ImGui::MenuItem("UNDO", "CTRL+Z")) s.action = SidebarAction::Undo;
            if (ImGui::MenuItem("REDO", "CTRL+SHIFT+Z")) s.action = SidebarAction::Redo;
            ImGui::Separator();
            if (ImGui::MenuItem("COPY", "CTRL+C")) s.action = SidebarAction::CopyClip;
            if (ImGui::MenuItem("PASTE", "CTRL+V")) s.action = SidebarAction::Paste;
            if (ImGui::MenuItem("DELETE", "DEL")) s.action = SidebarAction::Delete;
            ImGui::Separator();
            if (ImGui::MenuItem("SELECT ALL", "CTRL+A")) s.action = SidebarAction::SelectAll;
            if (ImGui::MenuItem("INVERT SELECTION", "CTRL+I")) s.action = SidebarAction::InvertSel;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("WORKSHOP")) {
            if (ImGui::MenuItem("NURBS SURFACE EDITOR...", "F5")) s.action = SidebarAction::Nurbs;
            if (ImGui::MenuItem("COMPONENTS, PINS AND BOM...", "F8")) s.action = SidebarAction::Workshop;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("VIEW")) {
            if (s.environment_open && ImGui::MenuItem("MATERIALS AND LIGHTING", "F9", *s.environment_open))
                *s.environment_open = !*s.environment_open;
            if (ImGui::MenuItem("FRAME SELECTION", "F")) s.action = SidebarAction::Frame;
            if (ImGui::MenuItem("FRAME ALL", "ALT+F")) s.action = SidebarAction::FrameAll;
            ImGui::Separator();
            if (ImGui::MenuItem("ORTHOGRAPHIC", "O", s.ortho))
                s.action = SidebarAction::ToggleOrtho;
            if (s.show_grid && ImGui::MenuItem("GRID", "G", *s.show_grid))
                *s.show_grid = !*s.show_grid;
            if (s.snap_on && ImGui::MenuItem("SNAP", nullptr, *s.snap_on))
                *s.snap_on = !*s.snap_on;
            if (s.gumball_on && ImGui::MenuItem("GUMBALL", nullptr, *s.gumball_on))
                *s.gumball_on = !*s.gumball_on;
            if (s.show_hidden && ImGui::MenuItem("HIDDEN LINES", nullptr, *s.show_hidden))
                *s.show_hidden = !*s.show_hidden;
            if (s.env_ground && ImGui::MenuItem("HDRI GROUND", nullptr, *s.env_ground))
                *s.env_ground = !*s.env_ground;
            ImGui::Separator();
            const char* dm[4] = {"WIREFRAME", "GHOSTED", "SHADED", "RENDERED"};
            for (int i = 0; i < 4; ++i)
                if (s.display &&
                    ImGui::MenuItem(dm[i], i == 0 ? "CTRL+TAB" : nullptr, (int)*s.display == i))
                    *s.display = (DisplayMode)i;
            ImGui::Separator();
            if (s.units) {
                const char* un[3] = {"MILLIMETERS", "INCHES", "METERS"};
                for (int i = 0; i < 3; ++i)
                    if (ImGui::MenuItem(un[i], nullptr, *s.units == i)) *s.units = i;
                ImGui::Separator();
            }
            if (ImGui::MenuItem("SINGLE VIEW", "ALT+1", s.view_layout == 1))
                s.action = SidebarAction::Layout1;
            if (ImGui::MenuItem("SPLIT 2 VIEWS", "ALT+2", s.view_layout == 2))
                s.action = SidebarAction::Layout2;
            if (ImGui::MenuItem("SPLIT 4 VIEWS", "ALT+4", s.view_layout == 4))
                s.action = SidebarAction::Layout4;
            ImGui::Separator();
            if (ImGui::MenuItem(*sidebar_open ? "COLLAPSE PANEL" : "EXPAND PANEL", "H"))
                *sidebar_open = !*sidebar_open;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("MODEL")) {
            struct MI { const char* l; const char* k; SidebarAction a; };
            const MI mi[7] = {{"MOVE", "M", SidebarAction::Move},
                              {"COPY", "C", SidebarAction::Copy},
                              {"ROTATE", "R", SidebarAction::Rotate},
                              {"ROTATE 3D", "ALT+R", SidebarAction::Rotate3D},
                              {"SCALE", "S", SidebarAction::Scale},
                              {"SCALE 1D", "ALT+S", SidebarAction::Scale1D},
                              {"PUSH/PULL", "P", SidebarAction::PushPull}};
            for (const MI& m : mi)
                if (ImGui::MenuItem(m.l, m.k)) s.action = m.a;
            ImGui::Separator();
            if (ImGui::MenuItem("SKETCH ON A PLANE OR FACE...", "Q")) s.action = SidebarAction::SkPlane;
            const MI sk[8] = {{"SKETCH LINE / POLYLINE", "L", SidebarAction::SkLine},
                              {"SKETCH RECTANGLE", "B", SidebarAction::SkRect},
                              {"SKETCH CIRCLE", "K", SidebarAction::SkCircle},
                              {"SKETCH SLOT", "T", SidebarAction::SkSlot},
                              {"SKETCH ARC (IN POLYLINE)", "A", SidebarAction::SkArc},
                              {"OFFSET PROFILE...", "ALT+O", SidebarAction::SkOffset},
                              {"TRIM PROFILE", "ALT+T", SidebarAction::SkTrim},
                              {"EXTRUDE...", "E", SidebarAction::Extrude}};
            for (const MI& m : sk)
                if (ImGui::MenuItem(m.l, m.k)) s.action = m.a;
            ImGui::Separator();
            const MI gi[10] = {{"HOLE...", "D", SidebarAction::Hole},
                               {"INSET / POCKET / BOSS...", "I", SidebarAction::Inset},
                               {"CHAMFER...", "X", SidebarAction::Chamfer},
                               {"UNION", "U", SidebarAction::BoolUnion},
                               {"SUBTRACT", "ALT+U", SidebarAction::BoolSubtract},
                               {"INTERSECT", "ALT+I", SidebarAction::BoolIntersect},
                               {"MIRROR...", "ALT+M", SidebarAction::Mirror},
                               {"SPLIT...", "V", SidebarAction::Split},
                               {"LINEAR ARRAY...", "ALT+P", SidebarAction::LinPattern},
                               {"POLAR ARRAY...", "ALT+C", SidebarAction::CircPattern}};
            for (const MI& m : gi)
                if (ImGui::MenuItem(m.l, m.k)) s.action = m.a;
            ImGui::Separator();
            const char* prim[5] = {"ADD BOX...", "ADD CYLINDER...", "ADD SPHERE...",
                                   "ADD CONE...", "ADD PLANE..."};
            for (int i = 0; i < 5; ++i)
                if (ImGui::MenuItem(prim[i])) prim_pending_ = i;
            ImGui::Separator();
            const char* em[4] = {"OBJECT MODE", "POINT MODE", "EDGE MODE", "FACE MODE"};
            for (int i = 0; i < 4; ++i)
                if (s.edit_mode &&
                    ImGui::MenuItem(em[i], i == 0 ? "TAB" : nullptr, (int)*s.edit_mode == i))
                    *s.edit_mode = (EditMode)i;
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("HELP")) {
            if (ImGui::MenuItem("KEYBOARD SHORTCUTS...", "HOME")) s.action = SidebarAction::Shortcuts;
            ImGui::Separator();
            help_palette(s);
            ImGui::EndMenu();
        }

        // Right side: live command hint (orange) — or the file, when idle.
        {
            const char* txt = !s.command_hint.empty() ? s.command_hint.c_str()
                                                      : s.file_name.c_str();
            if (txt && *txt) {
                float w = ImGui::CalcTextSize(txt).x;
                ImGui::SameLine(ImGui::GetWindowWidth() - w - 14.0f);
                ImGui::PushStyleColor(ImGuiCol_Text,
                                      !s.command_hint.empty() ? lin(ORANGE) : lin(MUTE));
                ImGui::TextUnformatted(txt);
                ImGui::PopStyleColor();
            }
        }
        bar_h = ImGui::GetWindowHeight();
        ImGui::EndMainMenuBar();
    }
    ImGui::PopStyleVar();
    menu_h_ = bar_h;

    // Exit guard: edits only live in RAM (and the recovery slot). Ask.
    if (s.exit_prompt) ImGui::OpenPopup("##unsaved");
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f,
                                   ImGui::GetIO().DisplaySize.y * 0.4f),
                            ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##unsaved", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoTitleBar)) {
        ImGui::TextUnformatted("UNSAVED EDITS");
        ImGui::PushStyleColor(ImGuiCol_Text, lin(MUTE));
        ImGui::TextUnformatted("your edits are not in the original file.");
        ImGui::TextUnformatted("a recovery snapshot is written either way.");
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 6));
        if (ImGui::Button("SAVE + QUIT", ImVec2(180, 0))) {
            s.action = SidebarAction::ExportStlQuit;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("QUIT WITHOUT SAVING", ImVec2(200, 0))) {
            s.action = SidebarAction::QuitDiscard;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("CANCEL", ImVec2(100, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // MODEL > ADD dialog: dimensions typed in the CURRENT unit, converted to
    // scene units on CREATE. Defaults remembered per primitive (scene units).
    if (prim_pending_ >= 0) {
        prim_kind_ = prim_pending_;
        prim_pending_ = -1;
        ImGui::OpenPopup("##addprim");
    }
    ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f,
                                   ImGui::GetIO().DisplaySize.y * 0.35f),
                            ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("##addprim", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoTitleBar)) {
        static float dims[5][3] = {{100, 100, 100},   // box x y z
                                   {60, 100, 0},      // cyl dia h
                                   {80, 0, 0},        // sphere dia
                                   {60, 100, 0},      // cone dia h
                                   {200, 200, 0}};    // plane x y
        struct PD { const char* title; int n; const char* f[3]; };
        const PD pd[5] = {{"BOX", 3, {"X", "Y", "Z"}},
                          {"CYLINDER", 2, {"DIAMETER", "HEIGHT", ""}},
                          {"SPHERE", 1, {"DIAMETER", "", ""}},
                          {"CONE", 2, {"DIAMETER", "HEIGHT", ""}},
                          {"PLANE", 2, {"X", "Y", ""}}};
        int k = prim_kind_;
        ImGui::TextUnformatted(pd[k].title);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, lin(BG_WELL));
        for (int i = 0; i < pd[k].n; ++i) {
            float shown = dims[k][i] / s.unit_scale;
            char lbl[48];
            std::snprintf(lbl, sizeof(lbl), "%s (%s)##pd%d", pd[k].f[i], s.unit_label, i);
            ImGui::SetNextItemWidth(180.0f);
            if (ImGui::InputFloat(lbl, &shown, 0.0f, 0.0f, "%.3f"))
                dims[k][i] = std::max(shown, 0.0001f) * s.unit_scale;
        }
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(0, 6));
        if (ImGui::Button("CREATE", ImVec2(120, 0))) {
            s.action = SidebarAction::CreatePrim;
            s.create_prim = k;
            s.prim_dims[0] = dims[k][0];
            s.prim_dims[1] = dims[k][1];
            s.prim_dims[2] = dims[k][2];
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("CANCEL", ImVec2(100, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    return bar_h;
}

// Searchable command palette inside HELP: filter as you type, click to run.
void Ui::help_palette(SidebarState& s) {
    using namespace theme;
    struct Row { const char* name; const char* keys; SidebarAction act; int sp; };
    // sp: 0 = action row, 1-4 = display mode, 11-14 = edit mode,
    //     20-23 = toggles (snap/gumball/grid/ground), -1 = info only.
    static const Row rows[] = {
        {"OPEN FILE", "CTRL+O", SidebarAction::Open, 0},
        {"SAVE", "CTRL+S", SidebarAction::Save, 0},
        {"SAVE AS", "CTRL+SHIFT+S", SidebarAction::SaveAs, 0},
        {"EXPORT STL (PICK LOCATION)", "FILE MENU", SidebarAction::ExportStl, 0},
        {"EXPORT PLY (VERTEX COLORS)", "FILE MENU", SidebarAction::ExportPly, 0},
        {"EXPORT BLENDER PACKAGE (CYCLES)", "FILE MENU", SidebarAction::ExportBlender, 0},
        {"SCREENSHOT", "F12", SidebarAction::Screenshot, 0},
        {"QUIT", "CTRL+Q", SidebarAction::Quit, 0},
        {"MOVE", "M", SidebarAction::Move, 0},
        {"COPY (INTERACTIVE)", "C", SidebarAction::Copy, 0},
        {"ROTATE", "R", SidebarAction::Rotate, 0},
        {"ROTATE 3D", "ALT+R", SidebarAction::Rotate3D, 0},
        {"SCALE", "S", SidebarAction::Scale, 0},
        {"SCALE 1D", "ALT+S", SidebarAction::Scale1D, 0},
        {"PUSH/PULL FACE", "P", SidebarAction::PushPull, 0},
        {"SKETCH ON A PLANE OR FACE", "Q", SidebarAction::SkPlane, 0},
        {"SKETCH LINE / POLYLINE", "L", SidebarAction::SkLine, 0},
        {"SKETCH RECTANGLE", "B", SidebarAction::SkRect, 0},
        {"SKETCH CIRCLE", "K", SidebarAction::SkCircle, 0},
        {"SKETCH SLOT", "T", SidebarAction::SkSlot, 0},
        {"SKETCH ARC (CONTINUES POLYLINE)", "A", SidebarAction::SkArc, 0},
        {"OFFSET PROFILE", "ALT+O", SidebarAction::SkOffset, 0},
        {"TRIM PROFILE (LAST LOOP CUTS)", "ALT+T", SidebarAction::SkTrim, 0},
        {"EXTRUDE PROFILE (+ADD / -CUT)", "E", SidebarAction::Extrude, 0},
        {"HOLE (DRILL ON FACE)", "D", SidebarAction::Hole, 0},
        {"INSET / POCKET / BOSS", "I", SidebarAction::Inset, 0},
        {"CHAMFER EDGES", "X", SidebarAction::Chamfer, 0},
        {"BOOLEAN UNION", "U", SidebarAction::BoolUnion, 0},
        {"BOOLEAN SUBTRACT", "ALT+U", SidebarAction::BoolSubtract, 0},
        {"BOOLEAN INTERSECT", "ALT+I", SidebarAction::BoolIntersect, 0},
        {"MIRROR ACROSS FACE", "ALT+M", SidebarAction::Mirror, 0},
        {"SPLIT BODY WITH FACE PLANE", "V", SidebarAction::Split, 0},
        {"LINEAR ARRAY", "ALT+P", SidebarAction::LinPattern, 0},
        {"POLAR ARRAY (WORLD Z)", "ALT+C", SidebarAction::CircPattern, 0},
        {"DELETE SELECTION", "DEL", SidebarAction::Delete, 0},
        {"UNDO", "CTRL+Z", SidebarAction::Undo, 0},
        {"REDO", "CTRL+SHIFT+Z / CTRL+Y", SidebarAction::Redo, 0},
        {"COPY OBJECTS TO CLIPBOARD", "CTRL+C", SidebarAction::CopyClip, 0},
        {"PASTE OBJECTS", "CTRL+V", SidebarAction::Paste, 0},
        {"SELECT ALL", "CTRL+A", SidebarAction::SelectAll, 0},
        {"INVERT SELECTION", "CTRL+I", SidebarAction::InvertSel, 0},
        {"FRAME SELECTION", "F", SidebarAction::Frame, 0},
        {"FRAME ALL", "ALT+F / Z", SidebarAction::FrameAll, 0},
        {"ORTHOGRAPHIC TOGGLE", "O", SidebarAction::ToggleOrtho, 0},
        {"WIREFRAME DISPLAY", "CTRL+TAB CYCLES", SidebarAction::None, 1},
        {"GHOSTED DISPLAY", "CTRL+TAB CYCLES", SidebarAction::None, 2},
        {"SHADED DISPLAY", "CTRL+TAB CYCLES", SidebarAction::None, 3},
        {"RENDERED DISPLAY", "CTRL+TAB CYCLES", SidebarAction::None, 4},
        {"OBJECT EDIT MODE", "TAB CYCLES", SidebarAction::None, 11},
        {"POINT EDIT MODE", "TAB CYCLES", SidebarAction::None, 12},
        {"EDGE EDIT MODE", "TAB CYCLES", SidebarAction::None, 13},
        {"FACE EDIT MODE", "TAB CYCLES", SidebarAction::None, 14},
        {"SNAP TOGGLE", "SIDEBAR", SidebarAction::None, 20},
        {"GUMBALL TOGGLE", "SIDEBAR", SidebarAction::None, 21},
        {"GRID TOGGLE", "G", SidebarAction::None, 22},
        {"HDRI GROUND PROJECTION", "ENVIRONMENT PANEL", SidebarAction::None, 23},
        {"MARQUEE: DRAG L>R WINDOW, R>L CROSSING", "LMB DRAG", SidebarAction::None, -1},
        {"ORBIT", "RMB / MMB / MX BACK BUTTON", SidebarAction::None, -1},
        {"PAN", "SHIFT+RMB / SHIFT+MMB / MX FRONT BUTTON", SidebarAction::None, -1},
        {"NUMERIC INPUT DURING COMMANDS", "TYPE DIGITS + ENTER", SidebarAction::None, -1},
        {"HDRI SATURATION / AMBIENT FILL", "SAT + AMBIENT KNOBS", SidebarAction::None, -1},
        {"CANCEL COMMAND / DESELECT", "ESC", SidebarAction::None, -1},
        {"FORMATS: STEP IGES STL OBJ PLY FBX 3DM", "OPEN / DRAG-DROP", SidebarAction::None, -1},
        {"SOLIDWORKS: EXPORT STEP FROM SW (PROPRIETARY FORMAT)", "", SidebarAction::None, -1},
        {"3DM: BREPS NEED SAVED RENDER MESHES", "RE-SAVE FROM RHINO", SidebarAction::None, -1},
        {"ADD PRIMITIVES: BOX CYLINDER SPHERE CONE PLANE", "MODEL MENU", SidebarAction::None, -1},
        {"UNITS: MM / INCHES / METERS", "VIEW MENU", SidebarAction::None, -1},
    };

    static char query[64] = {0};
    ImGui::PushStyleColor(ImGuiCol_FrameBg, lin(BG_WELL));
    if (ImGui::IsWindowAppearing()) {
        query[0] = 0;
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::SetNextItemWidth(340.0f);
    ImGui::InputTextWithHint("##helpsearch", "SEARCH COMMANDS + FEATURES", query,
                             sizeof(query));
    ImGui::PopStyleColor();
    ImGui::Separator();

    auto matches = [&](const char* name) {
        if (!query[0]) return true;
        std::string a(name), b(query);
        for (auto& c : a) c = (char)std::toupper((unsigned char)c);
        for (auto& c : b) c = (char)std::toupper((unsigned char)c);
        return a.find(b) != std::string::npos;
    };
    int shown = 0;
    for (const Row& r : rows) {
        if (!matches(r.name) && !matches(r.keys)) continue;
        ++shown;
        if (r.sp < 0) { // informational: name + keys, not clickable
            ImGui::PushStyleColor(ImGuiCol_Text, lin(MUTE));
            ImGui::MenuItem(r.name, r.keys, false, false);
            ImGui::PopStyleColor();
            continue;
        }
        if (ImGui::MenuItem(r.name, r.keys)) {
            if (r.sp == 0) s.action = r.act;
            else if (r.sp >= 1 && r.sp <= 4 && s.display) *s.display = (DisplayMode)(r.sp - 1);
            else if (r.sp >= 11 && r.sp <= 14 && s.edit_mode) *s.edit_mode = (EditMode)(r.sp - 11);
            else if (r.sp == 20 && s.snap_on) *s.snap_on = !*s.snap_on;
            else if (r.sp == 21 && s.gumball_on) *s.gumball_on = !*s.gumball_on;
            else if (r.sp == 22 && s.show_grid) *s.show_grid = !*s.show_grid;
            else if (r.sp == 23 && s.env_ground) *s.env_ground = !*s.env_ground;
        }
    }
    if (!shown) ImGui::TextDisabled("NO MATCH");
    ImGui::Separator();
    ImGui::TextDisabled("BUILD " __DATE__ "  \xc2\xb7  2PHOTON.IO");
}

int Ui::view_cube(float az, float el, bool moving, bool ortho, float left_x) {
    using namespace theme;
    ImGuiIO& io = ImGui::GetIO();
    const float size = 96.0f;
    // Bottom-left of the VIEWPORT (clear of the sidebar), Rhino-style.
    const ImVec2 pos(left_x + 12.0f, io.DisplaySize.y - size - 12.0f);

    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(size, size), ImGuiCond_Always);
    ImGui::Begin("##viewcube", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoFocusOnAppearing);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::SetCursorScreenPos(pos);
    ImGui::InvisibleButton("##cube", ImVec2(size, size));
    bool hovered = ImGui::IsItemHovered();
    ImVec2 mouse = io.MousePos;

    float cx = pos.x + size * 0.5f;
    float cy = pos.y + size * 0.46f;
    float scale = size * 0.28f;
    Mat3 v = make_iso_view(az, el);

    ImVec2 sv[8];
    for (int i = 0; i < 8; ++i)
        sv[i] = iso_project(v, CUBE_V[i][0], CUBE_V[i][1], CUBE_V[i][2], cx, cy, scale);

    bool fvis[6];
    for (int f = 0; f < 6; ++f) {
        float rx, ry, rz;
        iso_rot(v, CUBE_F[f].n[0], CUBE_F[f].n[1], CUBE_F[f].n[2], rx, ry, rz);
        fvis[f] = rz > 0.0f;
    }

    struct VisFace { float depth; int f; };
    VisFace order[6];
    int nvis = 0;
    for (int f = 0; f < 6; ++f) {
        if (!fvis[f]) continue;
        const int* id = CUBE_F[f].idx;
        float d = 0.0f;
        for (int k = 0; k < 4; ++k) {
            float rx, ry, rz;
            iso_rot(v, CUBE_V[id[k]][0], CUBE_V[id[k]][1], CUBE_V[id[k]][2], rx, ry, rz);
            d += rz * 0.25f;
        }
        order[nvis++] = {d, f};
    }
    for (int i = 0; i < nvis; ++i)
        for (int j = i + 1; j < nvis; ++j)
            if (order[j].depth < order[i].depth) std::swap(order[i], order[j]);

    int hover_face = -1;
    if (hovered)
        for (int i = nvis - 1; i >= 0 && hover_face < 0; --i) {
            const int* id = CUBE_F[order[i].f].idx;
            ImVec2 quad[4] = {sv[id[0]], sv[id[1]], sv[id[2]], sv[id[3]]};
            if (point_in_quad(quad, mouse.x, mouse.y)) hover_face = order[i].f;
        }

    if (hover_face >= 0) {
        const int* id = CUBE_F[hover_face].idx;
        ImU32 wash = ImGui::ColorConvertFloat4ToU32(
            ImVec4(lin(INK).x, lin(INK).y, lin(INK).z, 0.15f));
        dl->AddTriangleFilled(sv[id[0]], sv[id[1]], sv[id[2]], wash);
        dl->AddTriangleFilled(sv[id[0]], sv[id[2]], sv[id[3]], wash);
    }

    // Edges: solid where any adjacent face is visible, dashed behind.
    (void)moving; // the cube wears orange at ALL times — house rule
    ImU32 solidc = u32(ORANGE);
    ImU32 hidc = ImGui::ColorConvertFloat4ToU32(
        ImVec4(lin(ORANGE).x, lin(ORANGE).y, lin(ORANGE).z, 0.40f));
    for (int e = 0; e < 12; ++e) {
        int a0 = CUBE_E[e][0], b0 = CUBE_E[e][1];
        bool solid = false;
        for (int f = 0; f < 6 && !solid; ++f) {
            if (!fvis[f]) continue;
            const int* id = CUBE_F[f].idx;
            for (int k = 0; k < 4; ++k) {
                int u0 = id[k], u1 = id[(k + 1) % 4];
                if ((u0 == a0 && u1 == b0) || (u0 == b0 && u1 == a0)) {
                    solid = true;
                    break;
                }
            }
        }
        if (solid) dl->AddLine(sv[a0], sv[b0], solidc, 1.0f);
        else dash_line(dl, sv[a0], sv[b0], hidc, 0.9f);
    }

    // T/F/R labels.
    for (int f = 0; f < 6; ++f) {
        if (!fvis[f] || CUBE_F[f].label == 0) continue;
        const int* id = CUBE_F[f].idx;
        float lx = 0, ly = 0;
        for (int k = 0; k < 4; ++k) {
            lx += sv[id[k]].x;
            ly += sv[id[k]].y;
        }
        lx *= 0.25f;
        ly *= 0.25f;
        char lab[2] = {CUBE_F[f].label, 0};
        ImVec2 ls = ImGui::CalcTextSize(lab);
        dl->AddText(ImVec2(lx - ls.x * 0.5f, ly - ImGui::GetTextLineHeight() * 0.5f),
                    (f == hover_face) ? u32(INK) : u32(MUTE), lab);
    }

    // The invader rides the front plane; GREEN = orthographic projection.
    ImVec2 amin{cx, cy}, amax{cx, cy};
    {
        float nrx, nry, nrz;
        iso_rot(v, 0.0f, 0.0f, 1.0f, nrx, nry, nrz);
        ImU32 ac = ortho ? u32(GREEN) : u32(ORANGE);
        op1_alien(dl, v, cx, cy, scale, 0.6f, ac, nrz < 0.0f, &amin, &amax);
    }

    int clicked = -1;
    if (hovered) {
        if (ImGui::IsMouseClicked(1)) {
            float pad = 5, mh = 12;
            bool on_alien = mouse.x >= std::min(amin.x - pad, cx - mh) &&
                            mouse.x <= std::max(amax.x + pad, cx + mh) &&
                            mouse.y >= std::min(amin.y - pad, cy - mh) &&
                            mouse.y <= std::max(amax.y + pad, cy + mh);
            clicked = on_alien ? -3 : -2;
        } else if (hover_face >= 0) {
            if (ImGui::IsMouseDoubleClicked(0)) clicked = opposite_preset(hover_face);
            else if (ImGui::IsMouseClicked(0)) clicked = hover_face;
        }
    }
    ImGui::End();
    return clicked;
}

void Ui::shutdown(VkContext& ctx) {
    if (!inited_) return;
    vkDeviceWaitIdle(ctx.device());
    ImGui_ImplVulkan_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    vkDestroyDescriptorPool(device_, pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
    inited_ = false;
}

} // namespace photon
