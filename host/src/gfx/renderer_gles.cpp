// OpenGL ES 3.2 backend of ma::gfx::Renderer for Android (renderer_metal.mm
// is the macOS backend; d3d9.cpp, ff.cpp and sm*.cpp are shared).
//
// Why GL ES and not Vulkan first: shaders are generated at run time from D3D9
// state (ff.cpp generate_glsl), and GL ES compiles GLSL in the driver, while
// Vulkan would need shaderc (glslang + SPIRV-Tools) inside the APK; the D3D9
// immediate state model (blend, depth/stencil, samplers, viewport, scissor)
// also maps onto GL state almost one to one.
//
// Conventions that differ from D3D9 and how they are handled:
// - Images are stored top row first, as D3D locks and reads them: generated
//   vertex shaders mirror y and remap z from [0,1] to [-1,1], so viewports,
//   scissors, blits and glReadPixels use D3D rows directly, and D3D's
//   clockwise front faces are GL_CCW. Only the final blit to the window
//   (whose row 0 is the bottom of the screen) samples the other way round.
// - D3D textures are BGRA. CPU-filled textures keep the bytes and swap red
//   and blue with GL_TEXTURE_SWIZZLE; render targets hold true RGBA.
// - BC1/BC2/BC3 are decoded on the CPU (bc_decode.cpp): phone GPUs such as
//   Adreno 6xx expose no S3TC in GL ES.
// All GL calls run on the game thread that created the device.
#include "mod_settings.hpp"
#include "caps/caps.hpp"
#include "caps/features.hpp"
#include "gfx/post.hpp"
#include "gfx/render_thread.hpp"
#include "gfx/upscale_shaders.hpp"
#include "gfx/sgsr2_shaders.hpp"
#include "gfx/vk/renderer_vulkan.hpp"
#include "platform/energy.hpp"
#include "renderer.hpp"

#include "bc_decode.hpp"
#include "ff.hpp"
#include "glitch_probe.hpp"
#include "jobs/async_texture.hpp"

#include "../platform/android_bridge.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include <android/bitmap.h>
#include <android/data_space.h>
#include <android/native_window.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <format>
#include <map>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace ma::gfx {

struct GpuTexture {
    TextureInfo info;
    GLuint tex = 0;
    GLenum target = GL_TEXTURE_2D;
    bool bgra_storage = false;  // CPU BGRA bytes stored as-is, swizzled when sampled
};

struct GpuBuffer {
    GLuint buffer = 0;
    uint32_t size = 0;
};

namespace {


// Texture unit for creation/upload/mipmap binds, outside the units draw()
// caches (0..kMaxStages-1), so those caches never go stale.
constexpr GLuint kScratchUnit = 15;

const char* kQuadVs = R"(#version 320 es
uniform vec4 u_dst;
uniform vec4 u_src;
out vec2 v_uv;
void main() {
  vec2 c = vec2((gl_VertexID & 1) != 0 ? 1.0 : 0.0, (gl_VertexID & 2) != 0 ? 1.0 : 0.0);
  gl_Position = vec4(mix(u_dst.xy, u_dst.zw, c), 0.0, 1.0);
  v_uv = mix(u_src.xy, u_src.zw, c);
}
)";

const char* kQuadFs = R"(#version 320 es
precision highp float;
layout(binding = 0) uniform highp sampler2D t;
in vec2 v_uv;
layout(location = 0) out vec4 o;
void main() { o = texture(t, v_uv); }
)";

// Spatial-upscaler fragment shaders: gfx/upscale_shaders.hpp (shared with the
// Vulkan backend). kQuadVs is reused as the vertex stage.

// Port of the Metal pool_vs/pool_fs (renderer_metal.mm) for the Project2DFX
// light pools: positions arrive in D3D clip space, depth is read per pixel.
const char* kPoolVs = R"(#version 320 es
layout(location = 0) in vec4 pos_uv;
layout(location = 1) in vec4 colour;
layout(location = 2) in vec4 light;
layout(location = 3) in vec4 vertical;
out vec4 v_colour;
out vec4 v_light;
out vec4 v_vertical;
void main() {
  gl_Position = vec4(pos_uv.x, -pos_uv.y, 0.0, 1.0);
  v_colour = colour;
  v_light = light;
  v_vertical = vertical;
}
)";

const char* kPoolFs = R"(#version 320 es
precision highp float;
layout(binding = 0) uniform highp sampler2D d;
uniform mat4 u_inverse;
uniform vec4 u_fog;
in vec4 v_colour;
in vec4 v_light;
in vec4 v_vertical;
layout(location = 0) out vec4 o;
vec3 pool_world(vec2 pixel, float depth, vec2 size) {
  vec2 uv = pixel / size;
  vec4 w = u_inverse * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
  return w.xyz / w.w;
}
vec3 pool_neighbour(ivec2 p, vec2 size) {
  ivec2 c = clamp(p, ivec2(0), ivec2(size) - 1);
  return pool_world(vec2(c) + 0.5, texelFetch(d, c, 0).r, size);
}
void main() {
  vec2 size = vec2(textureSize(d, 0));
  ivec2 p = ivec2(gl_FragCoord.xy);
  float depth = texelFetch(d, p, 0).r;
  if (depth >= 0.9999999) discard;
  vec3 world = pool_world(vec2(p) + 0.5, depth, size);
  vec3 right = pool_neighbour(p + ivec2(2, 0), size) - world;
  vec3 left = world - pool_neighbour(p - ivec2(2, 0), size);
  vec3 down = pool_neighbour(p + ivec2(0, 1), size) - world;
  vec3 up = world - pool_neighbour(p - ivec2(0, 1), size);
  vec3 dx = dot(right, right) < dot(left, left) ? right : left;
  vec3 dy = dot(down, down) < dot(up, up) ? down : up;
  vec3 normal = normalize(cross(dy, dx));
  vec3 delta = world - v_light.xyz;
  float aligned = dot(v_vertical.zw, v_vertical.zw);
  vec2 axis = aligned > 0.5 ? v_vertical.zw : vec2(1.0, 0.0);
  vec2 horizontal = vec2(dot(delta.xy, axis), dot(delta.xy, vec2(-axis.y, axis.x)));
  horizontal.y /= 1.0 - 0.4 * v_vertical.y * aligned;
  vec3 scaled = vec3(horizontal * v_light.w, delta.z * v_vertical.x);
  float falloff = clamp(1.0 - dot(scaled, scaled), 0.0, 1.0);
  falloff *= falloff;
  float ground = smoothstep(0.2, 0.75, normal.z);
  float wall = 0.12 * (1.0 - abs(normal.z)) * clamp(1.0 - length(delta.xy) / 3.0, 0.0, 1.0);
  float surface = max(ground, wall);
  float view_depth = u_fog.w / (depth - u_fog.z);
  float fog = clamp((u_fog.y - view_depth) * u_fog.x, 0.0, 1.0);
  o = vec4(v_colour.rgb * falloff * fog * surface, 0.0);
}
)";

struct VertexFormat {
    GLint size;
    GLenum type;
    GLboolean normalized;
    bool integer;
};

VertexFormat vertex_format(uint8_t type) {
    using namespace d3d::decltype_;
    switch (type) {
    case float1: return {1, GL_FLOAT, GL_FALSE, false};
    case float2: return {2, GL_FLOAT, GL_FALSE, false};
    case float3: return {3, GL_FLOAT, GL_FALSE, false};
    case d3dcolor: return {4, GL_UNSIGNED_BYTE, GL_TRUE, false};
    case ubyte4: return {4, GL_UNSIGNED_BYTE, GL_FALSE, true};
    case short2: return {2, GL_SHORT, GL_FALSE, true};
    case short4: return {4, GL_SHORT, GL_FALSE, true};
    case ubyte4n: return {4, GL_UNSIGNED_BYTE, GL_TRUE, false};
    case short2n: return {2, GL_SHORT, GL_TRUE, false};
    case short4n: return {4, GL_SHORT, GL_TRUE, false};
    case ushort2n: return {2, GL_UNSIGNED_SHORT, GL_TRUE, false};
    case ushort4n: return {4, GL_UNSIGNED_SHORT, GL_TRUE, false};
    case udec3: return {4, GL_UNSIGNED_INT_2_10_10_10_REV, GL_TRUE, false};
    case dec3n: return {4, GL_INT_2_10_10_10_REV, GL_TRUE, false};
    case float16_2: return {2, GL_HALF_FLOAT, GL_FALSE, false};
    case float16_4: return {4, GL_HALF_FLOAT, GL_FALSE, false};
    default: return {4, GL_FLOAT, GL_FALSE, false};
    }
}

GLenum blend_factor(uint8_t f) {
    using namespace d3d::blend;
    switch (f) {
    case zero: return GL_ZERO;
    case one: return GL_ONE;
    case srccolor: return GL_SRC_COLOR;
    case invsrccolor: return GL_ONE_MINUS_SRC_COLOR;
    case srcalpha: return GL_SRC_ALPHA;
    case invsrcalpha: return GL_ONE_MINUS_SRC_ALPHA;
    case destalpha: return GL_DST_ALPHA;
    case invdestalpha: return GL_ONE_MINUS_DST_ALPHA;
    case destcolor: return GL_DST_COLOR;
    case invdestcolor: return GL_ONE_MINUS_DST_COLOR;
    case srcalphasat: return GL_SRC_ALPHA_SATURATE;
    case blendfactor: return GL_CONSTANT_COLOR;
    case invblendfactor: return GL_ONE_MINUS_CONSTANT_COLOR;
    default: return GL_ONE;
    }
}

GLenum blend_equation(uint8_t op) {
    switch (op) {
    case 2: return GL_FUNC_SUBTRACT;
    case 3: return GL_FUNC_REVERSE_SUBTRACT;
    case 4: return GL_MIN;
    case 5: return GL_MAX;
    default: return GL_FUNC_ADD;
    }
}

// D3DCMPFUNC 1..8 and GL_NEVER..GL_ALWAYS share their order.
GLenum compare(uint8_t f) { return f < 1 || f > 8 ? GL_ALWAYS : GL_NEVER + (f - 1); }

GLenum stencil_op(uint8_t op) {
    switch (op) {
    case 2: return GL_ZERO;
    case 3: return GL_REPLACE;
    case 4: return GL_INCR;
    case 5: return GL_DECR;
    case 6: return GL_INVERT;
    case 7: return GL_INCR_WRAP;
    case 8: return GL_DECR_WRAP;
    default: return GL_KEEP;
    }
}

GLenum primitive(uint8_t p) {
    switch (p) {
    case d3d::prim::pointlist: return GL_POINTS;
    case d3d::prim::linelist: return GL_LINES;
    case d3d::prim::linestrip: return GL_LINE_STRIP;
    case d3d::prim::trianglestrip: return GL_TRIANGLE_STRIP;
    case d3d::prim::trianglefan: return GL_TRIANGLE_FAN;
    default: return GL_TRIANGLES;
    }
}

bool has_extension(const char* name) {
    GLint n = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &n);
    for (GLint i = 0; i < n; ++i) {
        if (std::strcmp(reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i))), name) == 0) {
            return true;
        }
    }
    return false;
}

// Counters for the runtime self-diagnostic (docs/selfdiag.md). GL calls and
// the debug callback all run on the game thread, so plain ints are enough.
int g_gl_errors = 0;
int g_fence_waits = 0;
int g_ring_wraps = 0;
int g_shader_failed = 0;

void GL_APIENTRY debug_callback(GLenum, GLenum type, GLuint, GLenum severity, GLsizei, const GLchar* message,
                                const void*) {
    static int reported = 0;
    // Adreno emits dozens of "Namespace collision"/"Packing allocations"
    // notices; the old cap of 64 silently swallowed every real GL error after
    // them. Errors are always reported and never consume the notice budget.
    if (type == GL_DEBUG_TYPE_ERROR) {
        ++g_gl_errors;
        std::fprintf(stderr, "[GLES] GL error: %s\n", message);
        return;
    }
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION || reported >= 64) {
        return;
    }
    ++reported;
    std::fprintf(stderr, "[GLES] debug message: %s\n", message);
}

// Bump on every change to generate_glsl, build_uniforms, the UBO layouts or
// the sampler tables: program binaries on disk are keyed by driver + GLSL
// source only, so an otherwise stale binary links OK and renders wrong.
static constexpr uint32_t kGlesProgramCacheVersion = 1;

GLuint compile(GLenum stage, const std::string& source, std::string& log) {
    GLuint shader = glCreateShader(stage);
    const char* text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[4096] = {};
        glGetShaderInfoLog(shader, sizeof buf, nullptr, buf);
        log = buf;
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint link(const std::string& vs, const std::string& fs, std::string& log) {
    GLuint v = compile(GL_VERTEX_SHADER, vs, log);
    if (!v) {
        log = "vertex: " + log;
        return 0;
    }
    GLuint f = compile(GL_FRAGMENT_SHADER, fs, log);
    if (!f) {
        glDeleteShader(v);
        log = "fragment: " + log;
        return 0;
    }
    GLuint p = glCreateProgram();
    glProgramParameteri(p, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = GL_FALSE;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[4096] = {};
        glGetProgramInfoLog(p, sizeof buf, nullptr, buf);
        log = std::string("link: ") + buf;
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

bool write_png(const std::filesystem::path& path, const uint8_t* rgba, uint32_t width, uint32_t height) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        return false;
    }
    AndroidBitmapInfo info{};
    info.width = width;
    info.height = height;
    info.stride = width * 4;
    info.format = ANDROID_BITMAP_FORMAT_RGBA_8888;
    info.flags = ANDROID_BITMAP_FLAGS_ALPHA_OPAQUE;
    int rc = AndroidBitmap_compress(&info, ADATASPACE_SRGB, rgba, ANDROID_BITMAP_COMPRESS_FORMAT_PNG, 100, f,
                                    [](void* user, const void* data, size_t size) {
                                        return std::fwrite(data, 1, size, static_cast<FILE*>(user)) == size;
                                    });
    std::fclose(f);
    return rc == ANDROID_BITMAP_RESULT_SUCCESS;
}

struct FboKey {
    GLuint color = 0;
    uint32_t face = 0;
    uint32_t level = 0;
    GLuint depth = 0;
    auto operator<=>(const FboKey&) const = default;
};

class GlesRenderer final : public Renderer {
public:
    explicit GlesRenderer(const PresentOptions& options) : options_(options) {
        display_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        eglInitialize(display_, nullptr, nullptr);
        const EGLint config_attribs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE,
                                         EGL_WINDOW_BIT | EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
                                         EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
        EGLint count = 0;
        eglChooseConfig(display_, config_attribs, &config_, 1, &count);
        const EGLint context_attribs[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, 2, EGL_NONE};
        context_ = count ? eglCreateContext(display_, config_, EGL_NO_CONTEXT, context_attribs) : EGL_NO_CONTEXT;
        const EGLint pbuffer_attribs[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
        pbuffer_ = context_ != EGL_NO_CONTEXT ? eglCreatePbufferSurface(display_, config_, pbuffer_attribs)
                                              : EGL_NO_SURFACE;
        if (context_ == EGL_NO_CONTEXT || pbuffer_ == EGL_NO_SURFACE ||
            !eglMakeCurrent(display_, pbuffer_, pbuffer_, context_)) {
            std::fprintf(stderr, "MA_BLOCKER subsystem=renderer detail=\"no OpenGL ES 3.2 context (egl 0x%x)\"\n",
                         eglGetError());
            std::fflush(stderr);
            std::abort();
        }
        owner_ = std::this_thread::get_id();
        std::fprintf(stderr, "[GLES] %s, %s, %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION),
                     glGetString(GL_SHADING_LANGUAGE_VERSION));
        glEnable(GL_DEBUG_OUTPUT);
        glDebugMessageCallback(debug_callback, nullptr);
        anisotropy_ = has_extension("GL_EXT_texture_filter_anisotropic");
        driver_ = std::format("{}|{}", reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
                              reinterpret_cast<const char*>(glGetString(GL_VERSION)));
        set_renderer_label(driver_.find("ANGLE") != std::string::npos ? "OpenGL ES (ANGLE)" : "OpenGL ES");
        log_device_caps();
        if (const char* t = std::getenv("MA_TRACE_TRIGGER"); t && *t) {
            trigger_ = t;
            trigger_dir_ = trigger_.parent_path() / "traces";
            std::error_code ec;
            std::filesystem::create_directories(trigger_dir_, ec);
        }
        if (const char* dir = std::getenv("MA_SHADER_CACHE"); dir && *dir) {
            std::error_code ec;
            std::filesystem::create_directories(dir, ec);
            if (!ec) {
                shader_cache_ = dir;
            }
        }
        mirror_once_ = has_extension("GL_EXT_texture_mirror_clamp_to_edge");
        // Separate rings per binding type: the Adreno driver takes a "namespace
        // collision ... slow path" when one buffer is vertex, index and
        // uniform source at once.
        auto buffer_storage = reinterpret_cast<PFNGLBUFFERSTORAGEEXTPROC>(eglGetProcAddress("glBufferStorageEXT"));
        bool persistent = has_extension("GL_EXT_buffer_storage") && buffer_storage;
        vertex_ring_.init(32u << 20, persistent ? buffer_storage : nullptr);
        index_ring_.init(32u << 20, persistent ? buffer_storage : nullptr);
        uniform_ring_.init(32u << 20, persistent ? buffer_storage : nullptr);
        std::fprintf(stderr, "[GLES] stream rings 32/32/32 MB (vertex/index/uniform), %s\n",
                     vertex_ring_.ptr ? "persistent mapping (EXT_buffer_storage)" : "glBufferSubData fallback");
        GLint align = 256;
        glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &align);
        ubo_align_ = static_cast<uint32_t>(std::max(align, 16));
        glGenVertexArrays(1, &empty_vao_);
        glFrontFace(GL_CCW);  // D3D clockwise == GL counter-clockwise (see header)
        // D3D9 leaves D3DRS_DITHERENABLE off and Metal does not dither; GLES
        // enables GL_DITHER by default and adds noise to every pixel.
        glDisable(GL_DITHER);
        glEnable(GL_SCISSOR_TEST);
        // Runtime self-diagnostic (docs/selfdiag.md): a 64x36 thumbnail of the
        // backbuffer, blitted GPU->GPU and read back as 9 KB every few frames.
        // OFF by default (it costs fps and saves PNGs); MA_GLITCH_PROBE=1 enables, MA_GLITCH_EVERY=N
        // changes the sampling period. Zero PNGs and zero 8 MB readbacks.
        if (const char* p = std::getenv("MA_GLITCH_PROBE"); p && *p == '1') {
            if (const char* e = std::getenv("MA_GLITCH_EVERY"); e && *e) {
                glitch_every_ = std::max(1u, static_cast<uint32_t>(std::atoi(e)));
            }
            glGenTextures(1, &glitch_tex_);
            glBindTexture(GL_TEXTURE_2D, glitch_tex_);
            glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, GlitchProbe::kW, GlitchProbe::kH);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glGenFramebuffers(1, &glitch_fbo_);
            glBindFramebuffer(GL_FRAMEBUFFER, glitch_fbo_);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, glitch_tex_, 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
                glitch_probe_on_ = true;
                std::fprintf(stderr, "[GLES] glitch probe on: %dx%d thumb every %u frames (9 KB/sample)\n",
                             GlitchProbe::kW, GlitchProbe::kH, glitch_every_);
            } else {
                std::fprintf(stderr, "[GLES] glitch probe FBO incomplete; temporal probe disabled\n");
            }
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            bound_fbo_ = 0;
        }
        clear_tex_image_ = reinterpret_cast<PFNGLCLEARTEXIMAGEEXTPROC>(eglGetProcAddress("glClearTexImageEXT"));
        std::fprintf(stderr, "[GLES] GL_EXT_clear_texture %s\n", clear_tex_image_ ? "available" : "absent");
        std::string log;
        quad_program_ = link(kQuadVs, kQuadFs, log);
        if (!quad_program_) {
            std::fprintf(stderr, "[GLES] present program failed: %s\n", log.c_str());
        }
        quad_dst_ = glGetUniformLocation(quad_program_, "u_dst");
        quad_src_ = glGetUniformLocation(quad_program_, "u_src");
        if (!options_.capture_dir.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(options_.capture_dir, ec);
        }
    }

    ~GlesRenderer() override {
        release_window_surface();
        eglMakeCurrent(display_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(display_, pbuffer_);
        eglDestroyContext(display_, context_);
    }

    // The CAMetalLayer hook: on Android the surface is polled from the window
    // layer at every present (it comes and goes with the Activity).
    void set_layer(void*) override {}

    GpuTexture* create_texture(const TextureInfo& info) override {
        current();
        auto* t = new GpuTexture;
        t->info = info;
        t->target = info.cube ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
        t->bgra_storage = info.format == GpuFormat::bgra8 && !info.render_target;
        uint32_t w = std::max<uint32_t>(info.width, 1);
        uint32_t h = std::max<uint32_t>(info.height, 1);
        uint32_t max_levels = 1;
        while ((std::max(w, h) >> max_levels) > 0) {
            ++max_levels;
        }
        GLsizei levels = static_cast<GLsizei>(std::clamp<uint32_t>(info.levels, 1, max_levels));
        glGenTextures(1, &t->tex);
        glActiveTexture(GL_TEXTURE0 + kScratchUnit);
        glBindTexture(t->target, t->tex);
        if (info.format == GpuFormat::depth) {
            glTexStorage2D(t->target, 1, GL_DEPTH24_STENCIL8, w, h);
            glTexParameteri(t->target, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(t->target, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            // D-02 zeroed the color branch only; a recycled DEPTH24_STENCIL8
            // keeps Adreno's stale stencil, so the darkening quad shades pixels
            // no shadow volume ever wrote (and rasters cleared without the
            // stencil bit never lose it). Zero it like Metal's fresh pages.
            if (clear_tex_image_) {
                static const uint8_t zero[4] = {0, 0, 0, 0};
                clear_tex_image_(t->tex, 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, zero);
            }
        } else if (info.format == GpuFormat::rgba16f) {
            // SGSR2 motion/depth-clip target: half float, no mips, zeroed.
            // Renderable only with EXT_color_buffer_float/half_float; fbo()
            // reports incomplete otherwise and the hook falls back to SGSR1.
            glTexStorage2D(t->target, 1, GL_RGBA16F, w, h);
            if (clear_tex_image_) {
                static const uint8_t zero[8] = {0, 0, 0, 0, 0, 0, 0, 0};
                clear_tex_image_(t->tex, 0, GL_RGBA, GL_HALF_FLOAT, zero);
            }
        } else if (info.format == GpuFormat::r32f) {
            glTexStorage2D(t->target, 1, GL_R32F, w, h);  // Vulkan-only today (Arm ASR depth)
        } else {
            glTexStorage2D(t->target, levels, GL_RGBA8, w, h);
            // Metal's freshly allocated textures are zeroed; glTexStorage2D
            // leaves every level undefined. A mip level the guest never
            // uploads is sampled as Adreno garbage (shimmer, bad alpha-test
            // cutouts on shadows). Zero all levels so it behaves like macOS.
            if (clear_tex_image_) {
                static const uint8_t zero[4] = {0, 0, 0, 0};
                for (GLsizei l = 0; l < levels; ++l) {
                    clear_tex_image_(t->tex, l, GL_RGBA, GL_UNSIGNED_BYTE, zero);
                }
            }
            if (t->bgra_storage) {
                glTexParameteri(t->target, GL_TEXTURE_SWIZZLE_R, GL_BLUE);
                glTexParameteri(t->target, GL_TEXTURE_SWIZZLE_B, GL_RED);
            }
            if (info.opaque) {
                glTexParameteri(t->target, GL_TEXTURE_SWIZZLE_A, GL_ONE);
            }
        }
        return t;
    }

    void destroy_texture(GpuTexture* t) override {
        if (!t) {
            return;
        }
        current();
        std::erase_if(fbos_, [&](const auto& entry) {
            if (entry.first.color == t->tex || entry.first.depth == t->tex) {
                glDeleteFramebuffers(1, &entry.second);
                return true;
            }
            return false;
        });
        if (bound_color_ == t || bound_depth_ == t) {
            bound_fbo_ = ~0u;
        }
        // Deleting a texture unbinds it from every unit, and GL hands its name
        // to the next texture created: a cached "already bound" entry would
        // then skip binding that new texture and draws would sample texture 0
        // (black or flat geometry while the game streams textures).
        for (GLuint& bound : state_.textures) {
            if (bound == t->tex) {
                bound = 0;
            }
        }
        glDeleteTextures(1, &t->tex);
        delete t;
    }

    const TextureInfo& texture_info(const GpuTexture* t) const override { return t->info; }

    void upload(GpuTexture* t, uint32_t face, uint32_t level, const void* data, uint32_t pitch) override {
        if (!t || !t->tex || t->info.format == GpuFormat::depth || t->info.format == GpuFormat::rgba16f ||
            t->info.format == GpuFormat::r32f) {
            return;
        }
        current();
        uint32_t w = level_dim(t->info.width, level);
        uint32_t h = level_dim(t->info.height, level);
        GLenum target = t->info.cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + face : GL_TEXTURE_2D;
        glActiveTexture(GL_TEXTURE0 + kScratchUnit);
        glBindTexture(t->target, t->tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        if (t->info.format != GpuFormat::bgra8) {
            scratch_.resize(static_cast<size_t>(w) * h * 4);
            // T4b: workers decode block-row bands into scratch_ (the game
            // thread waits inside, so this stays synchronous for GL); the
            // glTexSubImage2D below still runs here, so all GL stays on the
            // game thread. scratch_ is already a reused member (V5: no
            // per-upload heap vector on this path).
            ma::host::jobs::decode_bc_parallel(ma::host::jobs::texture_worker_pool(), t->info.format,
                                               static_cast<const uint8_t*>(data), pitch, w, h, scratch_.data());
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            glTexSubImage2D(target, static_cast<GLint>(level), 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, scratch_.data());
            return;
        }
        if (t->bgra_storage) {
            glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(pitch / 4));
            glTexSubImage2D(target, static_cast<GLint>(level), 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, data);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
            return;
        }
        // A render target filled by the CPU: convert BGRA to its RGBA storage.
        scratch_.resize(static_cast<size_t>(w) * h * 4);
        for (uint32_t y = 0; y < h; ++y) {
            const auto* src = static_cast<const uint8_t*>(data) + static_cast<size_t>(y) * pitch;
            uint8_t* dst = scratch_.data() + static_cast<size_t>(y) * w * 4;
            for (uint32_t x = 0; x < w; ++x) {
                dst[4 * x] = src[4 * x + 2];
                dst[4 * x + 1] = src[4 * x + 1];
                dst[4 * x + 2] = src[4 * x];
                dst[4 * x + 3] = src[4 * x + 3];
            }
        }
        glTexSubImage2D(target, static_cast<GLint>(level), 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, scratch_.data());
    }

    GpuBuffer* create_buffer(uint32_t size) override {
        current();
        auto* b = new GpuBuffer;
        b->size = size;
        glGenBuffers(1, &b->buffer);
        glBindBuffer(GL_COPY_WRITE_BUFFER, b->buffer);
        glBufferData(GL_COPY_WRITE_BUFFER, std::max<uint32_t>(size, 16), nullptr, GL_DYNAMIC_DRAW);
        ++stats_.buffers;
        stats_.bytes += size;
        return b;
    }

    void destroy_buffer(GpuBuffer* b) override {
        if (!b) {
            return;
        }
        current();
        --stats_.buffers;
        stats_.bytes -= b->size;
        glDeleteBuffers(1, &b->buffer);
        delete b;
    }

    void update_buffer(GpuBuffer* b, const uint8_t* contents, uint32_t begin, uint32_t end, BufferWrite write) override {
        end = std::min(end, b ? b->size : 0u);
        if (!b || !b->buffer || begin >= end) {
            return;
        }
        current();
        glBindBuffer(GL_COPY_WRITE_BUFFER, b->buffer);
        if (write == BufferWrite::discard) {
            // Orphan: the driver hands out fresh storage while queued draws
            // keep reading the old one (the Metal backend renames buffers).
            glBufferData(GL_COPY_WRITE_BUFFER, std::max<uint32_t>(b->size, 16), nullptr, GL_DYNAMIC_DRAW);
            glBufferSubData(GL_COPY_WRITE_BUFFER, 0, b->size, contents);
            ++stats_.renames;
            stats_.renamed_bytes += b->size;
            return;
        }
        glBufferSubData(GL_COPY_WRITE_BUFFER, begin, end - begin, contents + begin);
        ++stats_.updates;
        stats_.updated_bytes += end - begin;
    }

    BufferStats buffer_stats() const override { return stats_; }

    void set_targets(RenderTarget color, GpuTexture* depth) override {
        color_ = color;
        depth_ = depth;
    }

    void clear(uint32_t flags, std::span<const Rect> rects, const Viewport& vp, uint32_t color, float z,
               uint32_t stencil) override {
        ++diag_frame_clears_;
        bool want_color = (flags & d3d::clear::target) && color_.texture;
        bool want_depth = (flags & d3d::clear::zbuffer) && depth_;
        bool want_stencil = (flags & d3d::clear::stencil) && depth_;
        if (tracing_) {
            std::fprintf(stderr,
                         "[CLEAR] f%llu flags=%x color=%08x z=%g stencil=%u rects=%zu vp=%u,%u %ux%u rt=%ux%u depth=%d\n",
                         static_cast<unsigned long long>(frame_ + 1), flags, color, z, stencil, rects.size(), vp.x, vp.y,
                         vp.width, vp.height, color_.texture ? color_.texture->info.width : 0,
                         color_.texture ? color_.texture->info.height : 0, depth_ ? 1 : 0);
        }
        // A stencil clear without a depth clear, or a depth clear to z=0,
        // leaves stale stencil/depth on rasters reused for shadow cameras.
        if ((flags & d3d::clear::stencil) && !(flags & d3d::clear::zbuffer)) {
            ++diag_clear_drop_;
        }
        if (want_depth && z == 0.0f) {
            ++diag_clear_z0_;
        }
        if ((!want_color && !want_depth && !want_stencil) || !bind_targets(color_, depth_)) {
            return;
        }
        auto [tw, th] = target_size();
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        glStencilMask(0xff);
        state_.write_mask = 0xff;
        state_.depth_valid = false;
        float rgba[4];
        color_to_float4(color, rgba);
        Rect area{static_cast<int32_t>(vp.x), static_cast<int32_t>(vp.y), static_cast<int32_t>(vp.x + vp.width),
                  static_cast<int32_t>(vp.y + vp.height)};
        auto clear_rect = [&](Rect r) {
            r.left = std::max({r.left, area.left, 0});
            r.top = std::max({r.top, area.top, 0});
            r.right = std::min({r.right, area.right, static_cast<int32_t>(tw)});
            r.bottom = std::min({r.bottom, area.bottom, static_cast<int32_t>(th)});
            if (r.right <= r.left || r.bottom <= r.top) {
                return;
            }
            set_scissor(r.left, r.top, r.right - r.left, r.bottom - r.top);
            if (want_color) {
                glClearBufferfv(GL_COLOR, 0, rgba);
            }
            if (want_depth && want_stencil) {
                glClearBufferfi(GL_DEPTH_STENCIL, 0, z, static_cast<GLint>(stencil & 0xff));
            } else if (want_depth) {
                glClearBufferfv(GL_DEPTH, 0, &z);
            } else if (want_stencil) {
                GLint s = static_cast<GLint>(stencil & 0xff);
                glClearBufferiv(GL_STENCIL, 0, &s);
            }
        };
        if (rects.empty()) {
            clear_rect(area);
        } else {
            for (const auto& r : rects) {
                clear_rect(r);
            }
        }
    }

    void draw(const DrawCall& c) override {
        ++diag_frame_draws_;
        if (skip_mask_ && skip_draw(c)) {
            return;
        }
        // Causal probe: the two z-fail stencil passes must stay balanced each
        // frame. Integer counters only, no GL calls (docs/selfdiag.md).
        if (c.depth_stencil.stencil) {
            ++diag_sdraws_;
            const uint8_t op = c.depth_stencil.front.depth_fail;
            if (op == 4 || op == 7) {
                ++diag_stencil_incr_;
            } else if (op == 5 || op == 8) {
                ++diag_stencil_decr_;
            }
        }
        if (!bind_targets(color_, depth_)) {
            return;
        }
        GLuint program = program_for(c.key.shader);
        if (!program) {
            return;
        }
        if (program != state_.program) {
            glUseProgram(program);
            state_.program = program;
        }
        bind_vertex_layout(c.key);
        std::array<bool, kMaxStreams> used{};
        for (unsigned i = 0; i < c.key.shader.element_count; ++i) {
            used[c.key.shader.elements[i].stream] = true;
        }
        for (unsigned i = 0; i < kMaxStreams; ++i) {
            if (!used[i]) {
                continue;
            }
            const StreamData& sd = c.streams[i];
            GLsizei stride = c.key.strides[i] ? c.key.strides[i] : 16;
            if (sd.buffer) {
                if (!sd.buffer->buffer) {
                    return;
                }
                glBindVertexBuffer(i, sd.buffer->buffer, sd.offset, stride);
                continue;
            }
            if (!sd.data || sd.size == 0) {
                return;
            }
            GLintptr at = vertex_ring_.write(sd.data, sd.size, 16);
            glBindVertexBuffer(i, vertex_ring_.buffer, at, stride);
        }
        uniform(0, &c.vs, sizeof(c.vs));
        uniform(2, &c.fs, sizeof(c.fs));
        if (c.key.shader.vs_program && c.vs_consts) {
            uniform(1, c.vs_consts, sizeof(VertexConstants));
        }
        if (c.key.shader.ps_program && c.ps_consts) {
            uniform(3, c.ps_consts, sizeof(PixelConstants));
        }
        for (unsigned i = 0; i < c.key.shader.stage_count; ++i) {
            if (!c.key.shader.stages[i].texture) {
                continue;
            }
            GpuTexture* t = c.textures[i];
            if (!t || !t->tex) {
                return;
            }
            if (state_.textures[i] != t->tex) {
                glActiveTexture(GL_TEXTURE0 + i);
                glBindTexture(t->target, t->tex);
                state_.textures[i] = t->tex;
            }
            GLuint s = sampler(c.samplers[i], t->info.levels > 1);
            if (state_.samplers[i] != s) {
                glBindSampler(i, s);
                state_.samplers[i] = s;
            }
        }
        apply_blend(c);
        apply_depth_stencil(c);
        apply_raster(c);
        auto [tw, th] = target_size();
        Viewport v = c.viewport;
        set_viewport(static_cast<GLint>(v.x), static_cast<GLint>(v.y), std::max<uint32_t>(v.width, 1),
                     std::max<uint32_t>(v.height, 1), v.min_z, v.max_z);
        Rect sc{0, 0, static_cast<int32_t>(tw), static_cast<int32_t>(th)};
        if (c.scissor_enable) {
            sc.left = std::clamp(c.scissor.left, 0, static_cast<int32_t>(tw));
            sc.top = std::clamp(c.scissor.top, 0, static_cast<int32_t>(th));
            sc.right = std::clamp(c.scissor.right, sc.left, static_cast<int32_t>(tw));
            sc.bottom = std::clamp(c.scissor.bottom, sc.top, static_cast<int32_t>(th));
            if (sc.right == sc.left || sc.bottom == sc.top) {
                return;
            }
        }
        set_scissor(sc.left, sc.top, sc.right - sc.left, sc.bottom - sc.top);

        GLenum mode = primitive(c.primitive);
        GLenum index_type = c.index32 ? GL_UNSIGNED_INT : GL_UNSIGNED_SHORT;
        if (c.index_buffer) {
            if (!c.index_buffer->buffer) {
                return;
            }
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, c.index_buffer->buffer);
            glDrawElementsBaseVertex(mode, static_cast<GLsizei>(c.index_count), index_type,
                                     reinterpret_cast<const void*>(static_cast<uintptr_t>(c.index_offset)),
                                     c.base_vertex);
        } else if (c.indices) {
            size_t bytes = static_cast<size_t>(c.index_count) * (c.index32 ? 4 : 2);
            GLintptr at = index_ring_.write(c.indices, bytes, 4);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, index_ring_.buffer);
            glDrawElementsBaseVertex(mode, static_cast<GLsizei>(c.index_count), index_type,
                                     reinterpret_cast<const void*>(at), c.base_vertex);
        } else {
            glDrawArrays(mode, static_cast<GLint>(c.first_vertex), static_cast<GLsizei>(c.vertex_count));
        }
        if (tracing_) {
            trace_draw(c);
        }
        ++draws_;
    }

    bool draw_light_pools(const LightPoolPass& pass) override {
        if (pass.vertices.empty() || !color_.texture || !depth_ || !depth_->tex) {
            return false;
        }
        if (!pool_program_) {
            std::string log;
            pool_program_ = link(kPoolVs, kPoolFs, log);
            if (!pool_program_) {
                std::fprintf(stderr, "[GLES] light pool program failed: %s\n", log.c_str());
                return false;
            }
            glGenVertexArrays(1, &pool_vao_);
            glBindVertexArray(pool_vao_);
            for (GLuint i = 0; i < 4; ++i) {
                glEnableVertexAttribArray(i);
                glVertexAttribFormat(i, 4, GL_FLOAT, GL_FALSE, i * 16);
                glVertexAttribBinding(i, 0);
            }
            state_.vao = pool_vao_;
        }
        if (!bind_targets(color_, nullptr)) {
            return false;
        }
        glUseProgram(pool_program_);
        state_.program = pool_program_;
        glUniformMatrix4fv(glGetUniformLocation(pool_program_, "u_inverse"), 1, GL_FALSE, pass.inverse_view_projection);
        glUniform4fv(glGetUniformLocation(pool_program_, "u_fog"), 1, pass.fog);
        if (state_.vao != pool_vao_) {
            glBindVertexArray(pool_vao_);
            state_.vao = pool_vao_;
        }
        size_t bytes = pass.vertices.size() * sizeof(LightPoolVertex);
        GLintptr at = vertex_ring_.write(pass.vertices.data(), bytes, 16);
        glBindVertexBuffer(0, vertex_ring_.buffer, at, sizeof(LightPoolVertex));
        bind_unit0(depth_->tex, GL_TEXTURE_2D, nearest_sampler());
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ONE);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_POLYGON_OFFSET_FILL);
        // Restore the mask the State{} reset below claims is active, otherwise
        // every later draw with write_mask 0xf leaves the alpha channel frozen.
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        state_ = State{.program = state_.program, .vao = state_.vao};
        auto [tw, th] = target_size();
        set_viewport(0, 0, tw, th, 0, 1);
        set_scissor(0, 0, tw, th);
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(pass.vertices.size()));
        return true;
    }

    void stretch(RenderTarget src, const Rect& sr, RenderTarget dst, const Rect& dr, bool linear) override {
        if (!src.texture || !dst.texture || src.texture->info.format != GpuFormat::bgra8 ||
            dst.texture->info.format != GpuFormat::bgra8) {
            return;
        }
        current();
        GLuint read = fbo({src.texture->tex, src.face, src.level, 0}, src.texture, nullptr);
        GLuint draw = fbo({dst.texture->tex, dst.face, dst.level, 0}, dst.texture, nullptr);
        if (!read || !draw) {
            return;
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw);
        glDisable(GL_SCISSOR_TEST);
        glBlitFramebuffer(sr.left, sr.top, sr.right, sr.bottom, dr.left, dr.top, dr.right, dr.bottom,
                          GL_COLOR_BUFFER_BIT, linear ? GL_LINEAR : GL_NEAREST);
        glEnable(GL_SCISSOR_TEST);
        bound_fbo_ = ~0u;
    }

    void generate_mipmaps(GpuTexture* t) override {
        if (!t || !t->tex || t->info.levels < 2 || t->info.format != GpuFormat::bgra8) {
            return;
        }
        current();
        glActiveTexture(GL_TEXTURE0 + kScratchUnit);
        glBindTexture(t->target, t->tex);
        glGenerateMipmap(t->target);
    }

    void ensure_upscale_programs() {
        if (upscale_programs_ready_) {
            return;
        }
        upscale_programs_ready_ = true;
        std::string log;
        auto link_fs = [&](const char* fs, const char* name) -> GLuint {
            GLuint p = link(kQuadVs, fs, log);
            if (!p) {
                std::fprintf(stderr, "[GLES] upscale %s program failed: %s\n", name, log.c_str());
            }
            return p;
        };
        using upscale_glsl::Kernel;
        easu_program_ = link_fs(upscale_glsl::fragment(Kernel::Easu, false).c_str(), "easu");
        if (easu_program_) easu_params_ = glGetUniformLocation(easu_program_, "u_params");
        rcas_program_ = link_fs(upscale_glsl::fragment(Kernel::Rcas, false).c_str(), "rcas");
        if (rcas_program_) rcas_params_ = glGetUniformLocation(rcas_program_, "u_params");
        sgsr1_program_ = link_fs(upscale_glsl::fragment(Kernel::Sgsr1, false).c_str(), "sgsr1");
        if (sgsr1_program_) {
            sgsr1_viewport_ = glGetUniformLocation(sgsr1_program_, "u_viewport");
            sgsr1_edge_ = glGetUniformLocation(sgsr1_program_, "u_edge");
        }
        bicubic_program_ = link_fs(upscale_glsl::fragment(Kernel::Bicubic, false).c_str(), "bicubic");
        if (bicubic_program_) bicubic_params_ = glGetUniformLocation(bicubic_program_, "u_params");
        fxaa_program_ = link_fs(upscale_glsl::fragment(Kernel::Fxaa, false).c_str(), "fxaa");
        if (fxaa_program_) fxaa_params_ = glGetUniformLocation(fxaa_program_, "u_params");
    }

    // Fullscreen quad pass: dst FBO <- src texture with the current program
    // already bound (uniforms set by the caller, except u_dst/u_src below).
    bool upscale_quad(GLuint program, GpuTexture* src, GpuTexture* dst) {
        if (!program || !bind_targets(RenderTarget{dst, 0, 0}, nullptr)) {
            return false;
        }
        glUseProgram(program);
        glBindVertexArray(empty_vao_);
        state_ = State{.program = program, .vao = empty_vao_};
        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        state_.write_mask = 0xff;
        state_.blend_valid = true;
        state_.blend = false;
        state_.depth_valid = true;
        state_.depth = DepthStencilDesc{};
        state_.raster_valid = true;
        uint32_t dw = std::max<uint32_t>(dst->info.width, 1);
        uint32_t dh = std::max<uint32_t>(dst->info.height, 1);
        set_viewport(0, 0, dw, dh, 0, 1);
        set_scissor(0, 0, dw, dh);
        GLint dst_loc = glGetUniformLocation(program, "u_dst");
        GLint src_loc = glGetUniformLocation(program, "u_src");
        // Texture -> texture: both store D3D rows top-first at GL row 0, so the
        // quad must NOT mirror (that is only right for show()'s window blit,
        // whose row 0 is the bottom of the screen). Mirroring here flipped
        // single-pass filters (bicubic, SGSR1) upside down.
        if (dst_loc >= 0) glUniform4f(dst_loc, -1, -1, 1, 1);
        if (src_loc >= 0) glUniform4f(src_loc, 0, 0, 1, 1);
        bind_unit0(src->tex, GL_TEXTURE_2D, linear_sampler());
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        bound_fbo_ = ~0u;  // force bind_targets() to rebind before the next draw
        return true;
    }

    // World -> backbuffer upscale at the HUD split. Bilinear is a GPU blit
    // (no shader); every other filter is one fullscreen quad (two for
    // FSR1: EASU into temp, RCAS into dst), plus an optional FXAA pass.
    // D3D rows map 1:1 onto GL FBO rows, so (unlike show()'s window blit)
    // the quad covers NDC (-1,-1)-(1,1) with UV (0,0)-(1,1): no mirror.
    bool upscale(GpuTexture* src, GpuTexture* dst, UpscaleFilter filter, float sharpness, bool fxaa) override {
        if (!src || !src->tex || !dst || !dst->tex || src->info.format != GpuFormat::bgra8 ||
            dst->info.format != GpuFormat::bgra8) {
            return false;
        }
        current();
        ensure_upscale_programs();
        uint32_t sw = std::max<uint32_t>(src->info.width, 1);
        uint32_t sh = std::max<uint32_t>(src->info.height, 1);
        uint32_t dw = std::max<uint32_t>(dst->info.width, 1);
        uint32_t dh = std::max<uint32_t>(dst->info.height, 1);
        auto blit_full = [&](GpuTexture* a, GpuTexture* b) {
            stretch(RenderTarget{a, 0, 0}, Rect{0, 0, static_cast<int32_t>(a->info.width), static_cast<int32_t>(a->info.height)},
                    RenderTarget{b, 0, 0}, Rect{0, 0, static_cast<int32_t>(b->info.width), static_cast<int32_t>(b->info.height)},
                    true);
        };
        // Upscale target for the FXAA ping-pong and the FSR1 EASU output.
        auto temp_for = [&](uint32_t w, uint32_t h) -> GpuTexture* {
            if (upscale_temp_ && upscale_temp_->info.width == w && upscale_temp_->info.height == h) {
                return upscale_temp_;
            }
            destroy_texture(upscale_temp_);
            TextureInfo info;
            info.width = w;
            info.height = h;
            info.format = GpuFormat::bgra8;
            info.render_target = true;
            upscale_temp_ = create_texture(info);
            return upscale_temp_;
        };
        bool ok = false;
        switch (filter) {
        case UpscaleFilter::Bilinear: blit_full(src, dst); ok = true; break;
        case UpscaleFilter::Bicubic:
            if (bicubic_program_) {
                glUseProgram(bicubic_program_);
                state_.program = bicubic_program_;
                const upscale::Vec4f p = upscale::easu_params(sw, sh);
                glUniform4f(bicubic_params_, p.x, p.y, p.z, p.w);
                ok = upscale_quad(bicubic_program_, src, dst);
            }
            break;
        case UpscaleFilter::Sgsr1:
            if (sgsr1_program_) {
                glUseProgram(sgsr1_program_);
                const upscale::Vec4f v = upscale::sgsr1_viewport(sw, sh);
                glUniform4f(sgsr1_viewport_, v.x, v.y, v.z, v.w);
                glUniform2f(sgsr1_edge_, upscale::kSgsr1EdgeThreshold, upscale::kSgsr1EdgeSharpness);
                state_.program = sgsr1_program_;
                ok = upscale_quad(sgsr1_program_, src, dst);
            }
            break;
        case UpscaleFilter::Sgsr2:
            // Temporal only (upscale_temporal carries depth + history): the
            // spatial entry cannot run it. The d3d9 hook never passes it here.
            ok = false;
            break;
        case UpscaleFilter::Fsr1: {
            // `sharpness` is already the RCAS coefficient 2^-stops (renderer.hpp).
            const float coeff = std::clamp(sharpness, 0.25f, 1.0f);
            if (easu_program_ && rcas_program_) {
                GpuTexture* tmp = temp_for(dw, dh);
                if (!tmp) break;
                glUseProgram(easu_program_);
                state_.program = easu_program_;
                const upscale::Vec4f p = upscale::easu_params(sw, sh);
                glUniform4f(easu_params_, p.x, p.y, p.z, p.w);
                if (!upscale_quad(easu_program_, src, tmp)) break;
                glUseProgram(rcas_program_);
                state_.program = rcas_program_;
                const upscale::Vec4f r = upscale::rcas_params(dw, dh, coeff);
                glUniform4f(rcas_params_, r.x, r.y, r.z, r.w);
                ok = upscale_quad(rcas_program_, tmp, dst);
            }
            break;
        }
        }
        if (!ok) {
            return false;
        }
        if (fxaa && fxaa_program_) {
            GpuTexture* tmp = temp_for(dw, dh);
            if (!tmp) return true;  // upscale landed; FXAA skipped without scratch
            glUseProgram(fxaa_program_);
            state_.program = fxaa_program_;
            glUniform4f(fxaa_params_, 1.0f / dw, 1.0f / dh, 0.0f, 0.0f);
            if (upscale_quad(fxaa_program_, dst, tmp)) {
                blit_full(tmp, dst);
            }
        }
        return true;
    }

    // Snapdragon GSR 2 temporal path (mobile 2-pass-FS, fragment quads).
    // Convert renders camera motion + depth clip into a render-res RGBA16F
    // target from the world depth plus an all-zero velocity texture (dynamic
    // objects are not covered yet, so every pixel takes the depth
    // reprojection path); upscale accumulates into the backbuffer from color
    // + motion + display-res history; the backbuffer is then blitted back
    // into history for the next frame. Any failure returns false and the
    // d3d9 hook falls back to spatial SGSR1 with a log line.
    void ensure_temporal_programs() {
        if (temporal_ready_) {
            return;
        }
        temporal_ready_ = true;
        std::string log;
        auto link_fs = [&](const char* fs, const char* name) -> GLuint {
            GLuint p = link(kQuadVs, fs, log);
            if (!p) {
                std::fprintf(stderr, "[GLES] sgsr2 %s program failed: %s\n", name, log.c_str());
            }
            return p;
        };
        using upscale_glsl::Sgsr2Pass;
        sgsr2c_program_ = link_fs(upscale_glsl::sgsr2_fragment(Sgsr2Pass::Convert, false).c_str(), "convert");
        if (sgsr2c_program_) {
            sgsr2c_dst_ = glGetUniformLocation(sgsr2c_program_, "u_dst");
            sgsr2c_src_ = glGetUniformLocation(sgsr2c_program_, "u_src");
            sgsr2c_depth_ = glGetUniformLocation(sgsr2c_program_, "T_depth");
            sgsr2c_vel_ = glGetUniformLocation(sgsr2c_program_, "T_vel");
            sgsr2c_clip_ = glGetUniformLocation(sgsr2c_program_, "P_clipToPrevClip");
            sgsr2c_render_ = glGetUniformLocation(sgsr2c_program_, "P_renderSize");
            sgsr2c_rcp_ = glGetUniformLocation(sgsr2c_program_, "P_renderSizeRcp");
            sgsr2c_fov_ = glGetUniformLocation(sgsr2c_program_, "P_cameraFovAngleHor");
        }
        sgsr2u_program_ = link_fs(upscale_glsl::sgsr2_fragment(Sgsr2Pass::Upscale, false).c_str(), "upscale");
        if (sgsr2u_program_) {
            sgsr2u_dst_ = glGetUniformLocation(sgsr2u_program_, "u_dst");
            sgsr2u_src_ = glGetUniformLocation(sgsr2u_program_, "u_src");
            sgsr2u_prev_ = glGetUniformLocation(sgsr2u_program_, "T_prev");
            sgsr2u_motion_ = glGetUniformLocation(sgsr2u_program_, "T_motion");
            sgsr2u_color_ = glGetUniformLocation(sgsr2u_program_, "T_color");
            sgsr2u_render_ = glGetUniformLocation(sgsr2u_program_, "P_renderSize");
            sgsr2u_rcp_ = glGetUniformLocation(sgsr2u_program_, "P_renderSizeRcp");
            sgsr2u_output_ = glGetUniformLocation(sgsr2u_program_, "P_outputSize");
            sgsr2u_jitter_ = glGetUniformLocation(sgsr2u_program_, "P_jitterOffset");
            sgsr2u_scale_ = glGetUniformLocation(sgsr2u_program_, "P_scaleRatio");
            sgsr2u_minlerp_ = glGetUniformLocation(sgsr2u_program_, "P_minLerpContribution");
            sgsr2u_reset_ = glGetUniformLocation(sgsr2u_program_, "P_reset");
        }
    }

    // Size-keyed persistent target (history / motion / zero velocity).
    // Recreated on size/format change, which also drops stale history.
    bool temporal_target(GpuTexture*& t, uint32_t w, uint32_t h, GpuFormat fmt) {
        if (t && t->info.width == w && t->info.height == h && t->info.format == fmt) {
            return true;
        }
        destroy_texture(t);
        t = nullptr;
        TextureInfo info;
        info.width = w;
        info.height = h;
        info.format = fmt;
        info.render_target = true;
        t = create_texture(info);
        return t != nullptr;
    }

    void bind_temporal_unit(GLuint unit, GLuint tex, GLuint smp) {
        glActiveTexture(GL_TEXTURE0 + unit);
        glBindTexture(GL_TEXTURE_2D, tex);
        glBindSampler(unit, smp);
        state_.textures[unit] = tex;
        state_.samplers[unit] = smp;
    }

    // Fullscreen pass preamble shared by both SGSR2 passes (no blending,
    // no depth, identity quad mapping like upscale_quad).
    bool temporal_begin(GLuint program, GpuTexture* dst) {
        if (!program || !bind_targets(RenderTarget{dst, 0, 0}, nullptr)) {
            return false;
        }
        glUseProgram(program);
        glBindVertexArray(empty_vao_);
        state_.program = program;
        state_.vao = empty_vao_;
        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        state_.write_mask = 0xff;
        state_.blend_valid = true;
        state_.blend = false;
        state_.depth_valid = true;
        state_.depth = DepthStencilDesc{};
        state_.raster_valid = true;
        uint32_t dw = std::max<uint32_t>(dst->info.width, 1);
        uint32_t dh = std::max<uint32_t>(dst->info.height, 1);
        set_viewport(0, 0, dw, dh, 0, 1);
        set_scissor(0, 0, dw, dh);
        return true;
    }

    void temporal_end() {
        bound_fbo_ = ~0u;  // force bind_targets() to rebind before the next draw
    }

    bool sgsr2_convert_pass(const TemporalFrame& f, GpuTexture* motion) {
        if (!temporal_begin(sgsr2c_program_, motion)) {
            return false;
        }
        const float rw = static_cast<float>(std::max<uint32_t>(f.render_w, 1));
        const float rh = static_cast<float>(std::max<uint32_t>(f.render_h, 1));
        if (sgsr2c_dst_ >= 0) glUniform4f(sgsr2c_dst_, -1, -1, 1, 1);
        if (sgsr2c_src_ >= 0) glUniform4f(sgsr2c_src_, 0, 0, 1, 1);
        if (sgsr2c_clip_ >= 0) glUniform4fv(sgsr2c_clip_, 4, f.clip_to_prev);
        if (sgsr2c_render_ >= 0) glUniform2f(sgsr2c_render_, rw, rh);
        if (sgsr2c_rcp_ >= 0) glUniform2f(sgsr2c_rcp_, 1.0f / rw, 1.0f / rh);
        if (sgsr2c_fov_ >= 0) glUniform1f(sgsr2c_fov_, f.fov_h_tan);
        if (sgsr2c_depth_ >= 0) glUniform1i(sgsr2c_depth_, 0);
        if (sgsr2c_vel_ >= 0) glUniform1i(sgsr2c_vel_, 1);
        bind_temporal_unit(0, f.depth->tex, nearest_sampler());
        bind_temporal_unit(1, temporal_vel_->tex, nearest_sampler());
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        temporal_end();
        return true;
    }

    bool sgsr2_upscale_pass(const TemporalFrame& f, GpuTexture* motion, GpuTexture* hist, GpuTexture* dst) {
        if (!temporal_begin(sgsr2u_program_, dst)) {
            return false;
        }
        const float rw = static_cast<float>(std::max<uint32_t>(f.render_w, 1));
        const float rh = static_cast<float>(std::max<uint32_t>(f.render_h, 1));
        const float dw = static_cast<float>(std::max<uint32_t>(f.display_w, 1));
        const float dh = static_cast<float>(std::max<uint32_t>(f.display_h, 1));
        if (sgsr2u_dst_ >= 0) glUniform4f(sgsr2u_dst_, -1, -1, 1, 1);
        if (sgsr2u_src_ >= 0) glUniform4f(sgsr2u_src_, 0, 0, 1, 1);
        if (sgsr2u_render_ >= 0) glUniform2f(sgsr2u_render_, rw, rh);
        if (sgsr2u_rcp_ >= 0) glUniform2f(sgsr2u_rcp_, 1.0f / rw, 1.0f / rh);
        if (sgsr2u_output_ >= 0) glUniform2f(sgsr2u_output_, dw, dh);
        if (sgsr2u_jitter_ >= 0) glUniform2f(sgsr2u_jitter_, f.jitter_x, f.jitter_y);
        if (sgsr2u_scale_ >= 0) glUniform2f(sgsr2u_scale_, dw / rw, dh / rh);
        if (sgsr2u_minlerp_ >= 0) glUniform1f(sgsr2u_minlerp_, f.min_lerp);
        if (sgsr2u_reset_ >= 0) glUniform1f(sgsr2u_reset_, f.reset != 0 ? 1.0f : 0.0f);
        if (sgsr2u_prev_ >= 0) glUniform1i(sgsr2u_prev_, 0);
        if (sgsr2u_motion_ >= 0) glUniform1i(sgsr2u_motion_, 1);
        if (sgsr2u_color_ >= 0) glUniform1i(sgsr2u_color_, 2);
        bind_temporal_unit(0, hist->tex, linear_sampler());
        bind_temporal_unit(1, motion->tex, nearest_sampler());
        bind_temporal_unit(2, f.color->tex, nearest_sampler());
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        temporal_end();
        return true;
    }

    bool upscale_temporal(const TemporalFrame& f) override {
        if (!f.color || !f.color->tex || !f.depth || !f.depth->tex || !f.dst || !f.dst->tex ||
            f.color->info.format != GpuFormat::bgra8 || f.dst->info.format != GpuFormat::bgra8 ||
            f.depth->info.format != GpuFormat::depth || f.render_w == 0 || f.render_h == 0 || f.display_w == 0 ||
            f.display_h == 0) {
            return false;
        }
        current();
        ensure_temporal_programs();
        if (!sgsr2c_program_ || !sgsr2u_program_) {
            return false;
        }
        if (!temporal_target(temporal_motion_, f.render_w, f.render_h, GpuFormat::rgba16f)) {
            return false;
        }
        if (!temporal_target(temporal_vel_, f.render_w, f.render_h, GpuFormat::bgra8)) {
            return false;
        }
        if (!temporal_target(temporal_hist_, f.display_w, f.display_h, GpuFormat::bgra8)) {
            return false;
        }
        if (!sgsr2_convert_pass(f, temporal_motion_)) {
            return false;
        }
        if (!sgsr2_upscale_pass(f, temporal_motion_, temporal_hist_, f.dst)) {
            return false;
        }
        // Preserve the pre-HUD result as next frame's history (exact blit).
        const int32_t dw = static_cast<int32_t>(f.display_w);
        const int32_t dh = static_cast<int32_t>(f.display_h);
        stretch(RenderTarget{f.dst, 0, 0}, Rect{0, 0, dw, dh}, RenderTarget{temporal_hist_, 0, 0}, Rect{0, 0, dw, dh},
                false);
        return true;
    }

    bool read_back(RenderTarget src, void* out, uint32_t pitch) override {
        if (!src.texture || src.texture->info.format != GpuFormat::bgra8) {
            return false;
        }
        current();
        uint32_t w = level_dim(src.texture->info.width, src.level);
        uint32_t h = level_dim(src.texture->info.height, src.level);
        if (!read_rgba(src, w, h)) {
            return false;
        }
        for (uint32_t y = 0; y < h; ++y) {
            const uint8_t* s = scratch_.data() + static_cast<size_t>(y) * w * 4;
            auto* d = static_cast<uint8_t*>(out) + static_cast<size_t>(y) * pitch;
            for (uint32_t x = 0; x < w; ++x) {
                bool bgra = src.texture->bgra_storage;
                d[4 * x] = s[4 * x + (bgra ? 0 : 2)];
                d[4 * x + 1] = s[4 * x + 1];
                d[4 * x + 2] = s[4 * x + (bgra ? 2 : 0)];
                d[4 * x + 3] = s[4 * x + 3];
            }
        }
        return true;
    }

    void present(GpuTexture* bb) override {
        current();
        ++frame_;
        update_fps_counter();
        poll_trigger();
        tracing_ = should_capture(frame_ + 1) || trigger_frames_ > 0;
        show(bb);
        close_ring_frame();
        run_glitch_probe(bb);
        if (should_capture(frame_)) {
            capture(bb, options_.capture_dir / std::format("frame_{:05}.png", frame_));
        }
        if (trigger_frames_ > 0) {
            --trigger_frames_;
            capture(bb, trigger_dir_ / std::format("trigger_{:06}.png", frame_));
        }
        // Causal findings for this frame, then reset the per-frame counters.
        if (diag_stencil_incr_ != diag_stencil_decr_) {
            std::fprintf(stderr, "[GLITCH] f%llu stencil-imbalance incr=%u decr=%u sdraws=%u draws=%llu\n",
                         static_cast<unsigned long long>(frame_), diag_stencil_incr_, diag_stencil_decr_,
                         diag_sdraws_, static_cast<unsigned long long>(draws_));
        }
        if (diag_clear_drop_) {
            std::fprintf(stderr, "[GLITCH] f%llu stencil-clear-dropped n=%u\n",
                         static_cast<unsigned long long>(frame_), diag_clear_drop_);
        }
        if (diag_clear_z0_) {
            std::fprintf(stderr, "[GLITCH] f%llu depth-clear-z0 n=%u\n",
                         static_cast<unsigned long long>(frame_), diag_clear_z0_);
        }
        diag_last_incr_ = diag_stencil_incr_;
        diag_last_decr_ = diag_stencil_decr_;
        diag_stencil_incr_ = diag_stencil_decr_ = diag_sdraws_ = 0;
        diag_clear_drop_ = diag_clear_z0_ = 0;
        report_progress();
        // Per-frame counters are consumed by run_glitch_probe() above; start
        // the next frame from zero.
        diag_frame_draws_ = 0;
        diag_frame_clears_ = 0;
    }

    struct ThumbMetrics {
        float lum = 0.0f;
        float black = 0.0f;  // % of cells that are essentially pure black
        float blue = 0.0f;   // % of cells that are saturated blue/cyan
    };

    static ThumbMetrics thumb_metrics(const uint8_t* p) {
        constexpr int kCells = GlitchProbe::kW * GlitchProbe::kH;
        double sum = 0.0;
        int black = 0;
        int blue = 0;
        for (int i = 0; i < kCells; ++i) {
            const int r = p[4 * i], g = p[4 * i + 1], b = p[4 * i + 2];
            sum += (r + g + b) / 3.0;
            if (r < 12 && g < 12 && b < 12) {
                ++black;
            }
            if (b > 140 && r < 80 && g < 120) {
                ++blue;
            }
        }
        return {static_cast<float>(sum / kCells), 100.0f * black / kCells, 100.0f * blue / kCells};
    }

    struct FrameDiag {
        uint64_t frame = ~0ull;
        uint64_t draws = 0;
        uint32_t clears = 0;
        ThumbMetrics thumb{};
    };

    // Runtime self-diagnostic (docs/selfdiag.md): one GPU->GPU downsample to a
    // 64x36 thumb plus a 9 KB readback every glitch_every_ frames. No 8 MB
    // read_rgba() and no burst of photos: a confirmed anomaly saves ONE tiny
    // PNG taken from the classifier's history (the real glitch frame, not the
    // clean frame that follows it).
    void run_glitch_probe(GpuTexture* bb) {
        if (!glitch_probe_on_ || !bb || !bb->tex) {
            return;
        }
        const bool burst = glitch_burst_ > 0;
        if (!burst && frame_ % glitch_every_ != 0) {
            return;
        }
        if (burst) {
            --glitch_burst_;
        }
        GLuint read = fbo({bb->tex, 0, 0, 0}, bb, nullptr);
        if (!read) {
            return;
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, glitch_fbo_);
        glDisable(GL_SCISSOR_TEST);
        glBlitFramebuffer(0, 0, static_cast<GLsizei>(bb->info.width), static_cast<GLsizei>(bb->info.height), 0, 0,
                          GlitchProbe::kW, GlitchProbe::kH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        glEnable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, glitch_fbo_);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, GlitchProbe::kW, GlitchProbe::kH, GL_RGBA, GL_UNSIGNED_BYTE, glitch_buf_.data());
        bound_fbo_ = ~0u;  // force bind_targets() to rebind before the next draw

        const GlitchProbe::Result r = glitch_probe_.sample(glitch_buf_.data(), frame_);
        const ThumbMetrics m = thumb_metrics(glitch_buf_.data());
        frame_diag_[frame_ % frame_diag_.size()] = FrameDiag{frame_, diag_frame_draws_, diag_frame_clears_, m};

        // H1 was FALSIFIED in hardware (h1-diag.log): 0 of 2747 black frames
        // had 0 draws; the long black stretches are legitimate loading/fade
        // screens with 1-2 draws. Log only the TRANSITION into black, once,
        // and never during the logo/load warmup.
        const bool black_now = m.black > 90.0f;  // thumb_metrics returns a percentage (0..100)
        if (black_now && !glitch_last_black_ && programs_.size() >= 30) {
            std::fprintf(stderr,
                         "[GLITCH] f%llu black-enter lum=%.1f black=%.1f%% blue=%.1f%% draws=%llu clears=%u "
                         "progs=%zu\n",
                         static_cast<unsigned long long>(frame_), m.lum, m.black, m.blue,
                         static_cast<unsigned long long>(diag_frame_draws_), diag_frame_clears_, programs_.size());
        }
        glitch_last_black_ = black_now;
        // A STRONG full-screen change is a real glitch candidate (confirmed
        // ones measure mean 58-102, bbox 0.7-1.0). Save ONE full-size PNG of
        // that exact frame; the [GLITCH] line one sample later says whether it
        // was an A-B-A glitch or a legitimate cut. Max one per 30 frames.
        if (r.mean > 45.0f && r.bbox > 0.60f && diag_frame_draws_ > 100 &&
            frame_ - glitch_last_capture_ >= 30 && !trigger_dir_.empty()) {
            glitch_last_capture_ = frame_;
            capture(bb, trigger_dir_ / std::format("glitch_{:06}.png", frame_));
            std::fprintf(stderr,
                         "[GLITCH] frame-candidate f%llu mean=%.2f p64=%.1f%% bbox=%.2f bias=%.1f "
                         "draws=%llu clears=%u saved (1 full PNG)\n",
                         static_cast<unsigned long long>(frame_), r.mean, r.p64 * 100.0, r.bbox, r.channel_bias,
                         static_cast<unsigned long long>(diag_frame_draws_), diag_frame_clears_);
            glitch_burst_ = 30;
        }
        // Loading screens / logo fades are full-screen colour changes on a
        // quiet scene and look exactly like corruption. Only start reporting
        // once the game has actually compiled a scene's worth of programs.
        const bool game_ready = programs_.size() >= 30;
        if (r.anomaly && game_ready && r.frame != glitch_last_reported_) {
            glitch_last_reported_ = r.frame;
            const auto& ath = glitch_probe_.anomaly_thumb();
            const ThumbMetrics am = thumb_metrics(ath.data());
            const FrameDiag& fd = frame_diag_[r.frame % frame_diag_.size()];
            const bool have_fd = fd.frame == r.frame;
            const long long fdraws = have_fd ? static_cast<long long>(fd.draws) : -1LL;
            const int fclears = have_fd ? static_cast<int>(fd.clears) : -1;
            if (!trigger_dir_.empty()) {
                std::array<uint8_t, GlitchProbe::kBytes> flipped{};
                for (int y = 0; y < GlitchProbe::kH; ++y) {
                    std::copy_n(ath.data() + static_cast<size_t>(GlitchProbe::kH - 1 - y) * GlitchProbe::kW * 4,
                                static_cast<size_t>(GlitchProbe::kW) * 4,
                                flipped.data() + static_cast<size_t>(y) * GlitchProbe::kW * 4);
                }
                for (size_t i = 3; i < flipped.size(); i += 4) {
                    flipped[i] = 255;
                }
                const auto path = trigger_dir_ / std::format("glitch_{:06}_thumb.png", r.frame);
                if (write_png(path, flipped.data(), GlitchProbe::kW, GlitchProbe::kH)) {
                    std::fprintf(stderr, "[CAPTURE] %s (64x36, 1 PNG of the glitch frame)\n", path.c_str());
                }
            }
            std::fprintf(stderr,
                         "[GLITCH] f%llu kind=%s mean=%.2f p32=%.1f%% p64=%.1f%% bbox=%.2f bias=%.1f ret=%.2f "
                         "base=%.2f progs=%zu lum=%.1f black=%.1f%% blue=%.1f%% draws=%lld clears=%d\n",
                         static_cast<unsigned long long>(r.frame), GlitchProbe::name(r.kind), r.mean, r.p32 * 100.0,
                         r.p64 * 100.0, r.bbox, r.channel_bias, r.return_ratio, r.baseline, programs_.size(), am.lum,
                         am.black, am.blue, fdraws, fclears);
        }
    }

    // MA_TRACE_TRIGGER names a file (files/trace_now): when it appears, the
    // next two frames are captured (PNG next to it) and every draw and clear
    // in them is logged, without restarting the game.
    // One-time capability report (docs/modern CAPS): what this device can run
    // and why the rest is disabled. Logged as [CAPS] lines.
    void log_device_caps() {
        ma::host::caps::DeviceCaps caps = ma::host::caps::collect_caps();
        caps.gles.renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
        GLint n = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &n);
        for (GLint i = 0; i < n; ++i) {
            caps.gles.extensions.emplace_back(reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, i)));
        }
        std::fprintf(stderr, "%s\n%s\n", ma::host::caps::caps_log(caps).c_str(),
                     ma::host::caps::features_log(caps).c_str());
    }

    // On-screen FPS counter (GameActivity polls ma_host_android_fps()).
    void update_fps_counter() { note_present_frame(); }

    // Live A/B bisection (no restart, no PNGs): write a bit mask to
    // files/skip_mask (e.g. `echo 1 > skip_mask`) and draws of that class are
    // dropped until the file changes; delete the file to restore. Bits:
    // 1 stencil, 2 small render target (<640 wide), 4 blended untextured,
    // 8 pre-transformed, 16 blended textured, 32 z-test off, 64 samples a
    // render-target texture, 128 opaque world (z-test on, no blend).
    bool skip_draw(const DrawCall& c) const {
        const bool rt_small = color_.texture && color_.texture->info.width < 640;
        const bool blend = c.key.blend_enable != 0;
        const bool tex = c.textures[0] != nullptr;
        const bool ztest = c.depth_stencil.depth_test;
        const bool samples_rt = tex && c.textures[0]->info.render_target;
        return ((skip_mask_ & 1) && c.depth_stencil.stencil) || ((skip_mask_ & 2) && rt_small) ||
               ((skip_mask_ & 4) && blend && !tex) || ((skip_mask_ & 8) && c.key.shader.pretransformed) ||
               ((skip_mask_ & 16) && blend && tex) || ((skip_mask_ & 32) && !ztest) ||
               ((skip_mask_ & 64) && samples_rt) || ((skip_mask_ & 128) && ztest && !blend && !rt_small);
    }

    void poll_skip_mask() {
        if (trigger_.empty() || frame_ % 30 != 0) {
            return;
        }
        std::error_code ec;
        const auto path = trigger_.parent_path() / "skip_mask";
        uint32_t mask = 0;
        if (std::filesystem::exists(path, ec)) {
            if (FILE* f = std::fopen(path.c_str(), "r")) {
                if (std::fscanf(f, "%u", &mask) != 1) {
                    mask = 0;
                }
                std::fclose(f);
            }
        }
        if (mask != skip_mask_) {
            skip_mask_ = mask;
            std::fprintf(stderr, "[SKIPMASK] f%llu mask=%u\n", static_cast<unsigned long long>(frame_), mask);
        }
    }

    void poll_trigger() {
        poll_skip_mask();
        if (trigger_.empty() || frame_ % 15 != 0) {
            return;
        }
        std::error_code ec;
        if (std::filesystem::exists(trigger_, ec)) {
            std::filesystem::remove(trigger_, ec);
            trigger_frames_ = 3;
            // Sample EVERY frame briefly: a one-frame shadow flicker has only
            // a 1/6 chance of being seen at the normal sampling period.
            glitch_burst_ = 30;
            std::fprintf(stderr, "[TRACE] trigger at frame %llu (glitch probe burst: 30 consecutive frames)\n",
                         static_cast<unsigned long long>(frame_));
        }
    }

    void present_image(const uint8_t* bgra, uint32_t width, uint32_t height, uint32_t pitch) override {
        current();
        if (!image_ || image_->info.width != width || image_->info.height != height) {
            destroy_texture(image_);
            TextureInfo info;
            info.width = width;
            info.height = height;
            info.opaque = true;
            image_ = create_texture(info);
        }
        upload(image_, 0, 0, bgra, pitch);
        ++image_frame_;
        show(image_);
        close_ring_frame();
        if (should_capture(image_frame_)) {
            capture(image_, options_.capture_dir / std::format("movie_{:05}.png", image_frame_));
        }
        report_progress();
    }

    uint64_t frame() const override { return frame_; }
    uint64_t image_frame() const override { return image_frame_; }

private:
    struct State {
        GLuint program = 0;
        GLuint vao = 0;
        std::array<GLuint, kMaxStages> textures{};
        std::array<GLuint, kMaxStages> samplers{};
        bool blend_valid = false;
        bool blend = false;
        std::array<GLenum, 6> blend_func{};
        uint8_t write_mask = 0xff;
        float blend_color[4] = {-1, -1, -1, -1};
        bool depth_valid = false;
        DepthStencilDesc depth{};
        uint32_t stencil_ref = ~0u;
        bool raster_valid = false;
        uint8_t cull = 0;
        float depth_bias = 0;
        float slope_bias = 0;
        std::array<GLint, 4> viewport{-1, -1, -1, -1};
        float depth_range[2] = {-1, -1};
        std::array<GLint, 4> scissor{-1, -1, -1, -1};
    };

    void current() {
        // Render thread (task T5): every GL call runs on the creating thread
        // (the game thread when synchronous, the worker when threaded).
        assert(std::this_thread::get_id() == owner_ && "GLES renderer used off its owner thread");
        if (eglGetCurrentContext() != context_) {
            eglMakeCurrent(display_, window_surface_ != EGL_NO_SURFACE ? window_surface_ : pbuffer_,
                           window_surface_ != EGL_NO_SURFACE ? window_surface_ : pbuffer_, context_);
        }
    }

    std::pair<uint32_t, uint32_t> target_size() const {
        GpuTexture* t = color_.texture ? color_.texture : depth_;
        if (!t) {
            return {1, 1};
        }
        uint32_t level = color_.texture ? color_.level : 0;
        return {level_dim(t->info.width, level), level_dim(t->info.height, level)};
    }

    GLuint fbo(FboKey key, GpuTexture* color, GpuTexture* depth) {
        if (auto it = fbos_.find(key); it != fbos_.end()) {
            return it->second;
        }
        GLuint f = 0;
        glGenFramebuffers(1, &f);
        glBindFramebuffer(GL_FRAMEBUFFER, f);
        if (color) {
            GLenum target = color->info.cube ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + key.face : GL_TEXTURE_2D;
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, color->tex,
                                   static_cast<GLint>(key.level));
        } else {
            GLenum none = GL_NONE;
            glDrawBuffers(1, &none);
        }
        if (depth) {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, depth->tex, 0);
        }
        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status != GL_FRAMEBUFFER_COMPLETE) {
            std::fprintf(stderr, "[GLES] framebuffer incomplete (0x%x): color %ux%u depth %ux%u\n", status,
                         color ? color->info.width : 0, color ? color->info.height : 0, depth ? depth->info.width : 0,
                         depth ? depth->info.height : 0);
            glDeleteFramebuffers(1, &f);
            f = 0;
        }
        fbos_[key] = f;
        bound_fbo_ = ~0u;
        return f;
    }

    bool bind_targets(RenderTarget color, GpuTexture* depth) {
        current();
        if (!color.texture && !depth) {
            return false;
        }
        FboKey key{color.texture ? color.texture->tex : 0, color.face, color.level, depth ? depth->tex : 0};
        GLuint f = fbo(key, color.texture, depth);
        if (!f) {
            return false;
        }
        if (bound_fbo_ != f) {
            glBindFramebuffer(GL_FRAMEBUFFER, f);
            bound_fbo_ = f;
            bound_color_ = color.texture;
            bound_depth_ = depth;
        }
        return true;
    }

    void set_viewport(GLint x, GLint y, GLsizei w, GLsizei h, float zn, float zf) {
        std::array<GLint, 4> v{x, y, w, h};
        if (v != state_.viewport) {
            glViewport(x, y, w, h);
            state_.viewport = v;
        }
        if (zn != state_.depth_range[0] || zf != state_.depth_range[1]) {
            glDepthRangef(zn, zf);
            state_.depth_range[0] = zn;
            state_.depth_range[1] = zf;
        }
    }

    void set_scissor(GLint x, GLint y, GLsizei w, GLsizei h) {
        std::array<GLint, 4> s{x, y, w, h};
        if (s != state_.scissor) {
            glScissor(x, y, w, h);
            state_.scissor = s;
        }
    }

    // Ring of per-draw data. With a persistent coherent mapping, writing is a
    // memcpy and the CPU only waits on a per-frame fence when it wraps onto
    // data the GPU may still read (glBufferSubData into a buffer in flight
    // made the Adreno driver flush and wait inside every draw: 1 fps).
    struct Ring {
        struct Fence {
            GLsync sync;
            size_t end;
            uint64_t lap;
        };
        GLuint buffer = 0;
        uint8_t* ptr = nullptr;
        size_t size = 0;
        size_t used = 0;
        uint64_t lap = 0;
        std::deque<Fence> fences;

        void init(size_t bytes, PFNGLBUFFERSTORAGEEXTPROC storage) {
            size = bytes;
            glGenBuffers(1, &buffer);
            glBindBuffer(GL_COPY_WRITE_BUFFER, buffer);
            if (storage) {
                const GLbitfield flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT_EXT | GL_MAP_COHERENT_BIT_EXT;
                storage(GL_COPY_WRITE_BUFFER, static_cast<GLsizeiptr>(size), nullptr, flags);
                ptr = static_cast<uint8_t*>(glMapBufferRange(GL_COPY_WRITE_BUFFER, 0, static_cast<GLsizeiptr>(size), flags));
            }
            if (!ptr) {
                glBufferData(GL_COPY_WRITE_BUFFER, static_cast<GLsizeiptr>(size), nullptr, GL_STREAM_DRAW);
            }
        }

        static void wait(GLsync sync) {
            GLenum r = glClientWaitSync(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 2'000'000'000ull);
            if (r == GL_TIMEOUT_EXPIRED || r == GL_WAIT_FAILED) {
                ++g_fence_waits;
                std::fprintf(stderr, "[GLES] stream ring fence wait %s\n", r == GL_TIMEOUT_EXPIRED ? "timed out" : "failed");
                glFinish();  // never overwrite ring data the GPU may still read
            }
        }

        void pop() {
            wait(fences.front().sync);
            glDeleteSync(fences.front().sync);
            fences.pop_front();
        }

        // Before overwriting [.., end) in this lap, every fence closing data
        // of the previous lap below `end` (and the first one past it) must
        // have signalled; fences are queued in submission order.
        void wait_for(size_t end) {
            while (!fences.empty()) {
                const Fence& f = fences.front();
                if (f.lap + 1 < lap || (f.lap + 1 == lap && f.end <= end)) {
                    pop();
                    continue;
                }
                if (f.lap + 1 == lap) {
                    // `end` is only the frame's high-water mark, not the range
                    // it touched: any frame of the previous lap can still be
                    // reading [0, end). Drain them all, not just the first.
                    pop();
                    continue;
                }
                return;
            }
        }

        GLintptr write(const void* data, size_t bytes, size_t align) {
            if (bytes > size) {
                std::fprintf(stderr, "[GLES] %zu bytes exceed a %zu-byte stream ring\n", bytes, size);
                return 0;
            }
            size_t at = (used + align - 1) & ~(align - 1);
            if (at + bytes > size) {
                at = 0;
                ++lap;
                ++g_ring_wraps;
                if (!ptr) {
                    glBindBuffer(GL_COPY_WRITE_BUFFER, buffer);
                    glBufferData(GL_COPY_WRITE_BUFFER, static_cast<GLsizeiptr>(size), nullptr, GL_STREAM_DRAW);
                }
            }
            if (ptr) {
                wait_for(at + bytes);
                std::memcpy(ptr + at, data, bytes);
            } else {
                glBindBuffer(GL_COPY_WRITE_BUFFER, buffer);
                glBufferSubData(GL_COPY_WRITE_BUFFER, static_cast<GLintptr>(at), static_cast<GLsizeiptr>(bytes), data);
            }
            used = at + bytes;
            return static_cast<GLintptr>(at);
        }

        void close_frame() {
            if (!ptr) {
                return;
            }
            fences.push_back({glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0), used, lap});
            while (fences.size() > 8) {
                pop();
            }
        }
    };

    void close_ring_frame() {
        vertex_ring_.close_frame();
        index_ring_.close_frame();
        uniform_ring_.close_frame();
    }

    // Consecutive draws mostly share their uniforms: when the bytes match
    // what is bound already, and that range cannot have been overwritten
    // (the ring has not lapped since), the upload and bind are skipped.
    void uniform(GLuint binding, const void* data, size_t size) {
        BoundUniform& b = bound_uniforms_[binding];
        if (b.lap == uniform_ring_.lap && b.data.size() == size && std::memcmp(b.data.data(), data, size) == 0) {
            return;
        }
        GLintptr at = uniform_ring_.write(data, size, ubo_align_);
        glBindBufferRange(GL_UNIFORM_BUFFER, binding, uniform_ring_.buffer, at, static_cast<GLsizeiptr>(size));
        b.lap = uniform_ring_.lap;
        b.data.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + size);
    }

    GLuint program_for(const ShaderKey& key) {
        if (last_program_valid_ && std::memcmp(&key, &last_program_key_, sizeof key) == 0) {
            return last_program_;
        }
        GLuint found = program_lookup(key);
        last_program_key_ = key;
        last_program_ = found;
        last_program_valid_ = true;
        return found;
    }

    GLuint program_lookup(const ShaderKey& key) {
        ShaderKey k = key;
        for (auto& e : k.elements) {
            e.offset = 0;
        }
        if (auto it = programs_.find(k); it != programs_.end()) {
            return it->second;
        }
        GlslSources src = generate_glsl(k);
        // Falsifier for G-01 (dFdy sign flipped by the Y mirror): if no
        // generated shader uses dsy, that divergence cannot be causing the
        // camera-dependent artefacts in this scene. Cheap and silent otherwise.
        static int dsy_programs = 0;
        if (src.vertex.find("dfdy(") != std::string::npos || src.fragment.find("dfdy(") != std::string::npos) {
            std::fprintf(stderr, "[GLES] dsy shader #%d\n", ++dsy_programs);
        }
        GLuint p = 0;
        if (!src.vertex.empty()) {
            std::string id = driver_ + '\x1f' + std::to_string(kGlesProgramCacheVersion) + '\x1f' + src.vertex +
                             '\x1f' + src.fragment;
            uint64_t h = hash_bytes(id.data(), id.size());
            p = load_cached_program(h);
            if (!p) {
                std::string log;
                p = link(src.vertex, src.fragment, log);
                if (!p) {
                    ++g_shader_failed;
                    std::fprintf(stderr, "[GLES] shader failed: %s\n--- vertex\n%s\n--- fragment\n%s\n", log.c_str(),
                                 src.vertex.c_str(), src.fragment.c_str());
                } else {
                    store_cached_program(h, p);
                }
            }
        }
        programs_[k] = p;
        return p;
    }

    // Linked program binaries on disk (MA_SHADER_CACHE, set by the app to
    // files/shadercache), keyed by driver string + GLSL: the Adreno compiler
    // takes tens of ms per program, which stalled the first frames of every
    // new scene; later runs load them in well under a millisecond.
    std::filesystem::path cache_file(uint64_t h) const {
        return shader_cache_ / std::format("{:016x}.bin", h);
    }

    GLuint load_cached_program(uint64_t h) {
        if (shader_cache_.empty()) {
            return 0;
        }
        FILE* f = std::fopen(cache_file(h).c_str(), "rb");
        if (!f) {
            return 0;
        }
        std::vector<uint8_t> data;
        uint8_t buf[65536];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
            data.insert(data.end(), buf, buf + n);
        }
        std::fclose(f);
        if (data.size() <= 4) {
            return 0;
        }
        GLenum format = 0;
        std::memcpy(&format, data.data(), 4);
        GLuint p = glCreateProgram();
        glProgramBinary(p, format, data.data() + 4, static_cast<GLsizei>(data.size() - 4));
        GLint ok = GL_FALSE;
        glGetProgramiv(p, GL_LINK_STATUS, &ok);
        if (!ok) {
            glDeleteProgram(p);  // stale after a driver update: recompile
            return 0;
        }
        ++cache_hits_;
        return p;
    }

    void store_cached_program(uint64_t h, GLuint p) {
        if (shader_cache_.empty()) {
            return;
        }
        GLint length = 0;
        glGetProgramiv(p, GL_PROGRAM_BINARY_LENGTH, &length);
        if (length <= 0) {
            return;
        }
        std::vector<uint8_t> data(static_cast<size_t>(length) + 4);
        GLenum format = 0;
        glGetProgramBinary(p, length, nullptr, &format, data.data() + 4);
        std::memcpy(data.data(), &format, 4);
        auto tmp = cache_file(h);
        tmp += ".tmp";
        if (FILE* f = std::fopen(tmp.c_str(), "wb")) {
            bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
            ok = std::fclose(f) == 0 && ok;
            std::error_code ec;
            if (ok) {
                std::filesystem::rename(tmp, cache_file(h), ec);
            }
        }
    }

    // Vertex formats live in one VAO per element layout (offsets included);
    // buffers are rebound per draw with glBindVertexBuffer.
    void bind_vertex_layout(const PipelineKey& key) {
        struct LayoutKey {
            std::array<VertexElement, kMaxElements> elements{};
            uint8_t count = 0;
            uint8_t constant_streams = 0;
            uint8_t pad[6] = {};
        } lk{};
        lk.elements = key.shader.elements;
        lk.count = key.shader.element_count;
        for (unsigned s = 0; s < kMaxStreams; ++s) {
            if (key.strides[s] == 0) {
                lk.constant_streams |= static_cast<uint8_t>(1u << s);
            }
        }
        if (last_layout_valid_ && std::memcmp(&lk, last_layout_, sizeof lk) == 0) {
            if (state_.vao != last_vao_) {
                glBindVertexArray(last_vao_);
                state_.vao = last_vao_;
            }
            return;
        }
        uint64_t h = hash_bytes(&lk, sizeof lk);
        GLuint vao = 0;
        if (auto it = vaos_.find(h); it != vaos_.end()) {
            vao = it->second;
        } else {
            glGenVertexArrays(1, &vao);
            glBindVertexArray(vao);
            for (unsigned i = 0; i < lk.count; ++i) {
                const VertexElement& e = lk.elements[i];
                VertexFormat f = vertex_format(e.type);
                glEnableVertexAttribArray(i);
                if (f.integer) {
                    glVertexAttribIFormat(i, f.size, f.type, e.offset);
                } else {
                    glVertexAttribFormat(i, f.size, f.type, f.normalized, e.offset);
                }
                glVertexAttribBinding(i, e.stream);
            }
            for (unsigned s = 0; s < kMaxStreams; ++s) {
                // A zero stride means one value for every vertex (D3D9
                // stream frequency); divisor 1 in a single-instance draw.
                glVertexBindingDivisor(s, (lk.constant_streams >> s) & 1);
            }
            vaos_[h] = vao;
            state_.vao = vao;
        }
        if (state_.vao != vao) {
            glBindVertexArray(vao);
            state_.vao = vao;
        }
        static_assert(sizeof lk <= sizeof last_layout_);
        std::memcpy(last_layout_, &lk, sizeof lk);
        last_vao_ = vao;
        last_layout_valid_ = true;
    }

    GLuint sampler(const SamplerDesc& desc, bool mipmapped) {
        SamplerDesc k = desc;
        if (!mipmapped) {
            k.mip = 0;
            k.max_mip_level = 0;
        }
        if (auto it = samplers_.find(k); it != samplers_.end()) {
            return it->second;
        }
        auto wrap = [&](uint8_t a) -> GLint {
            switch (a) {
            case 2: return GL_MIRRORED_REPEAT;
            case 3: return GL_CLAMP_TO_EDGE;
            case 4: return GL_CLAMP_TO_BORDER;
            case 5: return mirror_once_ ? GL_MIRROR_CLAMP_TO_EDGE_EXT : GL_CLAMP_TO_EDGE;
            default: return GL_REPEAT;
            }
        };
        GLuint s = 0;
        glGenSamplers(1, &s);
        glSamplerParameteri(s, GL_TEXTURE_WRAP_S, wrap(k.address_u));
        glSamplerParameteri(s, GL_TEXTURE_WRAP_T, wrap(k.address_v));
        glSamplerParameteri(s, GL_TEXTURE_WRAP_R, wrap(k.address_w));
        bool lin_min = k.min >= 2;
        GLint min = lin_min ? GL_LINEAR : GL_NEAREST;
        if (k.mip == 1) {
            min = lin_min ? GL_LINEAR_MIPMAP_NEAREST : GL_NEAREST_MIPMAP_NEAREST;
        } else if (k.mip >= 2) {
            min = lin_min ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR;
        }
        glSamplerParameteri(s, GL_TEXTURE_MIN_FILTER, min);
        glSamplerParameteri(s, GL_TEXTURE_MAG_FILTER, k.mag >= 2 ? GL_LINEAR : GL_NEAREST);
        if (anisotropy_ && (k.min == 3 || k.mag == 3)) {
            glSamplerParameterf(s, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::clamp<float>(k.max_anisotropy, 1, 16));
        }
        const float white[4] = {1, 1, 1, 1};
        const float black[4] = {0, 0, 0, 0};
        glSamplerParameterfv(s, GL_TEXTURE_BORDER_COLOR, k.border_white ? white : black);
        glSamplerParameterf(s, GL_TEXTURE_MIN_LOD, static_cast<float>(k.max_mip_level));
        samplers_[k] = s;
        return s;
    }

    GLuint nearest_sampler() {
        SamplerDesc d{};
        d.address_u = d.address_v = d.address_w = 3;
        d.mag = d.min = 1;
        return sampler(d, false);
    }

    GLuint linear_sampler() {
        SamplerDesc d{};
        d.address_u = d.address_v = d.address_w = 3;
        d.mag = d.min = 2;
        return sampler(d, false);
    }

    void bind_unit0(GLuint tex, GLenum target, GLuint smp) {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(target, tex);
        glBindSampler(0, smp);
        state_.textures[0] = tex;
        state_.samplers[0] = smp;
    }

    void apply_blend(const DrawCall& c) {
        const PipelineKey& k = c.key;
        bool blend = k.blend_enable != 0;
        if (!state_.blend_valid || blend != state_.blend) {
            blend ? glEnable(GL_BLEND) : glDisable(GL_BLEND);
            state_.blend = blend;
        }
        if (blend) {
            std::array<GLenum, 6> f{blend_factor(k.src_blend), blend_factor(k.dst_blend),
                                    blend_factor(k.src_blend_alpha), blend_factor(k.dst_blend_alpha),
                                    blend_equation(k.blend_op), blend_equation(k.blend_op_alpha)};
            if (!state_.blend_valid || f != state_.blend_func) {
                glBlendFuncSeparate(f[0], f[1], f[2], f[3]);
                glBlendEquationSeparate(f[4], f[5]);
                state_.blend_func = f;
            }
            if (std::memcmp(state_.blend_color, c.blend_color, sizeof state_.blend_color) != 0) {
                glBlendColor(c.blend_color[0], c.blend_color[1], c.blend_color[2], c.blend_color[3]);
                std::memcpy(state_.blend_color, c.blend_color, sizeof state_.blend_color);
            }
        }
        state_.blend_valid = true;
        if (k.write_mask != state_.write_mask) {
            glColorMask(k.write_mask & 1, (k.write_mask >> 1) & 1, (k.write_mask >> 2) & 1, (k.write_mask >> 3) & 1);
            state_.write_mask = k.write_mask;
        }
    }

    void apply_depth_stencil(const DrawCall& c) {
        DepthStencilDesc d = depth_ ? c.depth_stencil : DepthStencilDesc{};
        uint32_t ref = c.stencil_ref & 0xff;
        if (state_.depth_valid && std::memcmp(&d, &state_.depth, sizeof d) == 0 && ref == state_.stencil_ref) {
            return;
        }
        if (d.depth_test) {
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(compare(d.depth_func));
            glDepthMask(d.depth_write ? GL_TRUE : GL_FALSE);
        } else {
            glDisable(GL_DEPTH_TEST);
            glDepthMask(GL_FALSE);
        }
        if (d.stencil) {
            glEnable(GL_STENCIL_TEST);
            glStencilFuncSeparate(GL_FRONT, compare(d.front.func), static_cast<GLint>(ref), d.read_mask);
            glStencilFuncSeparate(GL_BACK, compare(d.back.func), static_cast<GLint>(ref), d.read_mask);
            glStencilOpSeparate(GL_FRONT, stencil_op(d.front.fail), stencil_op(d.front.depth_fail),
                                stencil_op(d.front.pass));
            glStencilOpSeparate(GL_BACK, stencil_op(d.back.fail), stencil_op(d.back.depth_fail),
                                stencil_op(d.back.pass));
            glStencilMask(d.write_mask);
        } else {
            glDisable(GL_STENCIL_TEST);
        }
        state_.depth = d;
        state_.stencil_ref = ref;
        state_.depth_valid = true;
    }

    void apply_raster(const DrawCall& c) {
        if (!state_.raster_valid || c.cull != state_.cull) {
            if (c.cull == d3d::cull::cw) {
                glEnable(GL_CULL_FACE);
                glCullFace(GL_FRONT);
            } else if (c.cull == d3d::cull::ccw) {
                glEnable(GL_CULL_FACE);
                glCullFace(GL_BACK);
            } else {
                glDisable(GL_CULL_FACE);
            }
            state_.cull = c.cull;
        }
        if (!state_.raster_valid || c.depth_bias != state_.depth_bias || c.slope_bias != state_.slope_bias) {
            if (c.depth_bias != 0 || c.slope_bias != 0) {
                glEnable(GL_POLYGON_OFFSET_FILL);
                glPolygonOffset(c.slope_bias, c.depth_bias);  // d3d9.cpp already scales DEPTHBIAS by 2^24
            } else {
                glDisable(GL_POLYGON_OFFSET_FILL);
            }
            state_.depth_bias = c.depth_bias;
            state_.slope_bias = c.slope_bias;
        }
        state_.raster_valid = true;
    }

    // Follows the Activity's surface: (re)creates the EGL window surface
    // when the generation changes and releases it on detach.
    bool window_surface() {
        uint64_t generation = 0;
        ANativeWindow* window = ma_host_android_acquire_surface(&generation);
        if (generation != surface_generation_ || (window && window_surface_ == EGL_NO_SURFACE && window != window_)) {
            release_window_surface();
            surface_generation_ = generation;
            if (window) {
                window_surface_ = eglCreateWindowSurface(display_, config_, window, nullptr);
                if (window_surface_ == EGL_NO_SURFACE) {
                    std::fprintf(stderr, "[GLES] eglCreateWindowSurface failed (0x%x)\n", eglGetError());
                    // The single release is the one at the end of this function.
                    // Releasing here too double-frees the ANativeWindow (SIGSEGV
                    // in RefBase::decStrong when the surface is detached).
                    surface_generation_ = ~0ull;  // retry on the next frame
                } else {
                    window_ = window;
                    window = nullptr;  // keep the reference while the EGL surface lives
                    eglMakeCurrent(display_, window_surface_, window_surface_, context_);
                    eglSwapInterval(display_, 1);
                    ma_host_android_surface_in_use(generation);
                    std::fprintf(stderr, "[GLES] presenting to %dx%d window (generation %llu)\n",
                                 ANativeWindow_getWidth(window_), ANativeWindow_getHeight(window_),
                                 static_cast<unsigned long long>(generation));
                }
            }
        }
        if (window) {
            ANativeWindow_release(window);
        }
        return window_surface_ != EGL_NO_SURFACE;
    }

    void release_window_surface() {
        if (window_surface_ != EGL_NO_SURFACE) {
            eglMakeCurrent(display_, pbuffer_, pbuffer_, context_);
            eglDestroySurface(display_, window_surface_);
            window_surface_ = EGL_NO_SURFACE;
        }
        if (window_) {
            ANativeWindow_release(window_);
            window_ = nullptr;
        }
        ma_host_android_surface_in_use(0);
    }

    void show(GpuTexture* t) {
        if (!t || !t->tex) {
            return;
        }
        if (!window_surface()) {
            ++hidden_frames_;
            return;
        }
        EGLint sw = 0;
        EGLint sh = 0;
        eglQuerySurface(display_, window_surface_, EGL_WIDTH, &sw);
        eglQuerySurface(display_, window_surface_, EGL_HEIGHT, &sh);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        bound_fbo_ = 0;
        glDisable(GL_SCISSOR_TEST);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_SCISSOR_TEST);
        double scale = std::min(static_cast<double>(sw) / t->info.width, static_cast<double>(sh) / t->info.height);
        GLsizei vw = static_cast<GLsizei>(t->info.width * scale);
        GLsizei vh = static_cast<GLsizei>(t->info.height * scale);
        GLint vx = (sw - vw) / 2;
        GLint vy = (sh - vh) / 2;
        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_STENCIL_TEST);
        glDisable(GL_CULL_FACE);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glUseProgram(quad_program_);
        glBindVertexArray(empty_vao_);
        state_ = State{.program = quad_program_, .vao = empty_vao_};
        set_viewport(vx, vy, vw, vh, 0, 1);
        set_scissor(vx, vy, vw, vh);
        // The window's row 0 is the bottom of the screen; textures hold the
        // image top row first, so screen top (y = +1) samples v = 0.
        // FX-MIRROR: full-screen flip at present (the native layer clears the
        // flags while CMenuManager::m_bMenuActive is set, so menus stay readable).
        glUniform4f(quad_dst_, -1, 1, 1, -1);
        const ScreenFlipUv flip_uv = screen_flip_uv(screen_flip_mirror(), screen_flip_upside_down());
        glUniform4f(quad_src_, flip_uv.u0, flip_uv.v0, flip_uv.u1, flip_uv.v1);
        bind_unit0(t->tex, GL_TEXTURE_2D, linear_sampler());
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        // Render thread (task T5): the game-thread proxy reports the ADPF span
        // at present(); the worker must not report into the game-tid session
        // (session calls are not thread-safe, and the start timestamp is
        // game-thread owned). The game thread stays the hinted thread.
        if (!ma::gfx::render_thread_active()) {
            ma::host::energy::end_frame();  // ADPF actual work: limiter exit -> here (docs/modern/13)
        }
        if (!eglSwapBuffers(display_, window_surface_)) {
            std::fprintf(stderr, "[GLES] eglSwapBuffers failed (0x%x)\n", eglGetError());
            release_window_surface();
            surface_generation_ = ~0ull;
        } else if (!first_shown_) {
            first_shown_ = true;
            std::fprintf(stderr, "[GLES] first image on screen: %ux%u into %dx%d, %llu draws so far\n", t->info.width,
                         t->info.height, sw, sh, static_cast<unsigned long long>(draws_));
        }
    }

    bool read_rgba(RenderTarget src, uint32_t w, uint32_t h) {
        GLuint f = fbo({src.texture->tex, src.face, src.level, 0}, src.texture, nullptr);
        if (!f) {
            return false;
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, f);
        scratch_.resize(static_cast<size_t>(w) * h * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, static_cast<GLsizei>(w), static_cast<GLsizei>(h), GL_RGBA, GL_UNSIGNED_BYTE,
                     scratch_.data());
        glBindFramebuffer(GL_READ_FRAMEBUFFER, bound_fbo_ == ~0u ? 0 : bound_fbo_);
        return true;
    }

    // One line per draw of every capture frame: enough GL-side state to
    // follow multi-pass effects (stencil shadows, post effects) on a device.
    void trace_draw(const DrawCall& c) const {
        const PipelineKey& k = c.key;
        const DepthStencilDesc& d = c.depth_stencil;
        std::fprintf(stderr,
                     "[DRAW] f%llu #%llu prim=%u n=%u idx=%u rt=%ux%u depth=%d vs=%llx ps=%llx stages=%u tex0=%ux%u "
                     "blend=%u %u/%u op%u a:%u/%u op%u mask=%x z=%u/%u/f%u st=%u ref=%u rm=%x wm=%x F(%u,%u,%u,f%u) "
                     "B(%u,%u,%u,f%u) cull=%u bias=%g/%g pre=%u light=%u fog=%u/%u at=%u\n",
                     static_cast<unsigned long long>(frame_ + 1), static_cast<unsigned long long>(draws_), c.primitive,
                     c.indices || c.index_buffer ? c.index_count : c.vertex_count, (c.indices || c.index_buffer) ? 1u : 0u,
                     color_.texture ? color_.texture->info.width : 0, color_.texture ? color_.texture->info.height : 0,
                     depth_ ? 1 : 0, static_cast<unsigned long long>(k.shader.vs_program),
                     static_cast<unsigned long long>(k.shader.ps_program), k.shader.stage_count,
                     c.textures[0] ? c.textures[0]->info.width : 0, c.textures[0] ? c.textures[0]->info.height : 0,
                     k.blend_enable, k.src_blend, k.dst_blend, k.blend_op, k.src_blend_alpha, k.dst_blend_alpha,
                     k.blend_op_alpha, k.write_mask, d.depth_test, d.depth_write, d.depth_func, d.stencil, c.stencil_ref,
                     d.read_mask, d.write_mask, d.front.fail, d.front.depth_fail, d.front.pass, d.front.func, d.back.fail,
                     d.back.depth_fail, d.back.pass, d.back.func, c.cull, c.depth_bias, c.slope_bias,
                     k.shader.pretransformed, k.shader.lighting, k.shader.fog_source, k.shader.fog_mode,
                     k.shader.alpha_func);
    }

    bool should_capture(uint64_t n) const {
        return !options_.capture_dir.empty() &&
               (options_.capture_all || std::ranges::find(options_.capture_frames, n) != options_.capture_frames.end());
    }

    void capture(GpuTexture* t, const std::filesystem::path& path) {
        if (!t) {
            return;
        }
        uint32_t w = t->info.width;
        uint32_t h = t->info.height;
        if (!read_rgba(RenderTarget{t, 0, 0}, w, h)) {
            return;
        }
        for (size_t i = 0; i < scratch_.size(); i += 4) {
            if (t->bgra_storage) {
                std::swap(scratch_[i], scratch_[i + 2]);
            }
            scratch_[i + 3] = 255;
        }
        if (write_png(path, scratch_.data(), w, h)) {
            std::fprintf(stderr, "[CAPTURE] %s\n", path.c_str());
        }
    }

    void report_progress() {
        auto now = std::chrono::steady_clock::now();
        if (last_report_.time_since_epoch().count() == 0) {
            last_report_ = now;
            return;
        }
        if (now - last_report_ >= std::chrono::seconds(10)) {
            double secs = std::chrono::duration<double>(now - last_report_).count();
            std::fprintf(stderr,
                         "[GLES] %.1f fps, %llu frames, %llu movie frames, %zu programs (%llu from cache), %llu hidden\n",
                         static_cast<double>(frame_ + image_frame_ - reported_frames_) / secs,
                         static_cast<unsigned long long>(frame_), static_cast<unsigned long long>(image_frame_),
                         programs_.size(), static_cast<unsigned long long>(cache_hits_),
                         static_cast<unsigned long long>(hidden_frames_));
            std::fprintf(stderr,
                         "[DIAG] f%llu glerrors=%d fence_waits=%d ring_wraps=%d shader_failed=%d probe=%s "
                         "stencil=%u/%u progs=%zu\n",
                         static_cast<unsigned long long>(frame_), g_gl_errors, g_fence_waits, g_ring_wraps,
                         g_shader_failed, glitch_probe_on_ ? "on" : "off", diag_last_incr_, diag_last_decr_,
                         programs_.size());
            reported_frames_ = frame_ + image_frame_;
            last_report_ = now;
        }
    }

    PresentOptions options_;
    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLConfig config_ = nullptr;
    EGLContext context_ = EGL_NO_CONTEXT;
    EGLSurface pbuffer_ = EGL_NO_SURFACE;
    EGLSurface window_surface_ = EGL_NO_SURFACE;
    ANativeWindow* window_ = nullptr;
    uint64_t surface_generation_ = ~0ull;
    std::thread::id owner_;
    bool anisotropy_ = false;
    std::string driver_;
    std::filesystem::path shader_cache_;
    uint64_t cache_hits_ = 0;
    bool mirror_once_ = false;
    PFNGLCLEARTEXIMAGEEXTPROC clear_tex_image_ = nullptr;
    struct BoundUniform {
        uint64_t lap = ~0ull;
        std::vector<uint8_t> data;
    };
    std::array<BoundUniform, 4> bound_uniforms_{};
    ShaderKey last_program_key_{};
    GLuint last_program_ = 0;
    bool last_program_valid_ = false;
    alignas(8) uint8_t last_layout_[256] = {};
    GLuint last_vao_ = 0;
    bool last_layout_valid_ = false;
    Ring vertex_ring_;
    Ring index_ring_;
    Ring uniform_ring_;
    uint32_t ubo_align_ = 256;
    GLuint empty_vao_ = 0;
    GLuint quad_program_ = 0;
    GLint quad_dst_ = -1;
    GLint quad_src_ = -1;
    // Spatial-upscaler programs (linked lazily on first upscale; 0 = failed).
    // One program per filter + FXAA; EASU/RCAS share the quad VS.
    GLuint easu_program_ = 0;
    GLint easu_params_ = -1;
    GLuint rcas_program_ = 0;
    GLint rcas_params_ = -1;
    GLuint sgsr1_program_ = 0;
    GLint sgsr1_viewport_ = -1;
    GLint sgsr1_edge_ = -1;
    GLuint bicubic_program_ = 0;
    GLint bicubic_params_ = -1;
    GLuint fxaa_program_ = 0;
    GLint fxaa_params_ = -1;
    bool upscale_programs_ready_ = false;
    // Scratch target at OUTPUT size for EASU (input) and FXAA (ping-pong).
    GpuTexture* upscale_temp_ = nullptr;
    // SGSR2 temporal programs (linked lazily on first sgsr2 frame; 0 = failed
    // -> the hook falls back to spatial SGSR1) and persistent targets: motion
    // RGBA16F at render size, zero velocity RGBA8 at render size (camera-only
    // vectors; per-object motion fills this later), history bgra8 at display
    // size (pre-HUD, copied back from the backbuffer every temporal frame).
    GLuint sgsr2c_program_ = 0;
    GLint sgsr2c_dst_ = -1;
    GLint sgsr2c_src_ = -1;
    GLint sgsr2c_depth_ = -1;
    GLint sgsr2c_vel_ = -1;
    GLint sgsr2c_clip_ = -1;
    GLint sgsr2c_render_ = -1;
    GLint sgsr2c_rcp_ = -1;
    GLint sgsr2c_fov_ = -1;
    GLuint sgsr2u_program_ = 0;
    GLint sgsr2u_dst_ = -1;
    GLint sgsr2u_src_ = -1;
    GLint sgsr2u_prev_ = -1;
    GLint sgsr2u_motion_ = -1;
    GLint sgsr2u_color_ = -1;
    GLint sgsr2u_render_ = -1;
    GLint sgsr2u_rcp_ = -1;
    GLint sgsr2u_output_ = -1;
    GLint sgsr2u_jitter_ = -1;
    GLint sgsr2u_scale_ = -1;
    GLint sgsr2u_minlerp_ = -1;
    GLint sgsr2u_reset_ = -1;
    bool temporal_ready_ = false;
    GpuTexture* temporal_motion_ = nullptr;
    GpuTexture* temporal_vel_ = nullptr;
    GpuTexture* temporal_hist_ = nullptr;
    GLuint pool_program_ = 0;
    GLuint pool_vao_ = 0;
    RenderTarget color_{};
    GpuTexture* depth_ = nullptr;
    GLuint bound_fbo_ = ~0u;
    GpuTexture* bound_color_ = nullptr;
    GpuTexture* bound_depth_ = nullptr;
    State state_;
    std::map<FboKey, GLuint> fbos_;
    KeyMap<ShaderKey, GLuint> programs_;
    std::unordered_map<uint64_t, GLuint> vaos_;
    KeyMap<SamplerDesc, GLuint> samplers_;
    std::vector<uint8_t> scratch_;
    BufferStats stats_;
    GpuTexture* image_ = nullptr;
    uint64_t frame_ = 0;
    uint64_t image_frame_ = 0;
    uint64_t hidden_frames_ = 0;
    uint64_t draws_ = 0;
    bool first_shown_ = false;
    bool tracing_ = false;
    std::filesystem::path trigger_;
    std::filesystem::path trigger_dir_;
    int trigger_frames_ = 0;
    std::chrono::steady_clock::time_point last_report_{};
    uint64_t reported_frames_ = 0;

    // Runtime self-diagnostic (docs/selfdiag.md). All counters are integers;
    // the only GL work is a 64x36 blit + 9 KB readback every glitch_every_
    // frames, and only anomalies are logged.
    bool glitch_probe_on_ = false;
    uint32_t glitch_every_ = 6;
    int glitch_burst_ = 0;
    GLuint glitch_tex_ = 0;
    GLuint glitch_fbo_ = 0;
    std::array<uint8_t, GlitchProbe::kBytes> glitch_buf_{};
    GlitchProbe glitch_probe_;
    uint64_t glitch_last_reported_ = ~0ull;
    uint64_t glitch_last_capture_ = 0;
    bool glitch_last_black_ = false;
    uint32_t skip_mask_ = 0;
    std::array<FrameDiag, 8> frame_diag_{};
    uint64_t diag_frame_draws_ = 0;
    uint32_t diag_frame_clears_ = 0;
    uint32_t diag_stencil_incr_ = 0;
    uint32_t diag_stencil_decr_ = 0;
    uint32_t diag_sdraws_ = 0;
    uint32_t diag_clear_drop_ = 0;
    uint32_t diag_clear_z0_ = 0;
    uint32_t diag_last_incr_ = 0;
    uint32_t diag_last_decr_ = 0;
};

}

std::unique_ptr<Renderer> Renderer::create_metal(const PresentOptions&) {
    std::fprintf(stderr, "MA_BLOCKER subsystem=renderer detail=\"Metal is not available on Android\"\n");
    std::fflush(stderr);
    std::abort();
}

std::unique_ptr<Renderer> Renderer::create_platform(const PresentOptions& options) {
    // Native Vulkan backend (experimental, docs/modern/02): opt-in only.
    // graphics.renderer (menu, next start) or MA_RENDERER (debug override).
    bool want_vulkan = false;
    if (const char* r = std::getenv("MA_RENDERER"); r && *r) {
        want_vulkan = std::strcmp(r, "vulkan") == 0;
    } else {
        try {
            if (ma::host::mod_schema().find("graphics.renderer")) {
                want_vulkan = ma::host::mod_settings().choice("graphics.renderer") == "vulkan";
            }
        } catch (...) {
        }
    }
    if (want_vulkan) {
        if (auto v = create_vulkan(options)) {
            return v;
        }
        std::fprintf(stderr, "[vulkan] create_vulkan failed, falling back to GLES/ANGLE\n");
    } else {
        // ANGLE renders with the system Vulkan driver; the [CAPS] probe must
        // not load a custom driver package (17 MB, crash marker) for nothing.
        setenv("MA_VK_DRIVER", "system", 1);
    }
    return std::make_unique<GlesRenderer>(options);
}

}

extern "C" float ma_host_android_fps(void) { return ma::gfx::present_fps_cell().load(std::memory_order_relaxed); }

extern "C" const char* ma_host_android_renderer_label(void) {
    return ma::gfx::renderer_label_cell().load(std::memory_order_relaxed);
}
