#pragma once

#include "formats.hpp"

#include <cstdint>

namespace ma::gfx {

// Decodes one mip level of BC1 (DXT1), BC2 (DXT3) or BC3 (DXT5) blocks into
// R,G,B,A bytes, for GPUs whose OpenGL ES driver lacks S3TC (most phones).
// `src_pitch` is the byte length of one row of 4x4 blocks, as D3D9 locks it;
// `dst` must hold width * height * 4 bytes (rows of width * 4 bytes).
void decode_bc(GpuFormat format, const uint8_t* src, uint32_t src_pitch, uint32_t width, uint32_t height,
               uint8_t* dst);

}
