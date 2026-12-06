#include "texture_jobs.hpp"

#include "gfx/bc_decode.hpp"
#include "gfx/formats.hpp"

#include <algorithm>
#include <cstring>

namespace ma::host::jobs {

LevelOutput convert_level_sync(const LevelInput& in) {
    LevelOutput out;
    if (in.src == nullptr || in.width == 0 || in.height == 0) {
        return out;
    }
    const uint32_t w = in.width;
    const uint32_t h = in.height;
    const ma::gfx::FormatInfo fi = ma::gfx::format_info(in.d3d_format);
    if (fi.compressed) {
        // Mirrors renderer_gles.cpp upload: decode_bc into w*h*4 RGBA bytes.
        out.dst_pitch = w * 4;
        out.bytes.resize(static_cast<size_t>(out.dst_pitch) * h);
        ma::gfx::decode_bc(fi.gpu, in.src, in.src_pitch, w, h, out.bytes.data());
        return out;
    }
    if (ma::gfx::needs_conversion(in.d3d_format)) {
        // Mirrors d3d9.cpp upload_level: convert_to_bgra8 into w*h*4 BGRA bytes.
        out.dst_pitch = w * 4;
        out.bytes.resize(static_cast<size_t>(out.dst_pitch) * h);
        ma::gfx::convert_to_bgra8(in.d3d_format, in.src, in.src_pitch, w, h, out.bytes.data(), out.dst_pitch);
        return out;
    }
    // Unconverted (a8r8g8b8): upload_level passes the pointer through, so the
    // async version owns an exact row copy with the same pitch.
    const uint32_t min_row = fi.bytes ? w * fi.bytes : w * 4;
    const uint32_t src_row = in.src_pitch ? in.src_pitch : min_row;
    out.dst_pitch = std::max(src_row, min_row);
    out.bytes.resize(static_cast<size_t>(out.dst_pitch) * h);
    const uint32_t copy = std::min(src_row, min_row);
    for (uint32_t y = 0; y < h; ++y) {
        std::memcpy(out.bytes.data() + static_cast<size_t>(y) * out.dst_pitch,
                    in.src + static_cast<size_t>(y) * src_row, copy);
    }
    return out;
}

JobSystem::Job submit_texture_level(JobSystem& js, const LevelInput& in, LevelOutput& out) {
    return js.submit([in, &out] { out = convert_level_sync(in); });
}

}  // namespace ma::host::jobs
