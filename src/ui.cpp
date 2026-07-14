#include "ui.hpp"

#include "hdri.hpp"
#include "theme.hpp"
#include "vk_util.hpp"

#include <GLFW/glfw3.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_vulkan.h>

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
