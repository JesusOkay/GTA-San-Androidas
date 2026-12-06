// tools/vkprobe: adb-pushable Vulkan capability reporter for the vivo V2244.
//
// Usage (device):  vkprobe [--out /sdcard/vkprobe.txt]
// Prints the stage-0 capability report (queue families, extensions, BC/ASTC/
// ETC2/depth format support, limits) to stdout or the given file. Links only
// the Vulkan loader; no game code. Exit 0 with `ok: true` on success,
// exit 1 when Vulkan is unusable (the report still prints the reason).
#include "gfx/vk/vk_capabilities.hpp"

#include <cstdio>
#include <cstring>
#include <string>

int main(int argc, char** argv) {
    const char* out_path = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            out_path = argv[++i];
        } else {
            std::fprintf(stderr, "usage: vkprobe [--out PATH]\n");
            return 64;
        }
    }
    std::string report = ma::gfx::vk::probe_report();
    bool ok = report.find("ok: true") != std::string::npos;
    if (out_path) {
        if (FILE* f = std::fopen(out_path, "w")) {
            std::fwrite(report.data(), 1, report.size(), f);
            std::fclose(f);
        } else {
            std::fprintf(stderr, "vkprobe: cannot write %s\n", out_path);
            return 1;
        }
    } else {
        std::fwrite(report.data(), 1, report.size(), stdout);
    }
    return ok ? 0 : 1;
}
