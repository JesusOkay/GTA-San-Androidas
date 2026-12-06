#pragma once

// Spatial-upscaler fragment shaders shared by the GLES (ANGLE) and native
// Vulkan backends. Each kernel is ONE body; fragment() prepends the per-API
// declarations (sampler, parameter block, varyings) so the GLES uniform path
// and the Vulkan push-constant path cannot drift apart. Header-only so the
// Linux tests (glslangValidator, both APIs) include it without a GL/VK dep.
//
// Parameters (identical meaning on both APIs, see upscale_params() in post.hpp):
//   u_params: Easu/Bicubic (inW, inH, 1/inW, 1/inH); Rcas (1/outW, 1/outH,
//             2^-sharpness, 0); Fxaa (1/outW, 1/outH, 0, 0)
//   u_viewport / u_edge: Sgsr1 (1/inW, 1/inH, inW, inH) / (threshold, sharp)
// Texture rows are D3D top-first at v=0 on both backends: the quad never
// mirrors (see renderer_gles.cpp upscale_quad, vk upscale_pass).
// FSR1 EASU/RCAS: AMD FidelityFX FSR 1, MIT (THIRD_PARTY_FSR1.md). SGSR1:
// Qualcomm, BSD-3-Clause (THIRD_PARTY_SGSR1.md).

#include <string>

namespace ma::gfx::upscale_glsl {

enum class Kernel { Easu, Rcas, Sgsr1, Bicubic, Fxaa };

inline constexpr const char* kEasuBody = R"(
vec3 loadTap(vec2 pixel) {
  return textureLod(t, (pixel + 0.5) * u_params.zw, 0.0).rgb;
}
float luma(vec3 c) { return c.g + 0.5 * (c.r + c.b); }

void easuSet(inout vec2 dir, inout float len, vec2 pp, float w,
             float lA, float lB, float lC, float lD, float lE) {
  float dc = lD - lC;
  float cb = lC - lB;
  float lenX = 1.0 / max(max(abs(dc), abs(cb)), 1.0e-6);
  float dirX = lD - lB;
  dir.x += dirX * w;
  lenX = clamp(abs(dirX) * lenX, 0.0, 1.0);
  len += lenX * lenX * w;
  float ec = lE - lC;
  float ca = lC - lA;
  float lenY = 1.0 / max(max(abs(ec), abs(ca)), 1.0e-6);
  float dirY = lE - lA;
  dir.y += dirY * w;
  lenY = clamp(abs(dirY) * lenY, 0.0, 1.0);
  len += lenY * lenY * w;
}

void easuTap(inout vec3 color, inout float weight, vec2 off,
             vec2 dir, vec2 len, float lobe, float clipP, vec3 tap) {
  vec2 v;
  v.x = dot(off, dir);
  v.y = dot(off, vec2(-dir.y, dir.x));
  v *= len;
  float d2 = min(dot(v, v), clipP);
  float base = 0.4 * d2 - 1.0;
  float window = lobe * d2 - 1.0;
  base *= base;
  window *= window;
  base = 1.5625 * base - 0.5625;
  float tapW = base * window;
  color += tap * tapW;
  weight += tapW;
}

void main() {
  vec2 position = v_uv * u_params.xy - 0.5;
  vec2 basePixel = floor(position);
  vec2 pp = position - basePixel;

  vec3 b = loadTap(basePixel + vec2( 0.0, -1.0));
  vec3 c = loadTap(basePixel + vec2( 1.0, -1.0));
  vec3 e = loadTap(basePixel + vec2(-1.0,  0.0));
  vec3 f = loadTap(basePixel + vec2( 0.0,  0.0));
  vec3 g = loadTap(basePixel + vec2( 1.0,  0.0));
  vec3 h = loadTap(basePixel + vec2( 2.0,  0.0));
  vec3 i = loadTap(basePixel + vec2(-1.0,  1.0));
  vec3 j = loadTap(basePixel + vec2( 0.0,  1.0));
  vec3 k = loadTap(basePixel + vec2( 1.0,  1.0));
  vec3 l = loadTap(basePixel + vec2( 2.0,  1.0));
  vec3 n = loadTap(basePixel + vec2( 0.0,  2.0));
  vec3 o2 = loadTap(basePixel + vec2( 1.0,  2.0));

  float bL = luma(b), cL = luma(c), eL = luma(e), fL = luma(f);
  float gL = luma(g), hL = luma(h), iL = luma(i), jL = luma(j);
  float kL = luma(k), lL = luma(l), nL = luma(n), oL = luma(o2);

  vec2 dir = vec2(0.0);
  float edgeLen = 0.0;
  easuSet(dir, edgeLen, pp, (1.0 - pp.x) * (1.0 - pp.y), bL, eL, fL, gL, jL);
  easuSet(dir, edgeLen, pp, pp.x * (1.0 - pp.y), cL, fL, gL, hL, kL);
  easuSet(dir, edgeLen, pp, (1.0 - pp.x) * pp.y, fL, iL, jL, kL, nL);
  easuSet(dir, edgeLen, pp, pp.x * pp.y, gL, jL, kL, lL, oL);

  float d2len = dot(dir, dir);
  if (d2len < (1.0 / 32768.0)) {
    dir = vec2(1.0, 0.0);
  } else {
    dir *= inversesqrt(d2len);
  }

  edgeLen = edgeLen * 0.5;
  edgeLen *= edgeLen;
  float stretch = 1.0 / max(max(abs(dir.x), abs(dir.y)), 1.0e-6);
  vec2 anisoLen = vec2(1.0 + (stretch - 1.0) * edgeLen, 1.0 - 0.5 * edgeLen);
  float lobe = 0.5 + (0.21 - 0.5) * edgeLen;
  float clipP = 1.0 / lobe;

  vec3 mn = min(min(f, g), min(j, k));
  vec3 mx = max(max(f, g), max(j, k));
  vec3 acc = vec3(0.0);
  float accW = 0.0;
  easuTap(acc, accW, vec2( 0.0, -1.0) - pp, dir, anisoLen, lobe, clipP, b);
  easuTap(acc, accW, vec2( 1.0, -1.0) - pp, dir, anisoLen, lobe, clipP, c);
  easuTap(acc, accW, vec2(-1.0,  1.0) - pp, dir, anisoLen, lobe, clipP, i);
  easuTap(acc, accW, vec2( 0.0,  1.0) - pp, dir, anisoLen, lobe, clipP, j);
  easuTap(acc, accW, vec2( 0.0,  0.0) - pp, dir, anisoLen, lobe, clipP, f);
  easuTap(acc, accW, vec2(-1.0,  0.0) - pp, dir, anisoLen, lobe, clipP, e);
  easuTap(acc, accW, vec2( 1.0,  1.0) - pp, dir, anisoLen, lobe, clipP, k);
  easuTap(acc, accW, vec2( 2.0,  1.0) - pp, dir, anisoLen, lobe, clipP, l);
  easuTap(acc, accW, vec2( 2.0,  0.0) - pp, dir, anisoLen, lobe, clipP, h);
  easuTap(acc, accW, vec2( 1.0,  0.0) - pp, dir, anisoLen, lobe, clipP, g);
  easuTap(acc, accW, vec2( 1.0,  2.0) - pp, dir, anisoLen, lobe, clipP, o2);
  easuTap(acc, accW, vec2( 0.0,  2.0) - pp, dir, anisoLen, lobe, clipP, n);

  o = vec4(clamp(acc / accW, mn, mx), 1.0);
}
)";

inline constexpr const char* kRcasBody = R"(
float luma(vec3 c) { return c.g + 0.5 * (c.r + c.b); }

void main() {
  vec2 texel = u_params.xy;
  vec3 b = texture(t, v_uv + vec2(0.0, -texel.y)).rgb;
  vec3 d = texture(t, v_uv + vec2(-texel.x, 0.0)).rgb;
  vec3 e = texture(t, v_uv).rgb;
  vec3 f = texture(t, v_uv + vec2(texel.x, 0.0)).rgb;
  vec3 h = texture(t, v_uv + vec2(0.0, texel.y)).rgb;

  float bL = luma(b), dL = luma(d), eL = luma(e), fL = luma(f), hL = luma(h);
  float noise = abs(0.25 * (bL + dL + fL + hL) - eL);
  float mxL = max(max(max(bL, dL), max(eL, fL)), hL);
  float mnL = min(min(min(bL, dL), min(eL, fL)), hL);
  noise = clamp(noise / max(mxL - mnL, 1.0e-4), 0.0, 1.0);
  noise = 1.0 - 0.5 * noise;

  vec3 mnR = min(min(b, d), min(f, h));
  vec3 mxR = max(max(b, d), max(f, h));
  vec3 hitMin = min(mnR, e) / max(4.0 * mxR, vec3(1.0e-4));
  vec3 hitMax = (vec3(1.0) - max(mxR, e)) / min(4.0 * mnR - 4.0, vec3(-1.0e-4));
  vec3 lobes = max(-hitMin, hitMax);
  float lobe = max(-0.1875, min(max(lobes.r, max(lobes.g, lobes.b)), 0.0));
  lobe *= u_params.z * noise;

  o = vec4((lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0), 1.0);
}
)";

inline constexpr const char* kSgsr1Body = R"(
float fastLanczos2(float x) {
  float wA = x - 4.0;
  float wB = x * wA - wA;
  wA *= wA;
  return wB * wA;
}
vec2 weightY(float dx, float dy, float c, float std) {
  float x = ((dx * dx) + (dy * dy)) * 0.55 + clamp(abs(c) * std, 0.0, 1.0);
  float w = fastLanczos2(x);
  return vec2(w, w * c);
}

void main() {
  float edgeThreshold = u_edge.x;
  float edgeSharpness = u_edge.y;

  vec4 color;
  color.xyz = textureLod(t, v_uv, 0.0).xyz;

  highp vec2 imgCoord = ((v_uv * u_viewport.zw) + vec2(-0.5, 0.5));
  highp vec2 imgCoordPixel = floor(imgCoord);
  highp vec2 coord = (imgCoordPixel * u_viewport.xy);
  vec2 pl = (imgCoord + (-imgCoordPixel));
  vec4 left = textureGather(t, coord, 1);

  float edgeVote = abs(left.z - left.y) + abs(color.g - left.y) + abs(color.g - left.z);
  if (edgeVote > edgeThreshold) {
    coord.x += u_viewport.x;

    vec4 right = textureGather(t, coord + vec2(u_viewport.x, 0.0), 1);
    vec4 upDown;
    upDown.xy = textureGather(t, coord + vec2(0.0, -u_viewport.y), 1).wz;
    upDown.zw = textureGather(t, coord + vec2(0.0, u_viewport.y), 1).yx;

    float mean = (left.y + left.z + right.x + right.w) * 0.25;
    left = left - vec4(mean);
    right = right - vec4(mean);
    upDown = upDown - vec4(mean);
    color.w = color.g - mean;

    float sum = abs(left.x) + abs(left.y) + abs(left.z) + abs(left.w)
              + abs(right.x) + abs(right.y) + abs(right.z) + abs(right.w)
              + abs(upDown.x) + abs(upDown.y) + abs(upDown.z) + abs(upDown.w);
    float std = 2.181818 / sum;

    vec2 aWY = weightY(pl.x, pl.y + 1.0, upDown.x, std);
    aWY += weightY(pl.x - 1.0, pl.y + 1.0, upDown.y, std);
    aWY += weightY(pl.x - 1.0, pl.y - 2.0, upDown.z, std);
    aWY += weightY(pl.x, pl.y - 2.0, upDown.w, std);
    aWY += weightY(pl.x + 1.0, pl.y - 1.0, left.x, std);
    aWY += weightY(pl.x, pl.y - 1.0, left.y, std);
    aWY += weightY(pl.x, pl.y, left.z, std);
    aWY += weightY(pl.x + 1.0, pl.y, left.w, std);
    aWY += weightY(pl.x - 1.0, pl.y - 1.0, right.x, std);
    aWY += weightY(pl.x - 2.0, pl.y - 1.0, right.y, std);
    aWY += weightY(pl.x - 2.0, pl.y, right.z, std);
    aWY += weightY(pl.x - 1.0, pl.y, right.w, std);

    float finalY = aWY.y / aWY.x;

    float maxY = max(max(left.y, left.z), max(right.x, right.w));
    float minY = min(min(left.y, left.z), min(right.x, right.w));
    finalY = clamp(edgeSharpness * finalY, minY, maxY);

    float deltaY = finalY - color.w;

    deltaY = clamp(deltaY, -23.0 / 255.0, 23.0 / 255.0);

    color.x = clamp((color.x + deltaY), 0.0, 1.0);
    color.y = clamp((color.y + deltaY), 0.0, 1.0);
    color.z = clamp((color.z + deltaY), 0.0, 1.0);
  }

  color.w = 1.0;
  o = color;
}
)";

inline constexpr const char* kBicubicBody = R"(
void main() {
  vec2 P = v_uv * u_params.xy - 0.5;
  vec2 base = floor(P);
  vec2 f = P - base;
  vec2 f2 = f * f;
  vec2 f3 = f2 * f;
  vec2 w0 = -0.5 * f3 + f2 - 0.5 * f;
  vec2 w1 = 1.5 * f3 - 2.5 * f2 + 1.0;
  vec2 w2 = -1.5 * f3 + 2.0 * f2 + 0.5 * f;
  vec2 w3 = 0.5 * f3 - 0.5 * f2;
  vec2 s0 = w0 + w1;
  vec2 s1 = w2 + w3;
  vec2 d0 = max(s0, vec2(1.0e-6));
  vec2 d1 = max(s1, vec2(1.0e-6));
  vec2 posA = base - w0 / d0;
  vec2 posB = base + (w2 + 2.0 * w3) / d1;
  vec2 uvA = (posA + 0.5) * u_params.zw;
  vec2 uvB = (posB + 0.5) * u_params.zw;
  vec3 c00 = textureLod(t, vec2(uvA.x, uvA.y), 0.0).rgb;
  vec3 c10 = textureLod(t, vec2(uvB.x, uvA.y), 0.0).rgb;
  vec3 c01 = textureLod(t, vec2(uvA.x, uvB.y), 0.0).rgb;
  vec3 c11 = textureLod(t, vec2(uvB.x, uvB.y), 0.0).rgb;
  vec3 row0 = c00 * s0.x + c10 * s1.x;
  vec3 row1 = c01 * s0.x + c11 * s1.x;
  o = vec4(row0 * s0.y + row1 * s1.y, 1.0);
}
)";

inline constexpr const char* kFxaaBody = R"(
float fxLuma(vec3 c) { return c.g * 0.587038 + c.r * 0.299 + c.b * 0.114; }

void main() {
  vec2 rcp = u_params.xy;
  vec3 rgbM = textureLod(t, v_uv, 0.0).rgb;
  float lumaM = fxLuma(rgbM);
  float lumaN = fxLuma(textureLod(t, v_uv + vec2(0.0, -rcp.y), 0.0).rgb);
  float lumaS = fxLuma(textureLod(t, v_uv + vec2(0.0, rcp.y), 0.0).rgb);
  float lumaE = fxLuma(textureLod(t, v_uv + vec2(rcp.x, 0.0), 0.0).rgb);
  float lumaW = fxLuma(textureLod(t, v_uv + vec2(-rcp.x, 0.0), 0.0).rgb);
  float lumaNW = fxLuma(textureLod(t, v_uv + vec2(-rcp.x, -rcp.y), 0.0).rgb);
  float lumaNE = fxLuma(textureLod(t, v_uv + vec2(rcp.x, -rcp.y), 0.0).rgb);
  float lumaSW = fxLuma(textureLod(t, v_uv + vec2(-rcp.x, rcp.y), 0.0).rgb);
  float lumaSE = fxLuma(textureLod(t, v_uv + vec2(rcp.x, rcp.y), 0.0).rgb);

  float lumaMin = min(lumaM, min(min(lumaN, lumaS), min(lumaE, lumaW)));
  float lumaMax = max(lumaM, max(max(lumaN, lumaS), max(lumaE, lumaW)));
  float range = lumaMax - lumaMin;
  if (range < max(lumaMax * 0.063, 0.0312)) {
    o = vec4(rgbM, 1.0);
    return;
  }

  vec2 dir = vec2(-((lumaNW + lumaNE) - (lumaSW + lumaSE)), ((lumaNW + lumaSW) - (lumaNE + lumaSE)));
  float dirReduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * 0.03125, 0.0078125);
  float rcpDirMin = 1.0 / (min(abs(dir.x), abs(dir.y)) + dirReduce);
  dir = clamp(dir * rcpDirMin, vec2(-8.0), vec2(8.0)) * rcp;

  vec3 rgbA = 0.5 * (textureLod(t, v_uv + dir * (1.0 / 3.0 - 0.5), 0.0).rgb +
                     textureLod(t, v_uv + dir * (2.0 / 3.0 - 0.5), 0.0).rgb);
  vec3 rgbB = rgbA * 0.5 + 0.25 * (textureLod(t, v_uv + dir * -0.5, 0.0).rgb +
                                   textureLod(t, v_uv + dir * 0.5, 0.0).rgb);
  float lumaB = fxLuma(rgbB);
  if (lumaB < lumaMin || lumaB > lumaMax) {
    o = vec4(rgbA, 1.0);
  } else {
    o = vec4(rgbB, 1.0);
  }
}
)";

// Complete fragment shader for `kernel` on GLES (vulkan=false: default-block
// uniforms, binding 0) or Vulkan (vulkan=true: set 1 binding 0 sampler, the
// parameters in the push-constant block the vertex stage's u_dst/u_src
// occupy bytes 0..31 of, so these start at offset 32).
inline std::string fragment(Kernel kernel, bool vulkan) {
    const bool sg = kernel == Kernel::Sgsr1;
    std::string s = "#version 320 es\n";
    s += sg ? "precision mediump float;\n" : "precision highp float;\n";
    s += "precision highp int;\n";
    const char* smp = sg ? "mediump" : "highp";
    if (vulkan) {
        s += std::string("layout(set = 1, binding = 0) uniform ") + smp + " sampler2D t;\n";
        s += "layout(push_constant) uniform Pc { layout(offset = 32) highp vec4 a; layout(offset = 48) highp vec4 b; } pc;\n";
        s += sg ? "#define u_viewport pc.a\n#define u_edge pc.b.xy\n" : "#define u_params pc.a\n";
        s += "layout(location = 0) in highp vec2 v_uv;\n";
    } else {
        s += std::string("layout(binding = 0) uniform ") + smp + " sampler2D t;\n";
        s += sg ? "uniform highp vec4 u_viewport;\nuniform highp vec2 u_edge;\n" : "uniform highp vec4 u_params;\n";
        s += "in highp vec2 v_uv;\n";
    }
    s += "layout(location = 0) out vec4 o;\n";
    switch (kernel) {
    case Kernel::Easu: s += kEasuBody; break;
    case Kernel::Rcas: s += kRcasBody; break;
    case Kernel::Sgsr1: s += kSgsr1Body; break;
    case Kernel::Bicubic: s += kBicubicBody; break;
    case Kernel::Fxaa: s += kFxaaBody; break;
    }
    return s;
}

}  // namespace ma::gfx::upscale_glsl
