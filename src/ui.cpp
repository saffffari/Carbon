#include "ui.hpp"

#include "hdri.hpp"
#include "theme.hpp"
#include "vk_util.hpp"

#include <GLFW/glfw3.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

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

    VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 16},
        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 16},
        {VK_DESCRIPTOR_TYPE_SAMPLER, 16},
    };
    VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pci.maxSets = 16;
    pci.poolSizeCount = (uint32_t)(sizeof(sizes) / sizeof(sizes[0]));
    pci.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(device_, &pci, nullptr, &pool_));

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;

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

    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = lin(INK);
    c[ImGuiCol_TextDisabled] = lin(MUTE);
    c[ImGuiCol_TextSelectedBg] = ImVec4(orange.x, orange.y, orange.z, 0.25f);
    c[ImGuiCol_WindowBg] = lin(BG_WELL);
    c[ImGuiCol_ChildBg] = lin(BG_WELL);
    c[ImGuiCol_PopupBg] = lin(BG_WELL);
    c[ImGuiCol_MenuBarBg] = lin(BG_WELL);
    c[ImGuiCol_FrameBg] = lin(BG_CANVAS);
    c[ImGuiCol_FrameBgHovered] = lin(BG_RAISED);
    c[ImGuiCol_FrameBgActive] = lin(BG_HOVER);
    c[ImGuiCol_Button] = lin(BG_RAISED);
    c[ImGuiCol_ButtonHovered] = lin(BG_HOVER);
    c[ImGuiCol_ButtonActive] = orange;
    c[ImGuiCol_Header] = lin(BG_RAISED);
    c[ImGuiCol_HeaderHovered] = lin(BG_HOVER);
    c[ImGuiCol_HeaderActive] = lin(BG_HOVER);
    c[ImGuiCol_TitleBg] = lin(BG_WELL);
    c[ImGuiCol_TitleBgActive] = lin(BG_WELL);
    c[ImGuiCol_Border] = lin(BG_RAISED);
    c[ImGuiCol_BorderShadow] = transp;
    c[ImGuiCol_Separator] = lin(BG_RAISED);
    c[ImGuiCol_SeparatorHovered] = orange;
    c[ImGuiCol_SeparatorActive] = orange;
    c[ImGuiCol_CheckMark] = orange;
    c[ImGuiCol_SliderGrab] = orange;
    c[ImGuiCol_SliderGrabActive] = orange;
    c[ImGuiCol_ScrollbarBg] = transp;
    c[ImGuiCol_ScrollbarGrab] = lin(BG_HOVER);
    c[ImGuiCol_ScrollbarGrabHovered] = lin(MUTE);
    c[ImGuiCol_ScrollbarGrabActive] = orange;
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

void Ui::hud(const HudState& s) {
    using namespace theme;
    ImGuiIO& io = ImGui::GetIO();
    const float W = io.DisplaySize.x;
    const float H = io.DisplaySize.y;
    const float top_h = 30.0f;
    const float bot_h = 28.0f;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();

    // ---- top strip: identity + file, right: the four edit modes ------------
    dl->AddRectFilled(ImVec2(0, 0), ImVec2(W, top_h), u32(BG_WELL));
    dl->AddLine(ImVec2(0, top_h), ImVec2(W, top_h), u32(BG_RAISED), 1.0f);

    float ty = (top_h - ImGui::GetFontSize()) * 0.5f;
    tracked_text(dl, ImVec2(12, ty), u32(INK), "6PHOTON");
    if (!s.file_name.empty()) {
        float x = 12 + tracked_width("6PHOTON") + 18;
        tracked_text(dl, ImVec2(x, ty), u32(MUTE), s.file_name.c_str());
    }

    // Edit modes, right-aligned: OBJ / PNT / EDG / FACE, each in its encoder
    // color when active, gray when not (DESIGN.md four-color rule).
    struct ModeChip { const char* label; C col; };
    const ModeChip chips[4] = {
        {"OBJ", INK}, {"PNT", BLUE}, {"EDG", GREEN}, {"FACE", ORANGE}};
    float x = W - 12;
    for (int i = 3; i >= 0; --i) {
        float w = tracked_width(chips[i].label) + 12; // dot + gap
        x -= w;
        bool active = (int)s.edit_mode == i;
        C col = active ? chips[i].col : MUTE;
        float cy = top_h * 0.5f;
        dl->AddCircleFilled(ImVec2(x, cy), 2.5f, u32(col));
        tracked_text(dl, ImVec2(x + 8, ty), u32(col), chips[i].label);
        if (active)
            dl->AddLine(ImVec2(x - 3, top_h - 3), ImVec2(x + w - 9, top_h - 3), u32(col), 2.0f);
        x -= 16;
    }

    // ---- bottom strip: command line (left), status readout (right) ---------
    float by = H - bot_h;
    dl->AddRectFilled(ImVec2(0, by), ImVec2(W, H), u32(BG_WELL));
    dl->AddLine(ImVec2(0, by), ImVec2(W, by), u32(BG_RAISED), 1.0f);
    float bty = by + (bot_h - ImGui::GetFontSize()) * 0.5f;

    tracked_text(dl, ImVec2(12, bty), u32(MUTE), ">");
    if (s.command_hint && s.command_hint[0])
        tracked_text(dl, ImVec2(26, bty), u32(ORANGE), s.command_hint);

    // Right side, right-to-left: FPS, TRIS, SNAP, VIEW MODE.
    char buf[64];
    float rx = W - 12;
    auto right_chunk = [&](const char* txt, C col) {
        rx -= tracked_width(txt);
        tracked_text(dl, ImVec2(rx, bty), u32(col), txt);
        rx -= 18;
    };
    std::snprintf(buf, sizeof(buf), "%.0FFPS", s.fps);
    right_chunk(buf, MUTE);
    if (s.tri_count > 0) {
        if (s.tri_count >= 1000000)
            std::snprintf(buf, sizeof(buf), "%.1FM TRI", s.tri_count / 1e6);
        else if (s.tri_count >= 1000)
            std::snprintf(buf, sizeof(buf), "%.1FK TRI", s.tri_count / 1e3);
        else
            std::snprintf(buf, sizeof(buf), "%zu TRI", s.tri_count);
        right_chunk(buf, MUTE);
    }
    if (!s.env_name.empty()) right_chunk(s.env_name.c_str(), MUTE);
    right_chunk(s.snap_on ? "SNAP ON" : "SNAP OFF", s.snap_on ? GREEN : MUTE);
    if (s.ortho) right_chunk("ORTHO", MUTE);
    right_chunk(display_mode_name(s.display), INK);
}

void Ui::env_panel(HdriLibrary& lib, bool* open, float* rot_deg, float* gain) {
    using namespace theme;
    if (!*open) return;
    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 176, 42), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(164, 0), ImGuiCond_Always);
    if (ImGui::Begin("ENVIRONMENT", open,
                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse)) {
        for (int i = 0; i < (int)lib.entries().size(); ++i) {
            const HdriEntry& e = lib.entries()[i];
            bool active = (i == lib.active());
            ImGui::PushID(i);
            if (active) ImGui::PushStyleColor(ImGuiCol_Border, lin(ORANGE));
            if (ImGui::ImageButton("thumb", (ImTextureID)e.thumb_id, ImVec2(128, 64)))
                lib.set_active(i);
            if (active) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", e.name.c_str());
            ImGui::PopID();
        }
        ImGui::PushItemWidth(-1);
        ImGui::TextUnformatted("ROTATE");
        ImGui::SliderFloat("##rot", rot_deg, 0.0f, 360.0f, "%.0f");
        ImGui::TextUnformatted("GAIN");
        ImGui::SliderFloat("##gain", gain, 0.0f, 3.0f, "%.2f");
        ImGui::PopItemWidth();
    }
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

int Ui::view_cube(float az, float el, bool moving, bool ortho) {
    using namespace theme;
    ImGuiIO& io = ImGui::GetIO();
    const float size = 118.0f;
    const ImVec2 pos(io.DisplaySize.x - size - 10.0f, 40.0f);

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
    ImU32 solidc = moving ? u32(INK) : u32(ORANGE);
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
