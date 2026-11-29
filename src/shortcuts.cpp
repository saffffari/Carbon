#include "shortcuts.hpp"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace photon {
Shortcuts::Shortcuts() { reset(); }
void Shortcuts::reset() {
    entries_.clear();
    auto add = [&](const char *id, const char *name, const char *group, int key, int mods = 0) {
        entries_.push_back({id, name, group, {key, mods}, {key, mods}});
    };
    constexpr int C = GLFW_MOD_CONTROL, A = GLFW_MOD_ALT, S = GLFW_MOD_SHIFT;
    add("open", "Open model", "File", GLFW_KEY_O, C);
    add("save", "Save", "File", GLFW_KEY_S, C);
    add("save_as", "Save as", "File", GLFW_KEY_S, C | S);
    add("nurbs", "NURBS surface editor", "Model", GLFW_KEY_F5);
    add("drawings", "Technical drawings / 5K views", "File", GLFW_KEY_F7);
    add("screenshot", "Screenshot", "File", GLFW_KEY_F12);
    add("quit", "Quit", "File", GLFW_KEY_Q, C);
    add("undo", "Undo", "Edit", GLFW_KEY_Z, C);
    add("redo", "Redo", "Edit", GLFW_KEY_Z, C | S);
    add("redo_alt", "Redo (alternate)", "Edit", GLFW_KEY_Y, C);
    add("select_all", "Select all", "Edit", GLFW_KEY_A, C);
    add("invert", "Invert selection", "Edit", GLFW_KEY_I, C);
    add("clipboard_copy", "Copy to clipboard", "Edit", GLFW_KEY_C, C);
    add("paste", "Paste", "Edit", GLFW_KEY_V, C);
    add("delete", "Delete selection", "Edit", GLFW_KEY_DELETE);
    add("move", "Move", "Transform", GLFW_KEY_M);
    add("copy", "Copy", "Transform", GLFW_KEY_C);
    add("rotate", "Rotate", "Transform", GLFW_KEY_R);
    add("rotate3d", "Rotate in 3D", "Transform", GLFW_KEY_R, A);
    add("scale", "Scale", "Transform", GLFW_KEY_S);
    add("scale1d", "Scale one axis", "Transform", GLFW_KEY_S, A);
    add("mirror", "Mirror", "Transform", GLFW_KEY_M, A);
    add("linear_pattern", "Linear pattern", "Transform", GLFW_KEY_P, A);
    add("circular_pattern", "Circular pattern", "Transform", GLFW_KEY_C, A);
    add("sketch", "Sketch on a plane or face", "Sketch", GLFW_KEY_Q);
    add("line", "Polyline", "Sketch", GLFW_KEY_L);
    add("rectangle", "Rectangle", "Sketch", GLFW_KEY_B);
    add("circle", "Circle", "Sketch", GLFW_KEY_K);
    add("slot", "Slot", "Sketch", GLFW_KEY_T);
    add("arc", "Continue with arc", "Sketch", GLFW_KEY_A);
    add("offset", "Offset profile", "Sketch", GLFW_KEY_O, A);
    add("trim", "Trim profiles", "Sketch", GLFW_KEY_T, A);
    add("extrude", "Extrude profile", "Solid", GLFW_KEY_E);
    add("command_line", "Command line (type any command)", "Model", GLFW_KEY_SPACE);
    add("fillet", "Fillet selected edges", "Solid", GLFW_KEY_F, S);
    add("shell", "Shell (hollow) a body", "Solid", GLFW_KEY_S, S);
    add("revolve", "Revolve the open sketch", "Solid", GLFW_KEY_R, S);
    add("sweep", "Sweep the open sketch along a curve", "Solid", GLFW_KEY_W, S);
    add("loft", "Loft through sketches", "Solid", GLFW_KEY_L, S);
    add("box", "Box", "Solid", GLFW_KEY_B, S);
    add("curve", "NURBS curve through points", "Surface", GLFW_KEY_C, S);
    add("pushpull", "Push / pull face", "Solid", GLFW_KEY_P);
    add("hole", "Hole", "Solid", GLFW_KEY_D);
    add("pocket", "Pocket / boss", "Solid", GLFW_KEY_I);
    add("chamfer", "Chamfer", "Solid", GLFW_KEY_X);
    add("union", "Union", "Solid", GLFW_KEY_U);
    add("subtract", "Subtract", "Solid", GLFW_KEY_U, A);
    add("intersect", "Intersect", "Solid", GLFW_KEY_I, A);
    add("split", "Split", "Solid", GLFW_KEY_V);
    add("rail", "Rail / edit length", "Workshop", GLFW_KEY_W);
    add("bracket", "Connect rails", "Workshop", GLFW_KEY_J);
    add("mount", "Mount to rail", "Workshop", GLFW_KEY_N);
    add("gap", "Gap between two rails", "Workshop", GLFW_KEY_D, A);
    add("workshop", "Components, pins and BOM", "Workshop", GLFW_KEY_F8);
    add("frame", "Frame selection", "View", GLFW_KEY_F);
    add("frame_all", "Frame all", "View", GLFW_KEY_Z);
    add("frame_all_alt", "Frame all (alternate)", "View", GLFW_KEY_F, A);
    add("ortho", "Orthographic projection", "View", GLFW_KEY_O);
    add("edit_mode", "Cycle selection type", "View", GLFW_KEY_TAB);
    add("display_mode", "Cycle display mode", "View", GLFW_KEY_TAB, C);
    add("sidebar", "Show / hide sidebar", "View", GLFW_KEY_H);
    add("grid", "Show / hide grid", "View", GLFW_KEY_G);
    add("environment", "Environment drawer", "View", GLFW_KEY_F9);
    add("hdri_next", "Next HDRI", "View", GLFW_KEY_RIGHT, A);
    add("hdri_previous", "Previous HDRI", "View", GLFW_KEY_LEFT, A);
    add("layout1", "One viewport", "View", GLFW_KEY_1, A);
    add("layout2", "Two viewports", "View", GLFW_KEY_2, A);
    add("layout4", "Four viewports", "View", GLFW_KEY_4, A);
}
const Shortcut *Shortcuts::resolve(KeyChord chord) const {
    chord.mods &= GLFW_MOD_SHIFT | GLFW_MOD_CONTROL | GLFW_MOD_ALT | GLFW_MOD_SUPER;
    for (const auto &entry : entries_)
        if (entry.binding == chord)
            return &entry;
    return nullptr;
}
bool Shortcuts::assign(size_t index, KeyChord chord, std::string *error) {
    auto fail = [&](const std::string &message) {
        if (error)
            *error = message;
        return false;
    };
    if (index >= entries_.size())
        return fail("Unknown command");
    if (chord.mods & ~15)
        return fail("Unsupported modifier");
    if (chord.key != 0 && (label({chord.key, 0}) == "?" || chord.key == GLFW_KEY_HOME ||
                           chord.key == GLFW_KEY_ESCAPE || chord.key == GLFW_KEY_ENTER ||
                           chord.key == GLFW_KEY_KP_ENTER || chord.key == GLFW_KEY_BACKSPACE))
        return fail(
            "Home, Enter, Escape and Backspace stay available for navigation and numeric input");
    if (chord.key != 0 && chord.mods == 0 &&
        ((chord.key >= GLFW_KEY_0 && chord.key <= GLFW_KEY_9) || chord.key == GLFW_KEY_PERIOD ||
         chord.key == GLFW_KEY_MINUS || chord.key == GLFW_KEY_EQUAL))
        return fail("Unmodified numbers and numeric punctuation are reserved for dimensions");
    if (chord.key == 0)
        chord.mods = 0;
    for (size_t i = 0; i < entries_.size(); ++i)
        if (chord.key && i != index && entries_[i].binding == chord)
            return fail("Already assigned to " + entries_[i].name);
    entries_[index].binding = chord;
    if (error)
        error->clear();
    return true;
}
std::string Shortcuts::label(KeyChord chord) {
    if (!chord.key)
        return "Unassigned";
    std::string name;
    if (chord.key >= GLFW_KEY_A && chord.key <= GLFW_KEY_Z)
        name = char(chord.key);
    else if (chord.key >= GLFW_KEY_0 && chord.key <= GLFW_KEY_9)
        name = char(chord.key);
    else if (chord.key >= GLFW_KEY_F1 && chord.key <= GLFW_KEY_F25)
        name = "F" + std::to_string(chord.key - GLFW_KEY_F1 + 1);
    else
        switch (chord.key) {
        case GLFW_KEY_SPACE:
            name = "Space";
            break;
        case GLFW_KEY_TAB:
            name = "Tab";
            break;
        case GLFW_KEY_DELETE:
            name = "Delete";
            break;
        case GLFW_KEY_INSERT:
            name = "Insert";
            break;
        case GLFW_KEY_HOME:
            name = "Home";
            break;
        case GLFW_KEY_END:
            name = "End";
            break;
        case GLFW_KEY_PAGE_UP:
            name = "Page Up";
            break;
        case GLFW_KEY_PAGE_DOWN:
            name = "Page Down";
            break;
        case GLFW_KEY_LEFT:
            name = "Left";
            break;
        case GLFW_KEY_RIGHT:
            name = "Right";
            break;
        case GLFW_KEY_UP:
            name = "Up";
            break;
        case GLFW_KEY_DOWN:
            name = "Down";
            break;
        case GLFW_KEY_PERIOD:
            name = ".";
            break;
        case GLFW_KEY_MINUS:
            name = "-";
            break;
        case GLFW_KEY_EQUAL:
            name = "=";
            break;
        case GLFW_KEY_SLASH:
            name = "/";
            break;
        case GLFW_KEY_SEMICOLON:
            name = ";";
            break;
        default:
            return "?";
        }
    return std::string(chord.mods & GLFW_MOD_CONTROL ? "Ctrl+" : "") +
           (chord.mods & GLFW_MOD_ALT ? "Alt+" : "") +
           (chord.mods & GLFW_MOD_SHIFT ? "Shift+" : "") +
           (chord.mods & GLFW_MOD_SUPER ? "Super+" : "") + name;
}
std::string Shortcuts::path() {
    if (const char *config = std::getenv("XDG_CONFIG_HOME"); config && *config)
        return std::string(config) + "/carbon/shortcuts.conf";
    const char *home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/.config/carbon/shortcuts.conf";
}
bool Shortcuts::load(const std::string &path, std::string *error) {
    auto fail = [&](const std::string &message) {
        if (error)
            *error = message;
        return false;
    };
    std::ifstream file(path);
    if (!file)
        return fail("Shortcut file is unavailable");
    std::string header;
    if (!std::getline(file, header) || header != "carbon-shortcuts 1")
        return fail("Unsupported shortcut file version");
    Shortcuts candidate;
    // Clear default assignments before loading to allow swaps of default keys.
    for (auto &entry : candidate.entries_)
        entry.binding = {};
    std::set<std::string> seen;
    std::string line;
    while (std::getline(file, line)) {
        if (line.size() > 512)
            return fail("Oversized shortcut record");
        std::istringstream record(line);
        std::string id, extra;
        KeyChord chord;
        if (!(record >> id >> chord.key >> chord.mods) || (record >> extra))
            return fail("Malformed shortcut record");
        if (!seen.insert(id).second)
            return fail("Duplicate shortcut command");
        auto it = std::find_if(candidate.entries_.begin(), candidate.entries_.end(),
                               [&](const Shortcut &e) { return e.id == id; });
        if (it == candidate.entries_.end())
            return fail("Unknown shortcut command: " + id);
        if (!candidate.assign(size_t(it - candidate.entries_.begin()), chord, error))
            return false;
    }
    if (file.bad())
        return fail("Could not read shortcut file");
    // New commands can appear after a user saved their bindings. Keep every
    // saved chord and assign a new command's default only if it is still free.
    // Explicitly unassigned entries remain unassigned.
    for (auto &entry : candidate.entries_)
        if (!seen.count(entry.id) && !candidate.resolve(entry.command))
            entry.binding = entry.command;
    *this = std::move(candidate);
    if (error)
        error->clear();
    return true;
}
bool Shortcuts::save(const std::string &path, std::string *error) const {
    std::error_code ec;
    const auto target = std::filesystem::path(path);
    if (!target.parent_path().empty())
        std::filesystem::create_directories(target.parent_path(), ec);
    if (ec) {
        if (error)
            *error = ec.message();
        return false;
    }
    const auto temp = target.string() + ".tmp";
    std::ofstream file(temp, std::ios::trunc);
    file << "carbon-shortcuts 1\n";
    for (const auto &entry : entries_)
        file << entry.id << ' ' << entry.binding.key << ' ' << entry.binding.mods << '\n';
    file.close();
    if (!file) {
        if (error)
            *error = "Could not write shortcuts";
        return false;
    }
    std::filesystem::rename(temp, target, ec);
    if (ec) {
        if (error)
            *error = ec.message();
        return false;
    }
    if (error)
        error->clear();
    return true;
}
} // namespace photon
