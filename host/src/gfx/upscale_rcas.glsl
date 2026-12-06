#version 320 es
// AMD FSR 1.0 RCAS (Robust Contrast-Adaptive Sharpening), scalar port to
// GLSL ES 3.2 for renderer_gles.cpp quad path.
// Reference: Akionka gta-sa-fsr src/shaders.rs RCAS (MIT, AMD (c) 2021,
// scalar SM3 port of FidelityFX-FSR RCAS pass).
// Host binds: sampler t = EASU output at OUTPUT resolution (binding 0),
// u_params = (1/outW, 1/outH, sharpnessCoeff = 2^-sharpness, 0).
// sharpness UI: 0.0 = sharpest .. 2.0 = softest (FSR convention).
precision highp float;
precision highp int;
layout(binding = 0) uniform highp sampler2D t;
uniform highp vec4 u_params;
in vec2 v_uv;
layout(location = 0) out vec4 o;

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
  vec3 hitMax = (vec3(1.0) - max(mxR, e)) / min(4.0 * min(mnR, e) - 4.0, vec3(-1.0e-4));
  vec3 lobes = max(-hitMin, hitMax);
  float lobe = max(-0.1875, min(max(lobes.r, max(lobes.g, lobes.b)), 0.0));
  lobe *= u_params.z * noise;

  o = vec4((lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0), 1.0);
}
