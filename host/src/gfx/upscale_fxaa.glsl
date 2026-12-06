#version 320 es
// Minimal FXAA 3.11-console-style single pass for the renderer_gles.cpp quad
// path. Runs AFTER the world upscale (or standalone when mode==native), never
// over the HUD: the d3d9 hook triggers it as part of the world->backbuffer
// upscale, before HUD draws natively.
// Host binds: sampler t = source at OUTPUT resolution (binding 0),
// u_params = (1/outW, 1/outH, 0, 0).
precision highp float;
precision highp int;
layout(binding = 0) uniform highp sampler2D t;
uniform highp vec4 u_params;
in vec2 v_uv;
layout(location = 0) out vec4 o;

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
