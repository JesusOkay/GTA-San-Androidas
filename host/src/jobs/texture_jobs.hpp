#pragma once

#include "jobs/job_system.hpp"

#include <cstdint>
#include <vector>

namespace ma::host::jobs {

// One texture mip level, as locked by d3d9.cpp (guest bytes, D3D pitch).
struct LevelInput {
    uint32_t d3d_format = 0;       // D3D9 format id (ma::gfx::d3d::fmt::*)
    const uint8_t* src = nullptr;  // locked mip bytes; must outlive the job
    uint32_t src_pitch = 0;        // bytes per source row (BC: bytes per block row)
    uint32_t width = 0;
    uint32_t height = 0;
};

// Converted level, owned by the caller. `bytes` holds rows of `dst_pitch`:
// RGBA8 for BC1/2/3 (as renderer_gles.cpp upload feeds glTexSubImage2D),
// BGRA8 for converted formats (as d3d9.cpp upload_level feeds upload).
struct LevelOutput {
    std::vector<uint8_t> bytes;
    uint32_t dst_pitch = 0;
};

// Synchronous conversion. Byte-identical to the synchronous paths for the
// same input: BCn via ma::gfx::decode_bc, the rest via
// ma::gfx::needs_conversion/convert_to_bgra8, else a row copy.
LevelOutput convert_level_sync(const LevelInput& in);

// Async conversion on a worker; `out` is fully written before the returned
// job completes. `in.src` and `out` must stay alive until job.wait().
JobSystem::Job submit_texture_level(JobSystem& js, const LevelInput& in, LevelOutput& out);

}  // namespace ma::host::jobs
