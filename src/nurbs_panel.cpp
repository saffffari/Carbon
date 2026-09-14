#include "nurbs_panel.hpp"
#include "theme.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace photon {
namespace {
bool project(const glm::mat4& vp, const glm::vec2& viewport, glm::dvec3 p, glm::vec2* out) {
    const auto c = glm::dmat4(vp) * glm::dvec4(p, 1.0);
    if (!std::isfinite(c.w) || c.w <= 1e-9) return false;
    *out = glm::vec2((c.x / c.w * .5 + .5) * viewport.x,
                     (.5 - c.y / c.w * .5) * viewport.y);
    return std::isfinite(out->x) && std::isfinite(out->y);
}
}

void NurbsPanel::sync_fields() {
    if (surface.poles.empty()) return;
    selected_ = std::min(selected_, uint32_t(surface.poles.size() - 1));
    edit_position_ = surface.poles[selected_].position;
    edit_weight_ = surface.poles[selected_].weight;
}

void NurbsPanel::select_pole(uint32_t index) {
    if (index >= surface.poles.size()) return;
    selected_ = index;
    sync_fields();
}

void NurbsPanel::restore_surface(const nurbs::Surface& value, bool is_active) {
    surface = value;
    active = is_active;
    undo_.clear(); redo_.clear();
    sync_fields();
}

bool NurbsPanel::replace(nurbs::Surface candidate, bool remember, std::string* error) {
    Mesh check;
    if (!nurbs::tessellate(candidate, 24, 24, &check, error)) return false;
    if (remember && active) {
        undo_.push_back(surface);
        if (undo_.size() > 64) undo_.erase(undo_.begin());
    } else undo_.clear();
    redo_.clear();
    surface = std::move(candidate);
    active = true;
    sync_fields();
    return true;
}

bool NurbsPanel::set_pole(uint32_t index, const nurbs::Pole& pole, std::string* error) {
    if (!active || index >= surface.poles.size()) {
        if (error) *error = "SELECT A CONTROL POINT FIRST";
        return false;
    }
    auto candidate = surface;
    candidate.poles[index] = pole;
    return replace(std::move(candidate), true, error);
}

bool NurbsPanel::open_file(const std::string& path, std::string* error) {
    nurbs::Surface candidate;
    if (!nurbs::load(path, &candidate, error) || !replace(std::move(candidate), false, error)) return false;
    std::snprintf(path_.data(), path_.size(), "%s", path.c_str());
    return true;
}

NurbsPanelEvent NurbsPanel::draw(bool* open) {
    NurbsPanelEvent event;
    ImGui::SetNextWindowSize(ImVec2(370, 550), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("NURBS surface", open)) { ImGui::End(); return event; }
    ImGui::TextWrapped("Double-precision untrimmed rational B-spline. The viewport is a derived open surface mesh.");
    ImGui::InputDouble("Width (mm)", &width_, 1.0, 10.0, "%.3f");
    ImGui::InputDouble("Height (mm)", &height_, 1.0, 10.0, "%.3f");
    if (ImGui::Button("New bicubic patch")) {
        if (!std::isfinite(width_) || !std::isfinite(height_) || width_ <= 0 || height_ <= 0)
            status = "WIDTH AND HEIGHT MUST BE POSITIVE";
        else if (replace(nurbs::planar_patch(width_, height_), false, &status)) {
            event = {true, true}; status = "4 X 4 BICUBIC PATCH CREATED";
        }
    }
    ImGui::Separator();
    ImGui::InputText("Native file", path_.data(), path_.size());
    if (ImGui::Button("Open surface")) {
        if (open_file(path_.data(), &status)) {
            event = {true, true, path_.data()}; status = "NATIVE SURFACE LOADED";
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!active);
    if (ImGui::Button("Save surface copy") && nurbs::save(surface, path_.data(), &status)) status = "NATIVE SURFACE COPY SAVED";
    ImGui::EndDisabled();
    ImGui::TextWrapped("To save, enter a new .carbon-surface path. Opened sources and existing files are preserved.");

    if (active) {
        ImGui::Separator();
        ImGui::Text("%s", surface.name.c_str());
        ImGui::Text("Degree %u x %u   Poles %u x %u", surface.degree_u, surface.degree_v,
                    surface.count_u, surface.count_v);
        ImGui::Checkbox("Show control net", &show_controls);
        ImGui::TextWrapped("Select a pole in the grid or viewport, then apply its coordinates.");
        if (surface.count_u > 8 || surface.count_v > 8) {
            int u = int(selected_ % surface.count_u), v = int(selected_ / surface.count_u);
            bool changed = ImGui::SliderInt("Pole U", &u, 0, int(surface.count_u) - 1);
            changed |= ImGui::SliderInt("Pole V", &v, 0, int(surface.count_v) - 1);
            if (changed) select_pole(uint32_t(v) * surface.count_u + uint32_t(u));
        } else for (uint32_t v = 0; v < surface.count_v; ++v) {
            for (uint32_t u = 0; u < surface.count_u; ++u) {
                const uint32_t id = v * surface.count_u + u;
                ImGui::PushID(int(id));
                char label[24]; std::snprintf(label, sizeof label, "%u,%u", u, v);
                if (u) ImGui::SameLine();
                if (ImGui::Selectable(label, selected_ == id, 0, ImVec2(48, 22))) select_pole(id);
                ImGui::PopID();
            }
        }
        ImGui::InputDouble("X (mm)", &edit_position_.x, .1, 1.0, "%.6f");
        ImGui::InputDouble("Y (mm)", &edit_position_.y, .1, 1.0, "%.6f");
        ImGui::InputDouble("Z (mm)", &edit_position_.z, .1, 1.0, "%.6f");
        ImGui::InputDouble("Weight", &edit_weight_, .05, .5, "%.6f");
        if (ImGui::Button("Apply control point") && set_pole(selected_, {edit_position_, edit_weight_}, &status)) {
            event.changed = true;
            status = "CONTROL POINT APPLIED";
        }
        ImGui::BeginDisabled(undo_.empty());
        if (ImGui::Button("Undo pole edit")) {
            redo_.push_back(surface); surface = std::move(undo_.back()); undo_.pop_back();
            sync_fields(); event.changed = true;
        }
        ImGui::EndDisabled(); ImGui::SameLine();
        ImGui::BeginDisabled(redo_.empty());
        if (ImGui::Button("Redo")) {
            undo_.push_back(surface); surface = std::move(redo_.back()); redo_.pop_back();
            sync_fields(); event.changed = true;
        }
        ImGui::EndDisabled();
    }
    if (!status.empty()) { ImGui::Separator(); ImGui::TextWrapped("%s", status.c_str()); }
    ImGui::End();
    return event;
}

bool NurbsPanel::pick_control(const glm::mat4& vp, const glm::vec2& viewport,
                              const glm::vec2& cursor, float tolerance_px) {
    if (!active || !show_controls) return false;
    uint32_t selected = uint32_t(surface.poles.size());
    float best = tolerance_px;
    for (uint32_t i = 0; i < surface.poles.size(); ++i) {
        glm::vec2 px;
        if (!project(vp, viewport, surface.poles[i].position, &px)) continue;
        const float distance = glm::length(px - cursor);
        if (distance < best) { best = distance; selected = i; }
    }
    if (selected >= surface.poles.size()) return false;
    select_pole(selected);
    return true;
}

void NurbsPanel::draw_control_net(ImDrawList* dl, const glm::mat4& vp, const glm::vec2& viewport) const {
    if (!active || !show_controls) return;
    auto edge = [&](uint32_t i, uint32_t j) {
        glm::vec2 a, b;
        if (project(vp, viewport, surface.poles[i].position, &a) &&
            project(vp, viewport, surface.poles[j].position, &b))
            dl->AddLine(ImVec2(a.x,a.y), ImVec2(b.x,b.y), theme::u32(theme::BLUE), 1.0f);
    };
    for (uint32_t v = 0; v < surface.count_v; ++v)
        for (uint32_t u = 0; u < surface.count_u; ++u) {
            const uint32_t i = v * surface.count_u + u;
            if (u + 1 < surface.count_u) edge(i, i + 1);
            if (v + 1 < surface.count_v) edge(i, i + surface.count_u);
            glm::vec2 px;
            if (project(vp, viewport, surface.poles[i].position, &px)) {
                dl->AddCircleFilled(ImVec2(px.x,px.y), i == selected_ ? 6.5f : 4.0f,
                                     theme::u32(theme::ORANGE), 12);
                if (i == selected_) dl->AddCircle(ImVec2(px.x,px.y), 10, theme::u32(theme::ORANGE), 0, 2);
            }
        }
}

} // namespace photon
