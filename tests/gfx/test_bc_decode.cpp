// Hand-built BC1/BC2/BC3 blocks with expected texels derived from the format
// (565 expansion, 2/3-1/3 interpolation, BC1 punch-through, BC3 6/8 alpha).
#include "gfx/bc_decode.hpp"

#include "check.hpp"

#include <array>
#include <cstdint>

namespace {

using ma::gfx::GpuFormat;

std::array<uint8_t, 4> px(const std::array<uint8_t, 64>& img, int i) { return {img[4 * i], img[4 * i + 1], img[4 * i + 2], img[4 * i + 3]}; }

void test_bc1() {
    // color0 red (0xF800) > color1 blue (0x001F): four-color mode.
    // indices: texel0=0, texel1=1, texel2=2, texel3=3, rest 0.
    const uint8_t block[8] = {0x00, 0xF8, 0x1F, 0x00, 0b11100100, 0, 0, 0};
    std::array<uint8_t, 64> img{};
    ma::gfx::decode_bc(GpuFormat::bc1, block, 8, 4, 4, img.data());
    CHECK((px(img, 0) == std::array<uint8_t, 4>{255, 0, 0, 255}));
    CHECK((px(img, 1) == std::array<uint8_t, 4>{0, 0, 255, 255}));
    CHECK((px(img, 2) == std::array<uint8_t, 4>{170, 0, 85, 255}));
    CHECK((px(img, 3) == std::array<uint8_t, 4>{85, 0, 170, 255}));
    CHECK((px(img, 15) == std::array<uint8_t, 4>{255, 0, 0, 255}));

    // color0 <= color1: three colors + transparent black at index 3.
    const uint8_t punch[8] = {0x1F, 0x00, 0x00, 0xF8, 0b11100100, 0, 0, 0};
    ma::gfx::decode_bc(GpuFormat::bc1, punch, 8, 4, 4, img.data());
    // BC HW rounds to nearest: (255 + 1) / 2 = 128.
    CHECK((px(img, 2) == std::array<uint8_t, 4>{128, 0, 128, 255}));
    CHECK((px(img, 3) == std::array<uint8_t, 4>{0, 0, 0, 0}));
}

void test_bc2_bc3() {
    // BC2: explicit 4-bit alpha (texel0 = 0xF, texel1 = 0x8), white color block.
    uint8_t bc2[16] = {0x8F, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};
    std::array<uint8_t, 64> img{};
    ma::gfx::decode_bc(GpuFormat::bc2, bc2, 16, 4, 4, img.data());
    CHECK((px(img, 0) == std::array<uint8_t, 4>{255, 255, 255, 255}));
    CHECK((px(img, 1) == std::array<uint8_t, 4>{255, 255, 255, 136}));
    CHECK(img[4 * 2 + 3] == 0);

    // BC3 eight-alpha mode: a0=255 > a1=0; texel0 idx0, texel1 idx1, texel2 idx2.
    // index bits: 000 001 010 -> 0b010001000 = 0x88, 0x00.
    uint8_t bc3[16] = {255, 0, 0x88, 0x00, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};
    ma::gfx::decode_bc(GpuFormat::bc3, bc3, 16, 4, 4, img.data());
    // BC3 HW rounds to nearest: (6*255)/7 = 218.57 -> 219.
    CHECK(img[3] == 255 && img[7] == 0 && img[11] == 219);
    // Six-alpha mode: a0=0 <= a1=255; texel0 idx6 -> 0, texel1 idx7 -> 255.
    uint8_t six[16] = {0, 255, 0b00111110, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};
    ma::gfx::decode_bc(GpuFormat::bc3, six, 16, 4, 4, img.data());
    CHECK(img[3] == 0 && img[7] == 255);
}

void test_partial_level() {
    // A 2x1 mip level still comes in one 4x4 block; only 2 texels are written.
    const uint8_t block[8] = {0x00, 0xF8, 0x1F, 0x00, 0b00000100, 0, 0, 0};
    std::array<uint8_t, 8 + 4> img{};
    img[8] = 0xAB;
    ma::gfx::decode_bc(GpuFormat::bc1, block, 8, 2, 1, img.data());
    CHECK(img[0] == 255 && img[4] == 0 && img[6] == 255);
    CHECK(img[8] == 0xAB);
}

}

int main() {
    test_bc1();
    test_bc2_bc3();
    test_partial_level();
    return ma::test::finish("test_bc_decode");
}
