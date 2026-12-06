#pragma once

// Async texture decode/convert fan-out (docs/modern/08-threading.md, task T4b).
//
// Design (ponytail ultra: smallest complete change): no background upload
// queue, no draw-side fence. Each UnlockRect's decode/convert is fanned out
// across workers in row chunks and the caller waits before returning, so
// Lock/Unlock semantics are unchanged (the game may reuse its lock buffer the
// moment UnlockRect returns) and every GL call stays on the game thread. The
// completion point before the first draw that samples the texture is therefore
// the UnlockRect return itself; no draw/present call site needs to change.
//
// All functions are safe to call with 0 workers (they run inline) and from
// any thread. The enabled flag is written by the D3D9 upload path (game
// thread) and read by both upload paths (game thread).
#include "gfx/formats.hpp"
#include "jobs/job_system.hpp"

#include <cstdint>
#include <string>

namespace ma::host::jobs {

// Worker pool for texture decode/convert. Meyers singleton: topology is read
// once under the Auto policy (big-core count, clamped, never pinned), workers
// park on a condition_variable.
JobSystem& texture_worker_pool();

// Master switch, set from the threading.async_textures setting by the D3D9
// upload path. Defaults to off: byte-identical synchronous behaviour.
void set_async_textures_enabled(bool on);
bool async_textures_enabled();

// Levels with fewer pixels than this decode inline: worker fan-out costs more
// than it saves there (tuned by the tests/jobs bench on 512x512 DXT5).
uint32_t async_texture_min_pixels();

// Decode one BC1/2/3 level into dst (rows of w * 4 RGBA bytes, as
// renderer_gles.cpp upload() feeds glTexSubImage2D). When enabled, large
// enough, and workers exist, block-row bands are decoded on workers and this
// waits for them; otherwise it is a single decode_bc call. Byte-identical
// either way: bands split on 4-row block boundaries, and blocks are
// independent, so band output equals full-image output texel for texel.
void decode_bc_parallel(JobSystem& js, ma::gfx::GpuFormat format, const uint8_t* src, uint32_t src_pitch,
                        uint32_t width, uint32_t height, uint8_t* dst);

// Convert one level into dst (rows of dst_pitch BGRA bytes, as d3d9.cpp
// upload_level() feeds upload()). Same fan-out contract as above, split on
// pixel rows; convert_to_bgra8 rows are independent. Unconverted formats
// (a8r8g8b8) are a plain row copy, always inline.
void convert_parallel(JobSystem& js, uint32_t d3d_format, const uint8_t* src, uint32_t src_pitch, uint32_t width,
                      uint32_t height, uint8_t* dst, uint32_t dst_pitch);

// Logcat counters for the on-device check: a TEXJOBS line every 512 levels.
void async_texture_note(bool parallel);
std::string async_texture_stats_line();
uint64_t async_texture_parallel_levels();
uint64_t async_texture_sync_levels();

}  // namespace ma::host::jobs
