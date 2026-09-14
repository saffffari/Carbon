#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace photon {
// One-shot reveal: do not fight manual tree scrolling/collapse every frame.
struct SelectionReveal {
    std::string document;
    std::vector<uint32_t> ids;
    uint64_t epoch = 0;
    int update(const std::string& file, const std::vector<uint32_t>& selected, uint64_t event = 0) {
        const bool changed = file != document || selected != ids || event != epoch;
        document = file; ids = selected; epoch = event;
        return changed && !ids.empty() ? static_cast<int>(ids.back()) : -1;
    }
    static bool contains(const std::string& folder, const std::string& group) {
        return group == folder || (group.size() > folder.size() &&
            group.compare(0, folder.size(), folder) == 0 && group[folder.size()] == '/');
    }
};
}
