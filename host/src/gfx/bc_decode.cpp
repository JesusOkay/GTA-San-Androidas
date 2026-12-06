#include "bc_decode.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace ma::gfx {

namespace {

using Rgba = std::array<uint8_t, 4>;

Rgba expand565(uint16_t c) {
    uint8_t r = static_cast<uint8_t>((c >> 11) & 31);
    uint8_t g = static_cast<uint8_t>((c >> 5) & 63);
    uint8_t b = static_cast<uint8_t>(c & 31);
    return {static_cast<uint8_t>((r << 3) | (r >> 2)), static_cast<uint8_t>((g << 2) | (g >> 4)),
            static_cast<uint8_t>((b << 3) | (b >> 2)), 255};
}

// Metal samples BC natively, whose interpolation rounds to nearest; the CPU
// decode must match that exactly or an alpha-test texel lands on the wrong
// side of the threshold (1 px shadow/corona edge that flickers with LOD).
uint8_t mix(uint8_t a, uint8_t b, int wa, int wb, int div) { return static_cast<uint8_t>((wa * a + wb * b + div / 2) / div); }

// Color part of every BCn block. BC1 alone uses the 3-color + transparent
// mode when color0 <= color1; BC2/BC3 always interpolate four colors.
void color_block(const uint8_t* block, bool bc1, Rgba out[16]) {
    uint16_t c0 = static_cast<uint16_t>(block[0] | (block[1] << 8));
    uint16_t c1 = static_cast<uint16_t>(block[2] | (block[3] << 8));
    Rgba p[4];
    p[0] = expand565(c0);
    p[1] = expand565(c1);
    if (!bc1 || c0 > c1) {
        for (int i = 0; i < 3; ++i) {
            p[2][i] = mix(p[0][i], p[1][i], 2, 1, 3);
            p[3][i] = mix(p[0][i], p[1][i], 1, 2, 3);
        }
        p[2][3] = p[3][3] = 255;
    } else {
        for (int i = 0; i < 3; ++i) {
            p[2][i] = mix(p[0][i], p[1][i], 1, 1, 2);
        }
        p[2][3] = 255;
        p[3] = {0, 0, 0, 0};
    }
    uint32_t bits = static_cast<uint32_t>(block[4] | (block[5] << 8) | (block[6] << 16)) |
                    (static_cast<uint32_t>(block[7]) << 24);
    for (int i = 0; i < 16; ++i) {
        out[i] = p[(bits >> (2 * i)) & 3];
    }
}

void explicit_alpha(const uint8_t* block, Rgba out[16]) {
    for (int i = 0; i < 16; ++i) {
        uint8_t nibble = static_cast<uint8_t>((block[i / 2] >> ((i & 1) * 4)) & 15);
        out[i][3] = static_cast<uint8_t>(nibble * 17);
    }
}

void interpolated_alpha(const uint8_t* block, Rgba out[16]) {
    uint8_t a[8];
    a[0] = block[0];
    a[1] = block[1];
    if (a[0] > a[1]) {
        for (int i = 1; i < 7; ++i) {
            a[i + 1] = static_cast<uint8_t>((((7 - i) * a[0] + i * a[1]) + 3) / 7);
        }
    } else {
        for (int i = 1; i < 5; ++i) {
            a[i + 1] = static_cast<uint8_t>((((5 - i) * a[0] + i * a[1]) + 2) / 5);
        }
        a[6] = 0;
        a[7] = 255;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) {
        bits |= static_cast<uint64_t>(block[2 + i]) << (8 * i);
    }
    for (int i = 0; i < 16; ++i) {
        out[i][3] = a[(bits >> (3 * i)) & 7];
    }
}

}

void decode_bc(GpuFormat format, const uint8_t* src, uint32_t src_pitch, uint32_t width, uint32_t height,
               uint8_t* dst) {
    const uint32_t block_bytes = format == GpuFormat::bc1 ? 8 : 16;
    const uint32_t bw = (width + 3) / 4;
    const uint32_t bh = (height + 3) / 4;
    Rgba texels[16];
    for (uint32_t by = 0; by < bh; ++by) {
        const uint8_t* row = src + static_cast<size_t>(by) * src_pitch;
        for (uint32_t bx = 0; bx < bw; ++bx) {
            const uint8_t* block = row + static_cast<size_t>(bx) * block_bytes;
            switch (format) {
            case GpuFormat::bc1: color_block(block, true, texels); break;
            case GpuFormat::bc2:
                color_block(block + 8, false, texels);
                explicit_alpha(block, texels);
                break;
            default:
                color_block(block + 8, false, texels);
                interpolated_alpha(block, texels);
                break;
            }
            for (uint32_t y = 0; y < 4 && by * 4 + y < height; ++y) {
                for (uint32_t x = 0; x < 4 && bx * 4 + x < width; ++x) {
                    std::memcpy(dst + (static_cast<size_t>(by * 4 + y) * width + bx * 4 + x) * 4, texels[y * 4 + x].data(),
                                4);
                }
            }
        }
    }
}

}
