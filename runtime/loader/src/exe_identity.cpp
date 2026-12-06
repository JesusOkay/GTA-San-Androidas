#include "macandreas/exe_identity.hpp"

#include "macandreas/pe_image.hpp"

#ifdef __APPLE__
#include <CommonCrypto/CommonDigest.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <format>
#include <optional>

namespace ma::exe {

namespace {

struct KnownBuild {
    std::string_view name;
    uint64_t size;
    std::string_view sha256;
    Support support;
};

constexpr std::array kKnownBuilds = {
    KnownBuild{"1.0 US", kSupportedSize, kSupportedSha256, Support::supported},
    KnownBuild{"Steam release", 5971456, "15e3cfedba9a841df67d8194e7249afb493b0e10d6138fb8ebab2c136e543efb",
               Support::unsupported_known},
};

constexpr std::string_view kRequirement =
    "MacAndreas requires the GTA: San Andreas 1.0 US executable (gta_sa.exe, 14,383,616 bytes).";

constexpr std::string_view kDowngradeAdvice =
    "Downgrade your installation to 1.0 US, then select the resulting gta_sa.exe.";

std::string lower(std::string_view s) {
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::optional<std::filesystem::path> find_case_insensitive(const std::filesystem::path& dir, std::string_view name) {
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.is_regular_file(ec) && lower(entry.path().filename().string()) == name) {
            return entry.path();
        }
    }
    return std::nullopt;
}

}

#ifndef __APPLE__
namespace {

// FIPS 180-4 SHA-256 for hosts without CommonCrypto (Linux tools, Android
// runtime: the NDK ships no libcrypto). Verified by test_pe_synthetic.
constexpr std::array<uint32_t, 64> kSha256K = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

constexpr uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void sha256_block(std::array<uint32_t, 8>& h, const uint8_t* p) {
    std::array<uint32_t, 64> w{};
    for (int i = 0; i < 16; ++i) {
        w[i] = (uint32_t(p[i * 4]) << 24) | (uint32_t(p[i * 4 + 1]) << 16) | (uint32_t(p[i * 4 + 2]) << 8) |
               uint32_t(p[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t t1 = k + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kSha256K[i] + w[i];
        uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        k = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e, h[5] += f, h[6] += g, h[7] += k;
}

std::array<uint8_t, 32> sha256_portable(std::span<const uint8_t> data) {
    std::array<uint32_t, 8> h = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    size_t full = data.size() / 64 * 64;
    for (size_t off = 0; off < full; off += 64) {
        sha256_block(h, data.data() + off);
    }
    std::array<uint8_t, 128> tail{};
    size_t rest = data.size() - full;
    std::copy_n(data.data() + full, rest, tail.begin());
    tail[rest] = 0x80;
    size_t tail_len = rest + 9 <= 64 ? 64 : 128;
    uint64_t bits = static_cast<uint64_t>(data.size()) * 8;
    for (int i = 0; i < 8; ++i) {
        tail[tail_len - 1 - i] = static_cast<uint8_t>(bits >> (i * 8));
    }
    for (size_t off = 0; off < tail_len; off += 64) {
        sha256_block(h, tail.data() + off);
    }
    std::array<uint8_t, 32> out{};
    for (int i = 0; i < 8; ++i) {
        out[i * 4] = static_cast<uint8_t>(h[i] >> 24);
        out[i * 4 + 1] = static_cast<uint8_t>(h[i] >> 16);
        out[i * 4 + 2] = static_cast<uint8_t>(h[i] >> 8);
        out[i * 4 + 3] = static_cast<uint8_t>(h[i]);
    }
    return out;
}

}
#endif

std::string sha256_hex(std::span<const uint8_t> data) {
    std::array<uint8_t, 32> digest{};
#ifdef __APPLE__
    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    constexpr size_t kChunk = 1u << 20;
    for (size_t offset = 0; offset < data.size(); offset += kChunk) {
        size_t n = std::min(kChunk, data.size() - offset);
        CC_SHA256_Update(&ctx, data.data() + offset, static_cast<CC_LONG>(n));
    }
    CC_SHA256_Final(digest.data(), &ctx);
#else
    digest = sha256_portable(data);
#endif
    std::string out;
    out.reserve(digest.size() * 2);
    for (uint8_t b : digest) {
        out += std::format("{:02x}", b);
    }
    return out;
}

Identity identify(std::span<const uint8_t> data) {
    Identity id;
    id.size = data.size();
    id.sha256 = sha256_hex(data);
    for (const auto& known : kKnownBuilds) {
        if (known.size == id.size && known.sha256 == id.sha256) {
            id.support = known.support;
            id.build = known.name;
            id.message = known.support == Support::supported
                             ? std::string("Supported executable.")
                             : std::format("This is the {} of GTA: San Andreas, which MacAndreas does not support. {}",
                                           known.name, kDowngradeAdvice);
            return id;
        }
    }
    id.support = Support::unknown;
    auto image = pe::parse(data);
    if (!image) {
        id.build = "not a PE executable";
        id.message = std::format("{} This file is not a Windows executable ({}).", kRequirement, image.error());
    } else if (id.size == kSupportedSize) {
        id.build = "modified 1.0 US";
        id.message = std::format("{} This file has the 1.0 US size but different contents; it has been modified. "
                                 "Restore an unmodified gta_sa.exe.",
                                 kRequirement);
    } else {
        id.build = "unrecognized";
        id.message = std::format("{} This executable is not recognized (size {} bytes). If it is another release of "
                                 "the game: {}",
                                 kRequirement, id.size, kDowngradeAdvice);
    }
    return id;
}

std::expected<std::filesystem::path, std::string> locate_exe(const std::filesystem::path& file_or_dir) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(file_or_dir, ec)) {
        return file_or_dir;
    }
    if (!std::filesystem::is_directory(file_or_dir, ec)) {
        return std::unexpected(std::format("{} does not exist", file_or_dir.string()));
    }
    for (std::string_view candidate : {"gta_sa.exe", "gta-sa.exe"}) {
        if (auto found = find_case_insensitive(file_or_dir, candidate)) {
            return *found;
        }
    }
    return std::unexpected(std::format("no gta_sa.exe found in {}", file_or_dir.string()));
}

std::string_view support_name(Support s) {
    switch (s) {
        case Support::supported:
            return "supported";
        case Support::unsupported_known:
            return "unsupported";
        case Support::unknown:
            return "unknown";
    }
    return "unknown";
}

}
