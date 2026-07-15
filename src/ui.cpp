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

namespace photon {

namespace {
void check_vk(VkResult r) {
    if (r != VK_SUCCESS)
        std::fprintf(stderr, "[6photon] ImGui Vulkan error %d\n", (int)r);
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

    // Monospace EVERYWHERE — the OP-1 display speaks one voice. Regular for the
    // HUD, a bigger cut for numeric readouts during drags.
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
    io.FontDefault = font_mono_;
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
    ImGuiStyle& s = ImGui::GetStyle();

    // HARD corners everywhere — flat OP-1 vector language, no rounded blobs.
    s.WindowRounding = 0.0f;
    s.ChildRounding = 0.0f;
    s.FrameRounding = 0.0f;
    s.GrabRounding = 0.0f;
    s.PopupRounding = 0.0f;
    s.TabRounding = 0.0f;
    s.ScrollbarRounding = 0.0f;

    s.WindowBorderSize = 0.0f;
    s.ChildBorderSize = 0.0f;
    s.FrameBorderSize = 1.0f;
    s.PopupBorderSize = 1.0f;
    s.TabBorderSize = 0.0f;

    s.WindowPadding = ImVec2(10, 8);
    s.FramePadding = ImVec2(8, 4);
    s.ItemSpacing = ImVec2(8, 6);
    s.ItemInnerSpacing = ImVec2(6, 5);
    s.ScrollbarSize = 10.0f;
    s.GrabMinSize = 10.0f;
    s.DisabledAlpha = 0.38f;

    ImVec4 orange = lin(ORANGE);
    ImVec4 transp(0, 0, 0, 0);

    // LINEWORK: fills stay transparent or near-void; structure comes from
    // hairline strokes and ink text. Orange appears ONLY where something is
    // SELECTED (plus the view cube, the one standing accent).
    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = lin(INK);
    c[ImGuiCol_TextDisabled] = lin(MUTE);
    c[ImGuiCol_TextSelectedBg] = ImVec4(orange.x, orange.y, orange.z, 0.25f);
    c[ImGuiCol_WindowBg] = lin(BG_WELL);
    c[ImGuiCol_ChildBg] = transp;
    c[ImGuiCol_PopupBg] = lin(BG_WELL);
    c[ImGuiCol_MenuBarBg] = lin(BG_WELL);
    c[ImGuiCol_FrameBg] = lin(BG_CANVAS);
    c[ImGuiCol_FrameBgHovered] = lin(BG_RAISED);
    c[ImGuiCol_FrameBgActive] = lin(BG_HOVER);
    c[ImGuiCol_Button] = transp;                 // outline buttons: border draws the shape
    c[ImGuiCol_ButtonHovered] = ImVec4(lin(INK).x, lin(INK).y, lin(INK).z, 0.06f);
    c[ImGuiCol_ButtonActive] = ImVec4(lin(INK).x, lin(INK).y, lin(INK).z, 0.12f);
    c[ImGuiCol_Header] = transp;
    c[ImGuiCol_HeaderHovered] = ImVec4(lin(INK).x, lin(INK).y, lin(INK).z, 0.06f);
    c[ImGuiCol_HeaderActive] = ImVec4(lin(INK).x, lin(INK).y, lin(INK).z, 0.10f);
    c[ImGuiCol_TitleBg] = lin(BG_WELL);
    c[ImGuiCol_TitleBgActive] = lin(BG_WELL);
    c[ImGuiCol_Border] = lin(BG_RAISED);
    c[ImGuiCol_BorderShadow] = transp;
    c[ImGuiCol_Separator] = lin(BG_RAISED);
    c[ImGuiCol_SeparatorHovered] = lin(MUTE);
    c[ImGuiCol_SeparatorActive] = lin(INK);
    c[ImGuiCol_CheckMark] = lin(INK);
    c[ImGuiCol_SliderGrab] = lin(INK);           // instruments draw in ink, not accent
    c[ImGuiCol_SliderGrabActive] = lin(INK);
    c[ImGuiCol_ScrollbarBg] = transp;
    c[ImGuiCol_ScrollbarGrab] = lin(BG_HOVER);
    c[ImGuiCol_ScrollbarGrabHovered] = lin(MUTE);
    c[ImGuiCol_ScrollbarGrabActive] = lin(INK);
    c[ImGuiCol_Tab] = lin(BG_WELL);
    c[ImGuiCol_TabHovered] = lin(BG_HOVER);
    c[ImGuiCol_TabActive] = lin(BG_RAISED);
    c[ImGuiCol_NavHighlight] = orange;
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.55f);
}

void Ui::begin_frame() {
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();
}

void Ui::end_frame(VkCommandBuffer cmd) {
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

void Ui::sidebar(SidebarState& s, bool* open, float* width_px) {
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
        dl->AddRectFilled(p, ImVec2(p.x + tw, p.y + th), u32(BG_WELL));
        dl->AddRect(p, ImVec2(p.x + tw, p.y + th), u32(BG_RAISED), 0.0f, 0, 1.0f);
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
    ImGui::Begin("##sidebar", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Collapse chevron, floating top-right (the menu bar owns the branding).
    {
        ImVec2 keep = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(W - 26.0f, menu_h_ + 6.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, lin(MUTE));
        ImGui::PushStyleColor(ImGuiCol_Button, lin(BG_WELL));
        if (ImGui::Button("<", ImVec2(18, 18))) *open = false;
        ImGui::PopStyleColor(2);
        ImGui::SetCursorScreenPos(keep);
    }

    // Object tree (toggleable panel).
    if (ImGui::CollapsingHeader("OBJECTS", ImGuiTreeNodeFlags_DefaultOpen)) {
        float reserve = 800.0f; // mode/display/toggles + material + env + stats below
        float h = std::max(80.0f, ImGui::GetContentRegionAvail().y - reserve);
        if (s.panel_obj_h && *s.panel_obj_h > 0.0f)
            h = std::clamp(*s.panel_obj_h, 60.0f, io.DisplaySize.y * 0.7f);
        ImGui::BeginChild("##objtree", ImVec2(0, h), ImGuiChildFlags_None);
        for (int i = 0; i < (int)s.solids.size(); ++i) {
            const SolidRow& row = s.solids[i];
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
        }
        ImGui::EndChild();
        if (s.panel_obj_h)
            height_grip("obj", s.panel_obj_h, h, 60.0f, io.DisplaySize.y * 0.7f);
    }
    ImGui::Separator();

    // Edit modes — the four-color rule: each mode owns its encoder color.
    {
        ImGui::TextDisabled("MODE");
        struct MC { const char* l; C col; };
        const MC mc[4] = {{"OBJ", INK}, {"PNT", BLUE}, {"EDG", GREEN}, {"FACE", ORANGE}};
        float bw = (ImGui::GetContentRegionAvail().x - 3 * 4.0f) / 4.0f;
        for (int i = 0; i < 4; ++i) {
            if (i) ImGui::SameLine(0, 4.0f);
            bool active = ((int)*s.edit_mode == i);
            ImGui::PushStyleColor(ImGuiCol_Text, active ? lin(mc[i].col) : lin(MUTE));
            ImGui::PushStyleColor(ImGuiCol_Border, active ? lin(mc[i].col) : lin(BG_RAISED));
            if (ImGui::Button(mc[i].l, ImVec2(bw, 0))) *s.edit_mode = (EditMode)i;
            ImGui::PopStyleColor(2);
        }
    }
    ImGui::Dummy(ImVec2(0, 4));

    // Display modes: slowly spinning wireframe platonic solids — tetra, octa,
    // hexa, icosa — climbing in complexity with the render mode. OP-1 toys
    // that happen to be the buttons.
    {
        ImGui::TextDisabled("DISPLAY");
        const char* dm[4] = {"WIRE", "GHOST", "SHADE", "RENDER"};
        float bw = std::min((ImGui::GetContentRegionAvail().x - 12.0f) / 4.0f, 86.0f);
        for (int i = 0; i < 4; ++i) {
            if (i) ImGui::SameLine(0, 4.0f);
            if (platonic_button(dm[i], i, ((int)*s.display == i), bw))
                *s.display = (DisplayMode)i;
        }
    }
    ImGui::Dummy(ImVec2(0, 4));

    // Toggle row: snap / gumball / grid / hidden lines — every mode switch a
    // click away, color = its state.
    {
        float qw = (ImGui::GetContentRegionAvail().x - 3 * 4.0f) * 0.25f;
        struct TB { const char* on_l; const char* off_l; bool* v; C col; };
        TB tbs[4] = {{"SNAP", "SNAP", s.snap_on, GREEN},
                     {"GUMBALL", "GUMBALL", s.gumball_on, ORANGE},
                     {"GRID", "GRID", s.show_grid, GREEN},
                     {"HIDDEN", "HIDDEN", s.show_hidden, BLUE}};
        for (int i = 0; i < 4; ++i) {
            if (!tbs[i].v) continue;
            if (i) ImGui::SameLine(0, 4.0f);
            bool on = *tbs[i].v;
            ImGui::PushStyleColor(ImGuiCol_Text, on ? lin(tbs[i].col) : lin(MUTE));
            ImGui::PushStyleColor(ImGuiCol_Border, on ? lin(tbs[i].col) : lin(BG_RAISED));
            ImGui::PushID(9100 + i);
            if (ImGui::Button(tbs[i].on_l, ImVec2(qw, 0))) *tbs[i].v = !on;
            ImGui::PopID();
            ImGui::PopStyleColor(2);
        }
    }
    ImGui::Dummy(ImVec2(0, 6));
    ImGui::Separator();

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

    // Environment (easyhdri picker): two-up thumbnail grid + scroll, so any
    // number of HDRIs stays inside its fixed slice of the sidebar.
    if (s.hdri && ImGui::CollapsingHeader("ENVIRONMENT", ImGuiTreeNodeFlags_DefaultOpen)) {
        float tw = (ImGui::GetContentRegionAvail().x - 12.0f) * 0.5f;
        float eh = (s.panel_env_h && *s.panel_env_h > 0.0f)
                       ? std::clamp(*s.panel_env_h, 60.0f, 500.0f)
                       : 156.0f;
        ImGui::BeginChild("##envgrid", ImVec2(0, eh), ImGuiChildFlags_None);
        for (int i = 0; i < (int)s.hdri->entries().size(); ++i) {
            const HdriEntry& e = s.hdri->entries()[i];
            bool active = (i == s.hdri->active());
            if (i % 2) ImGui::SameLine(0, 4.0f);
            ImGui::PushID(1000 + i);
            if (active) ImGui::PushStyleColor(ImGuiCol_Border, lin(ORANGE));
            if (ImGui::ImageButton("thumb", (ImTextureID)e.thumb_id, ImVec2(tw, tw * 0.5f)))
                s.hdri->set_active(i);
            if (active) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", e.name.c_str());
            ImGui::PopID();
        }
        ImGui::EndChild();
        if (s.panel_env_h) height_grip("env", s.panel_env_h, eh, 60.0f, 500.0f);
        float kx = ImGui::GetContentRegionAvail().x;
        ImGui::Dummy(ImVec2(0, 2));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + kx * 0.5f - 46.0f - 18.0f);
        knob("ROTATE", s.env_rot_deg, 0.0f, 360.0f, BLUE, "%.0f", true, 0.0f);
        ImGui::SameLine(0, 36.0f);
        knob("GAIN", s.env_gain, 0.0f, 3.0f, GREEN, "%.2f", false, 1.0f);
        ImGui::Dummy(ImVec2(0, 6));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + kx * 0.5f - 46.0f - 18.0f);
        knob("SAT", s.env_sat, 0.0f, 2.0f, RED, "%.2f", false, 1.0f);
        ImGui::SameLine(0, 36.0f);
        knob("AMBIENT", s.env_ambient, 0.0f, 0.35f, INK, "%.2f", false, 0.0f);
        if (s.env_ground) {
            ImGui::Dummy(ImVec2(0, 4));
            bool gon = *s.env_ground;
            ImGui::PushStyleColor(ImGuiCol_Text, gon ? lin(GREEN) : lin(MUTE));
            ImGui::PushStyleColor(ImGuiCol_Border, gon ? lin(GREEN) : lin(BG_RAISED));
            if (ImGui::Button(gon ? "GROUND ON" : "GROUND OFF",
                              ImVec2(ImGui::GetContentRegionAvail().x, 0)))
                *s.env_ground = !gon;
            ImGui::PopStyleColor(2);
            if (*s.env_ground && s.env_ground_z_scale && s.env_ground_z_offset) {
                ImGui::Dummy(ImVec2(0, 6));
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + kx * 0.5f - 46.0f - 18.0f);
                knob("Z SCALE", s.env_ground_z_scale, 0.25f, 4.0f, BLUE,
                     "%.2f", false, 1.0f);
                ImGui::SameLine(0, 36.0f);
                knob("Z OFFSET", s.env_ground_z_offset, -1.0f, 1.0f, BLUE,
                     "%+.2f", false, 0.0f);
            }
        }
    }

    ImGui::Dummy(ImVec2(0, 28.0f)); // keep scrolled content clear of the footer

    // Stats footer, pinned: display · snap · ortho · tris · fps. Drawn on its
    // own opaque strip so overflowing sections never collide with it.
    {
        float y = io.DisplaySize.y - ImGui::GetFontSize() - 10.0f;
        float x = 10.0f;
        ImDrawList* fg = ImGui::GetForegroundDrawList();
        fg->AddRectFilled(ImVec2(0, y - 8.0f), ImVec2(W, io.DisplaySize.y), u32(BG_CANVAS));
        fg->AddLine(ImVec2(0, y - 8.0f), ImVec2(W, y - 8.0f), u32(BG_RAISED), 1.0f);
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
}

// ===========================================================================
// CAMERA ORIENTATION CUBE — ported from Photon (3Photon's op1_wireframe alien
// cube), recolored to 6Photon ink/orange and remapped for the Z-up CAD world.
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

bool Ui::platonic_button(const char* label, int kind, bool active, float w) {
    using namespace theme;
    const PlatonicMesh& m = platonic(kind);
    const float icon_h = w;
    const float h = icon_h + ImGui::GetFontSize() + 4.0f;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::PushID(label);
    bool clicked = ImGui::InvisibleButton("##solid", ImVec2(w, h));
    ImGui::PopID();
    bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    // Slow spin, dephased per solid; hover gives it a nudge.
    float t = (float)ImGui::GetTime();
    float spin = t * (hovered ? 1.4f : 0.35f) + (float)kind * 1.7f;
    float tilt = 0.5f;
    float cs = std::cos(spin), sn = std::sin(spin);
    float ct = std::cos(tilt), st = std::sin(tilt);
    float cx = p0.x + w * 0.5f, cy = p0.y + icon_h * 0.5f;
    float sc = w * 0.34f;

    const ImU32 col = u32(active ? ORANGE : (hovered ? INK : MUTE));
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
    ImVec2 ts = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(cx - ts.x * 0.5f, p0.y + icon_h + 2.0f),
                u32(active ? INK : MUTE), label);
    return clicked;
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
        ImGui::PushStyleColor(ImGuiCol_Text, lin(INK));
        ImGui::TextUnformatted(" 6PHOTON ");
        ImGui::PopStyleColor();

        if (ImGui::BeginMenu("FILE")) {
            if (ImGui::MenuItem("OPEN...", "CTRL+O")) s.action = SidebarAction::Open;
            if (ImGui::MenuItem("OPEN RECOVERY", nullptr, false, s.has_recovery))
                s.action = SidebarAction::OpenRecovery;
            ImGui::Separator();
            if (ImGui::MenuItem("EXPORT STL", "CTRL+S")) s.action = SidebarAction::ExportStl;
            if (ImGui::MenuItem("EXPORT PLY", "CTRL+SHIFT+S")) s.action = SidebarAction::ExportPly;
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
        if (ImGui::BeginMenu("VIEW")) {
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
        if (ImGui::Button("EXPORT STL + QUIT", ImVec2(180, 0))) {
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
        {"EXPORT STL", "CTRL+S", SidebarAction::ExportStl, 0},
        {"EXPORT PLY (VERTEX COLORS)", "CTRL+SHIFT+S", SidebarAction::ExportPly, 0},
        {"SCREENSHOT", "F12", SidebarAction::Screenshot, 0},
        {"QUIT", "CTRL+Q", SidebarAction::Quit, 0},
        {"MOVE", "M", SidebarAction::Move, 0},
        {"COPY (INTERACTIVE)", "C", SidebarAction::Copy, 0},
        {"ROTATE", "R", SidebarAction::Rotate, 0},
        {"ROTATE 3D", "ALT+R", SidebarAction::Rotate3D, 0},
        {"SCALE", "S", SidebarAction::Scale, 0},
        {"SCALE 1D", "ALT+S", SidebarAction::Scale1D, 0},
        {"PUSH/PULL FACE", "P", SidebarAction::PushPull, 0},
        {"DELETE SELECTION", "DEL", SidebarAction::Delete, 0},
        {"UNDO", "CTRL+Z", SidebarAction::Undo, 0},
        {"REDO", "CTRL+SHIFT+Z / CTRL+Y", SidebarAction::Redo, 0},
        {"COPY OBJECTS TO CLIPBOARD", "CTRL+C", SidebarAction::CopyClip, 0},
        {"PASTE OBJECTS", "CTRL+V", SidebarAction::Paste, 0},
        {"SELECT ALL", "CTRL+A", SidebarAction::SelectAll, 0},
        {"INVERT SELECTION", "CTRL+I", SidebarAction::InvertSel, 0},
        {"FRAME SELECTION", "F", SidebarAction::Frame, 0},
        {"FRAME ALL", "ALT+F / Z / HOME", SidebarAction::FrameAll, 0},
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
        {"ORBIT", "MMB / MX FRONT BUTTON", SidebarAction::None, -1},
        {"PAN", "SHIFT+MMB / MX BACK BUTTON", SidebarAction::None, -1},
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
    const float size = 118.0f;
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

    // Faint midline grid on visible faces.
    ImU32 grid = ImGui::ColorConvertFloat4ToU32(
        ImVec4(lin(ORANGE).x, lin(ORANGE).y, lin(ORANGE).z, 0.16f));
    for (int i = 0; i < nvis; ++i) {
        const int* id = CUBE_F[order[i].f].idx;
        ImVec2 p0 = sv[id[0]], p1 = sv[id[1]], p2 = sv[id[2]], p3 = sv[id[3]];
        dl->AddLine(ImVec2((p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f),
                    ImVec2((p3.x + p2.x) * 0.5f, (p3.y + p2.y) * 0.5f), grid, 0.6f);
        dl->AddLine(ImVec2((p0.x + p3.x) * 0.5f, (p0.y + p3.y) * 0.5f),
                    ImVec2((p1.x + p2.x) * 0.5f, (p1.y + p2.y) * 0.5f), grid, 0.6f);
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
