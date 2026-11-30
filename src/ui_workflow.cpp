#include "hdri.hpp"
#include "ui.hpp"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cctype>

namespace photon {
bool Ui::shortcut_key(int key, int mods, Shortcuts &shortcuts) {
    if (!shortcuts_open_)
        return false;
    if (key == GLFW_KEY_ESCAPE) {
        if (shortcut_capture_ >= 0)
            shortcut_capture_ = -1;
        else
            shortcuts_open_ = false;
        return true;
    }
    if (shortcut_capture_ < 0)
        return true;
    if (key >= GLFW_KEY_LEFT_SHIFT && key <= GLFW_KEY_RIGHT_SUPER)
        return true;
    if (shortcuts.assign(size_t(shortcut_capture_), {key, mods & 15}, &shortcut_status_)) {
        shortcut_capture_ = -1;
        shortcut_status_ = "Binding updated. Save to keep it after restarting Carbon.";
    }
    return true;
}

void Ui::shortcuts_page(Shortcuts &shortcuts) {
    if (!shortcuts_open_)
        return;
    using namespace theme;
    const auto &io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * .5f, io.DisplaySize.y * .5f),
                            ImGuiCond_Appearing, ImVec2(.5f, .5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(830.0f, io.DisplaySize.x - 32.0f),
                                    std::min(690.0f, io.DisplaySize.y - 40.0f)),
                             ImGuiCond_Appearing);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, lin(BG_WELL));
    if (ImGui::Begin("Keyboard shortcuts", &shortcuts_open_, ImGuiWindowFlags_NoCollapse)) {
        ImGui::TextWrapped("Choose a binding, then press the new key combination. Home opens this "
                           "page. Enter, Escape and numeric input remain reserved.");
        static char search[128] = {};
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##shortcut_filter", "Find a command", search, sizeof search);
        std::string filter(search);
        for (auto &c : filter)
            c = char(std::tolower((unsigned char)c));
        ImGui::BeginChild("##shortcut_rows", ImVec2(0, -85));
        if (ImGui::BeginTable("bindings", 3,
                              ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Function", ImGuiTableColumnFlags_WidthStretch, 3);
            ImGui::TableSetupColumn("Shortcut", ImGuiTableColumnFlags_WidthStretch, 2);
            ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 68);
            ImGui::TableHeadersRow();
            const auto &rows = shortcuts.entries();
            for (size_t i = 0; i < rows.size(); ++i) {
                const auto &row = rows[i];
                auto haystack = row.group + " " + row.name;
                for (auto &c : haystack)
                    c = char(std::tolower((unsigned char)c));
                if (!filter.empty() && haystack.find(filter) == std::string::npos)
                    continue;
                ImGui::PushID(int(i));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.name.c_str());
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", row.group.c_str());
                ImGui::TableNextColumn();
                const std::string label =
                    shortcut_capture_ == int(i) ? "Press keys..." : Shortcuts::label(row.binding);
                if (ImGui::Button(label.c_str(), ImVec2(-1, 0)))
                    shortcut_capture_ = int(i);
                ImGui::TableNextColumn();
                if (ImGui::SmallButton("Clear")) {
                    shortcuts.assign(i, {}, &shortcut_status_);
                    shortcut_capture_ = -1;
                    shortcut_status_ = "Binding cleared. Save to keep this change.";
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();
        if (ImGui::Button("Save shortcuts")) {
            shortcut_capture_ = -1;
            if (shortcuts.save(Shortcuts::path(), &shortcut_status_))
                shortcut_status_ = "Saved " + Shortcuts::path();
        }
        ImGui::SameLine();
        if (ImGui::Button("Restore defaults")) {
            shortcuts.reset();
            shortcut_capture_ = -1;
            shortcut_status_ = "Defaults restored. Save to keep them.";
        }
        ImGui::TextWrapped("%s", shortcut_status_.c_str());
    }
    ImGui::End();
    ImGui::PopStyleColor();
}

void Ui::environment_drawer(SidebarState &s) {
    // Closed, the drawer leaves no tab behind: F9 or VIEW opens it.
    if (!s.environment_open || !s.hdri || !*s.environment_open)
        return;
    using namespace theme;
    const auto &io = ImGui::GetIO();
    const float x = sidebar_w_ + 104.0f;
    const bool open = *s.environment_open;
    // Closed: one flat tab hugging the bottom edge. Open: a solid drawer.
    const float width = open ? std::max(100.0f, io.DisplaySize.x - x - 12.0f) : 0.0f;
    const float height = open ? std::min(270.0f, io.DisplaySize.y * .40f) : 0.0f;
    if (open) {
        ImGui::SetNextWindowPos(ImVec2(x, io.DisplaySize.y - bottom_bar_ - height - 4.0f), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Always);
    } else {
        ImGui::SetNextWindowPos(ImVec2(x, io.DisplaySize.y - 8.0f), ImGuiCond_Always,
                                ImVec2(0.0f, 1.0f));
    }
    ImGui::PushStyleColor(ImGuiCol_WindowBg, lin(BG_PANEL));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, open ? ImVec2(10, 6) : ImVec2(4, 3));
    ImGui::Begin("##environment_drawer", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                     (open ? 0 : ImGuiWindowFlags_AlwaysAutoResize));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, lin(open ? INK : MUTE));
    if (ImGui::SmallButton(open ? "v  Materials & lighting" : "^  Materials & lighting"))
        *s.environment_open = !*s.environment_open;
    ImGui::PopStyleColor(2);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("F9 opens this drawer. Alt+Left / Right changes HDRI.");
    if (*s.environment_open) {
        if (ImGui::BeginTabBar("##bottom_tabs")) {
            if (ImGui::BeginTabItem("Lighting")) {

                if (s.render_denoise)
                    ImGui::Checkbox("Denoise", s.render_denoise);
                ImGui::SameLine();
                if (s.env_ground)
                    ImGui::Checkbox("Ground projection", s.env_ground);
                const float picker_width = std::min(220.0f, width * .27f);
                ImGui::BeginChild("##hdri_picker", ImVec2(picker_width, 0));
                for (int i = 0; i < int(s.hdri->entries().size()); ++i) {
                    const auto &entry = s.hdri->entries()[size_t(i)];
                    ImGui::PushID(i);
                    const float thumb = std::max(40.0f, picker_width - 25.0f);
                    if (ImGui::ImageButton("##hdri", (ImTextureID)entry.thumb_id,
                                           ImVec2(thumb, thumb * .4f)))
                        s.hdri->set_active(i);
                    ImGui::TextColored(lin(i == s.hdri->active() ? GREEN : MUTE), "%s",
                                       entry.name.c_str());
                    ImGui::PopID();
                }
                ImGui::EndChild();
                ImGui::SameLine();
                ImGui::BeginChild("##environment_knobs", ImVec2(0, 0));
                const float available = ImGui::GetContentRegionAvail().x;
                const int columns = std::max(1, int(available / 96.0f));
                if (ImGui::BeginTable("##knob_layout", columns)) {
                    auto dial = [&](const char *name, float *value, float low, float high, C color,
                                    const char *fmt, bool wrap, float reset) {
                        if (!value)
                            return;
                        ImGui::TableNextColumn();
                        knob(name, value, low, high, color, fmt, wrap, reset);
                    };
                    dial("ROTATION", s.env_rot_deg, 0, 360, BLUE, "%.0f", true, 0);
                    dial("STRENGTH", s.env_gain, 0, 3, GREEN, "%.2f", false, 1);
                    dial("SATURATION", s.env_sat, 0, 2, VIOLET, "%.2f", false, 1);
                    dial("FILL", s.env_ambient, 0, .35f, INK, "%.2f", false, 0);
                    dial("BACKDROP", s.env_backdrop, 0, 2, GREEN, "%.2f", false, 1);
                    if (s.env_ground && *s.env_ground) {
                        dial("FLOOR SIZE", s.env_ground_scale, .1f, 10, BLUE, "%.2f", false, 1);
                        dial("DOME HEIGHT", s.env_ground_z_scale, .25f, 4, BLUE, "%.2f", false, 1);
                        dial("FLOOR LEVEL", s.env_ground_z_offset, -10, 10, BLUE, "%+.2f", false,
                             0);
                    }
                    ImGui::EndTable();
                }
                ImGui::TextDisabled("Drag knobs; right-click to reset. Ground settings are "
                                    "relative to model size.");
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Materials")) {
                material_controls(s);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}
} // namespace photon
