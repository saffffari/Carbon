#include "shortcuts.hpp"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>
int main() {
    using namespace photon;
    int failures = 0, checks = 0;
    auto check = [&](bool condition, const char *name) {
        ++checks;
        if (!condition) {
            ++failures;
            std::cerr << name << '\n';
        }
    };
    Shortcuts s;
    std::string error;
    check(s.resolve({GLFW_KEY_M, 0})->id == "move", "default dispatch");
    check(!s.resolve({GLFW_KEY_M, GLFW_MOD_CONTROL}), "exact modifier match");
    size_t move = 0;
    for (size_t i = 0; i < s.entries().size(); ++i)
        if (s.entries()[i].id == "move")
            move = i;
    check(!s.assign(move, {GLFW_KEY_C, 0}, &error), "conflict rejected");
    check(!s.assign(move, {GLFW_KEY_HOME, 0}, &error), "Home reserved");
    check(!s.assign(move, {GLFW_KEY_ENTER, 0}, &error), "Enter reserved");
    check(!s.assign(move, {GLFW_KEY_5, 0}, &error), "numeric input reserved");
    check(s.assign(move, {GLFW_KEY_F6, GLFW_MOD_SHIFT}, &error), "rebind succeeds");
    check(!s.resolve({GLFW_KEY_M, 0}), "old binding disabled");
    check(s.resolve({GLFW_KEY_F6, GLFW_MOD_SHIFT})->command.key == GLFW_KEY_M,
          "canonical dispatch retained");
    auto path = std::filesystem::temp_directory_path() /
                ("carbon-shortcuts-test-" + std::to_string(getpid()));
    std::filesystem::create_directory(path);
    check(s.save((path / "keys").string(), &error), "save");
    Shortcuts restored;
    check(restored.load((path / "keys").string(), &error), "reload");
    check(restored.resolve({GLFW_KEY_F6, GLFW_MOD_SHIFT}) != nullptr, "custom binding persisted");
    std::ofstream(path / "bad") << "carbon-shortcuts 1\nmove 65 0\ncopy 65 0\n";
    check(!restored.load((path / "bad").string(), &error), "invalid file rejected");
    check(restored.resolve({GLFW_KEY_F6, GLFW_MOD_SHIFT}) != nullptr, "failed load is atomic");
    check(!s.save((path / "keys" / "child").string(), &error), "write failure reported");
    std::ofstream(path / "older") << "carbon-shortcuts 1\nmove 295 1\n";
    check(restored.load((path / "older").string(), &error), "older command set migrates");
    check(restored.resolve({GLFW_KEY_F5, 0})->id == "nurbs", "new command gets free default");
    check(restored.resolve({GLFW_KEY_F6, GLFW_MOD_SHIFT})->id == "move",
          "migration keeps user chord");
    check(s.assign(move, {}, &error) && !s.resolve({GLFW_KEY_F6, GLFW_MOD_SHIFT}), "unassign");
    std::filesystem::remove_all(path);
    std::cout << "shortcuts_test: " << checks << " checks, " << failures << " failures\n";
    return failures ? 1 : 0;
}
