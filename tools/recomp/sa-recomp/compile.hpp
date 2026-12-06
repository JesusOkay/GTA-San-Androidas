#pragma once

#include "target.hpp"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <vector>
#include <string>

namespace ma::recomp {

struct CompileOptions {
    std::filesystem::path input;
    std::filesystem::path runtime_bc;
    std::filesystem::path output;
    Target target = Target::MacOS;
    unsigned android_api = kAndroidApiDefault;
    int opt_level = 2;
    size_t max_optimized_instructions = 200000;
    // Traces above this many IR instructions are not compiled: their body
    // becomes a call to __remill_missing_block, which runs them in the host's
    // x86 interpreter. 0 disables it (the macOS default).
    size_t interpret_over = 0;
    bool emit_ir = false;
    std::vector<uint32_t> tso;
};

std::expected<void, std::string> compile_module(const CompileOptions& options);

}
