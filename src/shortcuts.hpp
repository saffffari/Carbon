#pragma once
#include <string>
#include <vector>

namespace photon {
struct KeyChord {
    int key = 0, mods = 0;
    bool operator==(const KeyChord &) const = default;
};
struct Shortcut {
    std::string id, name, group;
    KeyChord binding, command;
};
// Stable command IDs persist independently of the labels or keyboard layout.
// The canonical chord dispatches through the existing manual command path.
class Shortcuts {
  public:
    Shortcuts();
    const std::vector<Shortcut> &entries() const { return entries_; }
    const Shortcut *resolve(KeyChord chord) const;
    bool assign(size_t index, KeyChord chord, std::string *error);
    void reset();
    bool load(const std::string &path, std::string *error);
    bool save(const std::string &path, std::string *error) const;
    static std::string path();
    static std::string label(KeyChord chord);

  private:
    std::vector<Shortcut> entries_;
};
} // namespace photon
