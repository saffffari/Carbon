#include "vk_util.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#if defined(__linux__)
#include <limits.h>  // PATH_MAX
#include <unistd.h>  // readlink
#endif

namespace photon {

// Directory holding the running executable (Linux), or empty on failure.
static std::string exe_dir() {
#if defined(__linux__)
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0) return {};
    buf[n] = '\0';
    std::string p(buf);
    size_t slash = p.find_last_of('/');
    return (slash == std::string::npos) ? std::string{} : p.substr(0, slash);
#else
    return {};
#endif
}

static bool read_file(const std::string& path, std::vector<char>& out) {
    std::ifstream f(path, std::ios::ate | std::ios::binary);
    if (!f) return false;
    size_t size = (size_t)f.tellg();
    out.resize(size);
    f.seekg(0);
    f.read(out.data(), (std::streamsize)size);
    return true;
}

VkShaderModule load_shader(VkDevice dev, const char* name) {
    // Resolve a compiled SPIR-V shader by name (e.g. "point.vert.spv"). Prefer a
    // `shaders/` dir next to the executable (so a copied/installed binary works),
    // then fall back to the baked build path (the in-place dev workflow). On miss,
    // fail with a message that names where we looked — not a bare abort().
    std::vector<char> code;
    std::string dir = exe_dir();
    bool found = (!dir.empty() && read_file(dir + "/shaders/" + name, code)) ||
                 read_file(std::string(PHOTON_SHADER_DIR) + "/" + name, code);
    if (!found) {
        std::fprintf(stderr,
                     "[photon] FATAL: cannot find shader '%s'.\n"
                     "         Looked in '<exe-dir>/shaders' and '%s'.\n"
                     "         Run photon from its build dir, or place the compiled .spv\n"
                     "         files in a 'shaders/' folder next to the binary.\n",
                     name, PHOTON_SHADER_DIR);
        std::exit(1);
    }

    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = code.size();
    ci.pCode = reinterpret_cast<const uint32_t*>(code.data());
    VkShaderModule m{};
    VK_CHECK(vkCreateShaderModule(dev, &ci, nullptr, &m));
    return m;
}

} // namespace photon
