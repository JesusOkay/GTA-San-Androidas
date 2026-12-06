#version 320 es
// AMD FidelityFX Super Resolution 1.0 EASU (Edge-Adaptive Spatial Upsampling),
// scalar port to GLSL ES 3.2 for renderer_gles.cpp quad path.
// Reference algorithm: Akionka gta-sa-fsr src/shaders.rs EASU (MIT, AMD (c) 2021,
// itself a scalar SM3 port of GPUOpen-Effects/FidelityFX-FSR ff_fsr1.h EasuTap path).
// Host binds: sampler t = low-res world color (binding 0),
// u_params = (inputW, inputH, 1/inputW, 1/inputH) as float pixels.
precision highp float;
precision highp int;
layout(binding = 0) uniform highp sampler2D t;
uniform highp vec4 u_params;
in vec2 v_uv;
layout(location = 0) out vec4 o;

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
