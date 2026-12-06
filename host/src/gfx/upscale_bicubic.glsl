#version 320 es
// Catmull-Rom bicubic upsampler, 4 hardware-bilinear taps (GPU-Gems-2 style
// third-order filtering), for the renderer_gles.cpp quad path. Used as the
// quality/cost midpoint between bilinear (free: linear sampler on the existing
// present quad) and EASU/SGSR1, and as the fallback when neither is enabled.
// Host binds: sampler t = low-res world color (binding 0, LINEAR filtering),
// u_params = (inputW, inputH, 1/inputW, 1/inputH).
precision highp float;
precision highp int;
layout(binding = 0) uniform highp sampler2D t;
uniform highp vec4 u_params;
in vec2 v_uv;
layout(location = 0) out vec4 o;

void main() {
  // P in texel-center units: integer P == center of a texel.
  vec2 P = v_uv * u_params.xy - 0.5;
  vec2 base = floor(P);
  vec2 f = P - base;
  vec2 f2 = f * f;
  vec2 f3 = f2 * f;
  // Catmull-Rom weights for taps at base-1, base, base+1, base+2 (per axis).
  vec2 w0 = -0.5 * f3 + f2 - 0.5 * f;
  vec2 w1 = 1.5 * f3 - 2.5 * f2 + 1.0;
  vec2 w2 = -1.5 * f3 + 2.0 * f2 + 0.5 * f;
  vec2 w3 = 0.5 * f3 - 0.5 * f2;
  // Combine the outer pair (base-1, base) and inner pair (base+1, base+2)
  // into single bilinear taps. s0+s1 == 1 per axis.
  // NOTE: at exact texel centers one pair sums to 0 (0/0 position); the guard
  // keeps the position finite — its weight is 0 so the value is irrelevant.
  vec2 s0 = w0 + w1;
  vec2 s1 = w2 + w3;
  vec2 d0 = max(s0, vec2(1.0e-6));
  vec2 d1 = max(s1, vec2(1.0e-6));
  vec2 posA = base - w0 / d0;              // (w0*(base-1) + w1*base)/s0
  vec2 posB = base + (w2 + 2.0 * w3) / d1;  // (w2*(base+1) + w3*(base+2))/s1
  vec2 uvA = (posA + 0.5) * u_params.zw;
  vec2 uvB = (posB + 0.5) * u_params.zw;
  vec3 c00 = textureLod(t, vec2(uvA.x, uvA.y), 0.0).rgb;  // weight s0.x*s0.y
  vec3 c10 = textureLod(t, vec2(uvB.x, uvA.y), 0.0).rgb;  // s1.x*s0.y
  vec3 c01 = textureLod(t, vec2(uvA.x, uvB.y), 0.0).rgb;  // s0.x*s1.y
  vec3 c11 = textureLod(t, vec2(uvB.x, uvB.y), 0.0).rgb;  // s1.x*s1.y
  vec3 row0 = c00 * s0.x + c10 * s1.x;
  vec3 row1 = c01 * s0.x + c11 * s1.x;
  o = vec4(row0 * s0.y + row1 * s1.y, 1.0);
}
