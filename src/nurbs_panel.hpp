#pragma once

#include "nurbs.hpp"

#include <array>

struct ImDrawList;

namespace photon {

struct NurbsPanelEvent {
    bool changed = false;
    bool new_surface = false;
    std::string source_path;
};

// Small authoring instrument for one active native patch. The caller publishes
// its derived mesh when an event arrives and keeps the native pole data intact.
class NurbsPanel {
public:
    nurbs::Surface surface;
    bool active = false;
    bool show_controls = true;
    std::string status;

    NurbsPanelEvent draw(bool* open);
    void draw_control_net(ImDrawList* dl, const glm::mat4& vp, const glm::vec2& viewport) const;
    bool pick_control(const glm::mat4& vp, const glm::vec2& viewport,
                       const glm::vec2& cursor, float tolerance_px = 12.0f);
    bool set_pole(uint32_t index, const nurbs::Pole& pole, std::string* error = nullptr);
    bool open_file(const std::string& path, std::string* error = nullptr);
    uint32_t selected_pole() const { return selected_; }
    void select_pole(uint32_t index);
    void restore_surface(const nurbs::Surface& value, bool is_active);

private:
    bool replace(nurbs::Surface candidate, bool remember, std::string* error);
    void sync_fields();
    uint32_t selected_ = 0;
    glm::dvec3 edit_position_{};
    double edit_weight_ = 1.0;
    double width_ = 100.0, height_ = 100.0;
    std::array<char, 512> path_{"surface.carbon-surface"};
    std::vector<nurbs::Surface> undo_, redo_;
};

} // namespace photon
