#version 320 es
// Shared fullscreen-quad vertex shader for spatial-upscaler passes.
// Drop-in compatible with renderer_gles.cpp kQuadVs: driven by
// gl_VertexID (GL_TRIANGLE_STRIP, 4 verts, empty VAO), no attributes.
// u_dst: NDC rect (xmin, ymin, xmax, ymax). u_src: UV rect (u0, v0, u1, v1).
// (precision statements are explicit here for standalone glslangValidator;
// kQuadVs omits them and still compiles on ANGLE — vertex stage defaults.)
precision highp float;
precision highp int;
uniform vec4 u_dst;
uniform vec4 u_src;
out vec2 v_uv;
void main() {
  vec2 c = vec2((gl_VertexID & 1) != 0 ? 1.0 : 0.0, (gl_VertexID & 2) != 0 ? 1.0 : 0.0);
  gl_Position = vec4(mix(u_dst.xy, u_dst.zw, c), 0.0, 1.0);
  v_uv = mix(u_src.xy, u_src.zw, c);
}
