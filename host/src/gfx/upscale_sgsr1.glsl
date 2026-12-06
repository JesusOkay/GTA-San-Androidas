#version 320 es
// Snapdragon Game Super Resolution v1, mobile fragment shader adapted to the
// renderer_gles.cpp quad path (fullscreen gl_VertexID triangle strip).
// Reference algorithm + structure: SnapdragonGameStudios/snapdragon-gsr
// sgsr/v1/include/glsl/sgsr1_shader_mobile.frag (BSD-3-Clause, Qualcomm (c) 2023/2025).
// Adaptations vs upstream: input varying is vec2 v_uv (our VS emits vec2, not
// vec4 TEXCOORD0); sampler renamed ps0 -> t (binding 0, our convention);
// OperationMode fixed to 1 (RGBA backbuffer: gather green channel as luma
// proxy); UseUniformBlock off (plain uniforms like the rest of our backend);
// edge-direction variant omitted (see shortcut note at bottom).
// Host binds: sampler t = low-res world color (binding 0),
// u_viewport = (1/inW, 1/inH, inW, inH) in INPUT pixels (matches Qualcomm's
// ViewportInfo[0] layout: .xy = reciprocal, .zw = size).
// u_edge = (edgeThreshold, edgeSharpness, 0, 0); defaults (8/255, 2.0) per README.
precision mediump float;
precision highp int;
layout(binding = 0) uniform mediump sampler2D t;
uniform highp vec4 u_viewport;
uniform highp vec2 u_edge;
// No location on the input: kQuadVs declares `out v_uv` location-less (the
// proven present-path convention); name matching links it on strict drivers.
in highp vec2 v_uv;
layout(location = 0) out vec4 out_Target0;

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

    // smooth high contrast input
    deltaY = clamp(deltaY, -23.0 / 255.0, 23.0 / 255.0);

    color.x = clamp((color.x + deltaY), 0.0, 1.0);
    color.y = clamp((color.y + deltaY), 0.0, 1.0);
    color.z = clamp((color.z + deltaY), 0.0, 1.0);
  }

  color.w = 1.0;  // assume alpha channel is not used
  out_Target0 = color;
}
// shortcut: edge-direction variant (sgsr1_shader_mobile_edge_direction.frag,
// #define UseEdgeDirection) not ported: adds edgeDirection() ALU + wave-occupancy
// cost for a small quality gain; port only if A/B shows shimmer. upgrade: copy
// weightY/data-vec3 overload verbatim when needed.
