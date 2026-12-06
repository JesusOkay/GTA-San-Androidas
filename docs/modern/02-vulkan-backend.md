# 02 — Native Vulkan backend (`renderer_vulkan.cpp`): audit + design

Role: research sub-agent NN=02. Ponytail ultra applied (see verdict §7:
recommendation is to NOT build this yet; the design below is the complete
spec if/when it is justified).
Status labels: MEASURED / VERIFIED-IN-CODE / INFERRED (per BRIEF).
All Adreno capability claims that need the phone are marked UNVERIFIED.

## 1. Current state (evidence)

### 1.1 The interface to implement — VERIFIED-IN-CODE

`host/src/gfx/renderer.hpp:150-181` — `class Renderer`, 19 virtuals.
The Vulkan backend is a drop-in: `create_texture/destroy/upload`,
`create/destroy/update_buffer`, `set_targets`, `clear`, `draw(DrawCall)`,
`draw_light_pools`, `stretch`, `generate_mipmaps`, `read_back`,
`present/present_image`, `frame/image_frame`, plus factory
(`create_metal:154`, `create_platform:157` — comment at `:155-157` already
anticipates a non-Metal platform backend). The unit of work is `DrawCall`
(`:79-110`): a `PipelineKey` + `ShaderKey` (`ff.hpp:133-175`, both
`has_unique_object_representations`, memcmp-hashable), 8 vertex streams,
index source (client pointer OR `GpuBuffer`), up to 8 textures + 8 samplers,
viewport/scissor/depth-stencil/cull/wireframe/bias/stencil-ref/blend-color,
and 4 uniform blocks (VSUB 1664 B, VSCB 4416 B, FSUB, PSCB 3904 B).

Feeders — VERIFIED-IN-CODE: `d3d9.cpp:1073-1120` (`prepare_draw` builds the
key via `build_pipeline_key` + `build_uniforms`), `:1221` (`begin_call`),
`:1308-1472` (all `Draw*` entry points end in `renderer->draw(call)`),
`:1631-1668` (`dev_present` → `renderer->present`). The backend never sees
D3D9 state directly — only baked `DrawCall`s. Consequence: a Vulkan backend
touches exactly two new files and zero existing ones (see §4).

### 1.2 Reference backends — VERIFIED-IN-CODE

Metal (`renderer_metal.mm`, macOS source of truth, ~1473 lines):
- Shader cache: `library()` keyed by `ShaderKey` minus vertex offsets
  (`:1135-1160`); `pipeline()` 1-entry fast path + `unordered_map<PipelineKey>`
  (`:1162-1181`).
- Staging: 8 MB shared chunks (`kChunkSize :39`), big-alloc spillover
  (`:1044-1070`); buffer pool ≤16/chunk-size-class, ≤32 MB (`:44-45, :1007`).
- Frames in flight: 3 (`kFramesInFlight :42`), semaphore + serial/fence
  retirement (`:956-991`); `end_encoder()` on target change (`:436-444, :1117`).
- Render passes: always `Load/Store` both attachments (`:1089-1110`).
- BGRA is native (`BGRA8Unorm :137,306`); BC1-3 are native Metal formats
  (`:131-134`); depth is `Depth32Float_Stencil8` (`:136`).
- Triangle fans are expanded on CPU to indexed triangles (`:652-687`) —
  Metal has no fan primitive. **Vulkan also has no fan** — same expansion
  is mandatory.

GLES (`renderer_gles.cpp`, Android, ~2053 lines + header comment `:1-20`
stating *why GLES first*: runtime GLSL compile in-driver vs shaderc-in-APK,
and D3D immediate state ≈ GL state):
- Same key scheme: `program_for` fast path + `programs_` map, key with
  offsets zeroed (`:1445-1461`); VAOs keyed by layout+strides (`:1561+`).
- Disk program-binary cache (`MA_SHADER_CACHE`, key = driver string + GLSL
  source + `kGlesProgramCacheVersion :283-286, :1464-1559`).
- Stream rings: 3×32 MB vertex/index/uniform, persistent-mapped
  (`EXT_buffer_storage`) or `glBufferSubData` fallback (`:409-419`);
  UBO bind per draw ×up to 4 (`uniform() :1434-1443`,
  `draw() :764-770`); `close_ring_frame()` at present (`:950, :1425`).
- State applied per draw as raw GL calls: `apply_blend/depth_stencil/raster`
  (`:1683-1741`), viewport/scissor clamped to target (`:794-808`).
- Textures: RGBA8 storage + BGRA swizzle hack (`:483, :518-524`); BC1-3
  CPU-decoded (`:570-575` via `bc_decode.cpp`); depth `DEPTH24_STENCIL8`
  (`:495` — note: Metal uses D32FS8, GLES D24S8, a known divergence in
  `docs/gles-vs-metal.md` D-01ff); zero-init via `glClearTexImageEXT`
  (`:495-517`).
- Present: EGL window surface polled per present, `eglSwapInterval(_,1)`
  (vsync 60 Hz vs 30 fps limiter → judder, see `docs/audit3/05-perf.md`).

### 1.3 Shader generators — VERIFIED-IN-CODE

- Fixed function: `ff.cpp:927 generate_msl`, `ff.cpp:1074 generate_glsl`
  (GLSL ES 3.20, `#version 320 es` prelude `:973-991`). UBO layouts already
  use **explicit Vulkan-style bindings**: VSUB=0, VSCB=1, FSUB=2, PSCB=3
  (`ff.cpp:998-1006`); samplers `layout(binding=N)` (`:863-865`).
  Clip-space fixup (y-mirror, z [0,1]→[-1,1]) is baked into generated `main`
  (`:1124-1134`), plus NaN/Inf vertex guard.
- Shader-model programs: `sm.hpp:207-209` — `vertex_function/fragment_function`
  already take `Lang::{msl,glsl}`; `sm_msl.cpp:39` switches on it. So **both
  shader families already emit GLSL** — only SPIR-V compilation is missing.
- Y-flip consequence: keeping the shader-side mirror means the *same* GLSL
  sources compile to SPIR-V unchanged (no `VK_KHR_maintenance1` negative
  viewport needed, no second code path).

### 1.4 What is (not) in the dependency cache — VERIFIED-IN-CODE

`.cache/android-deps/{src,install}` contains only libogg/libvorbis
(BSD-style). No shaderc, no glslang, no SPIRV-Tools, no Vulkan SDK/loader.
`.cache/angle-device/` contains the bundled ANGLE
`libEGL_angle.so + libGLESv2_angle.so`. `host/CMakeLists.txt:131-141`
selects ANGLE or system GLESv3 at configure time. NDK itself ships Vulkan
headers + `libvulkan.so` stubs (platform API, no extra dependency) —
INFERRED from NDK packaging (standard since NDK r15; re-verify at build
time, trivial).

### 1.5 Adreno capabilities — mostly UNVERIFIED (no phone access)

- vivo V2244 = Adreno 619, Android 15/API 35 (BRIEF). INFERRED from public
  driver history: Adreno 619 exposes Vulkan 1.1–1.3 depending on OEM driver;
  `VK_KHR_dynamic_rendering` (core in 1.3) and `VK_EXT_extended_dynamic_state`
  v1 are commonly present on Adreno 6xx; `extended_dynamic_state2/3`,
  `VK_KHR_push_descriptor`, `VK_EXT_descriptor_buffer` availability on *this*
  build is **UNVERIFIED — must come from on-device `vulkaninfo`**
  (exact commands in §5). Do NOT design around descriptor buffers
  (almost certainly absent on 619) or dynamic-state-3 (unlikely on 619).
- gpuinfo.org was queried for Adreno 619 + extended_dynamic_state; the
  search returned only generic extension pages, no device report —
  **no data, treated as UNVERIFIED**, not as absent.
- Vulkan spec facts used (stable, no hardware dependence):
  `VK_EXT_extended_dynamic_state` adds cull/front-face/topology/depth-test-write/
  stencil-ops/depth-bounds as dynamic; `…_state2` adds logic-op/patch-control;
  `…_state3` adds blend-enable/equation/write-mask among others.
  `VK_KHR_push_descriptor` is an extension (not core), widely deployed.

## 2. Feasibility verdict

| Item | Verdict |
|------|---------|
| GLSL ES 3.20 (`ff.cpp`/`sm_msl.cpp` output) → SPIR-V | **Viable now.** glslang accepts ES 3.20 shaders with an ES client; the generators already emit binding-qualified UBOs/samplers, i.e. half the Vulkan porting work is done. Only risk: small fixups (e.g. `gl_FragCoord` OK; `texelFetch`/`textureSize` fine in SPIR-V; sampler-Cube compare modes need checking per generated program — caught by offline compile of the warm set). |
| Runtime compile in APK (shaderc) | **Viable after one dependency.** Google's shaderc builds for Android (Apache-2.0, APK-safe license). Cost: +~1–2 MB .so, tens-of-ms compiles on first encounter — same profile as today's GLES in-driver compile, mitigated by the same disk-cache scheme. Alternative: link glslang + SPIRV-Tools directly (more CMake work, same size class). |
| Offline precompile at build time | **Viable as complement, not replacement.** Pipeline keys are content-driven (hundreds observed: `h1-diag` shows 83 programs warm; gameplay traces show more). Ship precompiled warm set (from a traced playthrough, cf. `MA_SHADER_CACHE` hashes), runtime-compile the tail. Needs trace-collection run — orchestrator-owned. |
| `PipelineKey` → `VkPipeline` + persistent `VkPipelineCache` | **Viable now.** Direct mapping; cache serialized to the existing shader-cache dir, keyed by driver UUID + generator version (mirror `kGlesProgramCacheVersion` pattern). |
| Descriptor strategy | **Viable now with pooled sets; push descriptors optional.** Set 0 = 4 UBOs (bindings 0–3 already fixed in GLSL — keep identical numbers), Set 1 = 8 combined image samplers. Use `UNIFORM_BUFFER_DYNAMIC` ×4 → per-draw descriptor cost ≈ 0 for uniforms; texture set from a per-frame pool. Choose pool-vs-push by probed features at init; never descriptor buffers. |
| `VK_EXT_extended_dynamic_state{1,2,3}` to cut pipeline count | **Viable as optimization tier, not baseline.** Baseline bakes everything into the key (always correct). Tier probes extensions at init and moves state to dynamic (v1: depth/stencil/cull/topology; v3 if ever present: blend). UNVERIFIED on V2244 until §5 measurement. |
| Uniform streaming ring | **Viable now.** Port GLES `Ring` (`:1321-1443`) to host-visible coherent `VkBuffer`, offsets aligned to `minUniformBufferOffsetAlignment` (GLES already does the equivalent `ubo_align_ :417-419`). |
| Texture upload / staging | **Viable now, simpler than GLES.** `VK_FORMAT_B8G8R8A8_UNORM` is native (like Metal, no swizzle hack). BC1-3: Adreno has no BCn sampling (INFERRED, standard for tile GPUs — verify via `vulkaninfo` formats) → keep CPU `decode_bc` path. Depth: prefer `VK_FORMAT_D32_SFLOAT_S8_UINT` (matches Metal; GLES's D24S8 is the known-odd one) — verify support on device, fallback D24S8. Depth upload path never used (`upload` early-outs for depth in GLES `:560`). |
| Render pass / dynamic rendering / barriers | **Viable now.** `VK_KHR_dynamic_rendering` if Vulkan ≥1.3, else a 2-attachment `VkRenderPass` (color+depth, Load/Load/Store/Store — exactly Metal's `:1089-1110`). Tile-friendly: full-target D3D clears → `loadOp=CLEAR`; partial/scissored clears stay as today (GLES clear-rect loop `:683-711` ports 1:1). Single queue + single game thread → barriers only TRANSFER_DST→SHADER_READ on upload + PRESENT transitions; no ownership transfer. |
| Swapchain + present modes | **Viable now.** `VK_KHR_android_surface` + `ANativeWindow` (same window the EGL path polls). FIFO for vsync parity; MAILBOX as A/B option (may reduce judder vs the 30-fps-limiter-vs-60-Hz beat documented in `docs/audit3/05-perf.md`). |
| Frames in flight | **Viable now.** 2 (simpler, less memory) or 3 (match Metal `:42`); fences per frame; rings reset on fence completion. All submit stays on the game thread (BRIEF: no render thread). |
| ANGLE-vs-native: what will Vulkan cost/save? | **INFERRED: small either way while CPU-bound.** BRIEF: game thread ~83% of one core, recompiled guest code 38.6% of it, GL driver 12.7%. Vulkan removes ANGLE's translation layer but ANGLE-on-Vulkan already pays the Vulkan cost underneath; native Vulkan saves only ANGLE's CPU delta minus its own state-tracking. Even halving the 12.7% driver share ≈ ~6% frame-time — invisible against the game-thread bottleneck. Upside is bounded; check B0 A/B first. **This is the core ponytail objection (§7).** |

## 3. Proposed architecture (`renderer_vulkan.cpp`)

New files only (BRIEF forbids touching existing files in audit phase;
implementation phase keeps the same boundary): `host/src/gfx/renderer_vulkan.cpp`
(+ optionally `vulkan_util.{hpp,cpp}` for the pure mapping tables so they are
unit-testable), factory `Renderer::create_vulkan()` next to `create_metal`,
selected by an env/settings flag (`MA_RENDERER=vulkan`, default GLES/ANGLE
fallback if creation returns null).

```
d3d9.cpp (UNCHANGED) ──DrawCall──▶ renderer_vulkan.cpp ──▶ VkQueue (game thread)
ff.cpp generate_glsl ──▶ glslang/shaderc ──▶ SPIR-V ──▶ VkShaderModule ──┐
sm_msl.cpp (Lang::glsl) ──▶ (same path)                                 ├─▶ VkPipeline cache
PipelineKey (+target formats) ──▶ VkGraphicsPipelineCreateInfo ─────────┘
```

- **Init:** `vkCreateInstance` (no layers in release), pick physical device by
  `VK_QUEUE_GRAPHICS_BIT`, query tiers: `dynamicRendering` version,
  `extendedDynamicState{,2,3}`, `pushDescriptor`. Create device + 1 queue,
  `VkPipelineCache` loaded from disk (UUID + version key).
- **Shaders:** reuse `generate_glsl(k)` verbatim (same y-mirror/z-remap —
  zero divergence from the GLES-tested path). Compile key = same scheme as
  GLES (`driver|version|vs|fs` hash). Offline: build-time tool compiles the
  traced warm set with `glslangValidator -G --client vulkan100 --target-env
  vulkan1.0 -S vert/frag` (ES shaders need `--client` handling; validate in
  stage 0). Runtime: shaderc `CompileOptions::SetTargetEnvironment(Vulkan)`.
  `VkShaderModule` cache keyed by `ShaderKey`-minus-offsets (same normalization
  as Metal `:1136-1140` / GLES `:1454-1456`).
- **Pipelines:** key = `PipelineKey` + color/depth `VkFormat` + active
  dynamic-state tier. Blend/compare/stencil/vertex-format tables ported from
  `renderer_gles.cpp:190-245` (`blend_factor/equation/compare/stencil_op/
  primitive/vertex_format`) — these tables are the Linux-testable core (§4,
  stage 0). No-fan rule: reuse Metal's CPU fan expansion
  (`renderer_metal.mm:652-687`) verbatim.
- **Descriptors:** set layout 0 = bindings 0–3 `UNIFORM_BUFFER_DYNAMIC`
  (matches `ff.cpp:998-1006` numbering); layout 1 = bindings 0–7 combined
  image samplers. Per-frame descriptor pool (2–3 frames × worst-case sets);
  if `pushDescriptor` probed: push texture set per draw instead (no pools).
  Sampler objects cached by `SamplerDesc` (+mipmapped flag) exactly like
  GLES `sampler() :1618+`; YCbCr not needed.
- **Uniforms:** one coherent ring (`VkBuffer`, `HOST_VISIBLE|COHERENT`),
  16–32 MB; per draw: 4 dynamic offsets (VSUB/VSCB/FSUB/PSCB), sizes from
  `sizeof(VertexUniforms)` etc. (`renderer.hpp:67-77`, `ff.hpp:189-209`).
- **Vertex input:** `VkVertexInput*` from `ShaderKey.elements + strides`;
  zero stride → `VK_VERTEX_INPUT_RATE_INSTANCE` divisor-1 equivalent is
  **not core** — use `VK_EXT_vertex_input_dynamic_state` if present else
  bake rate into pipeline (stride-0 streams are rare; baking is fine).
  Integer formats → `*_SINT/UINT` to match `glVertexAttribIFormat` GLES path.
  D3DCOLOR BGRA: Vulkan has `VK_FORMAT_B8G8R8A8_UNORM` vertex format —
  cleaner than GLES's `.zyxw` swizzle (`ff.cpp:1122`).
- **Targets/clears:** `set_targets` stores; first draw/clear after a change
  ends current rendering and begins a new one (mirrors Metal `end_encoder`).
  `clear` rect loop ports from GLES `:683-711`; full-cover clears become
  `loadOp=CLEAR` (tile-friendly); depth-clear-z0/stencil-drop diagnostics
  from GLES `:663-669` should be ported (they caught real bugs).
- **Uploads:** staging ring (8 MB chunks à la Metal `:39`) or per-upload
  scratch with fence tracking; barrier `TRANSFER→FRAGMENT_SHADER read`.
  Keep `decode_bc` CPU path; BGRA uploads become direct (no swizzle pass).
  `stretch` → render-pass textured quad (same math as Metal `:760-803`);
  `generate_mipmaps` → `vkCmdBlitImage`; `read_back` → copy to staging +
  fence-wait (same stall profile as Metal `:817-846`, rare path).
- **Present:** `android_surface` from the same `ANativeWindow`, FIFO;
  swapchain sized to backbuffer; `present_image` (video) reuses the same
  blit path. Keep the FPS counter + capture hooks (`PresentOptions`) so
  orchestrator tooling keeps working.

## 4. Ordered implementation tasks (each keeps the game playable)

Flag discipline for every stage: `MA_RENDERER=vulkan` opt-in; any failure in
`create_vulkan` (missing extension, compile error) logs and falls back to
GLES/ANGLE. No stage changes `d3d9.cpp/ff.cpp/sm*.cpp` behavior.

| # | Task (owner: files) | Depends | Acceptance | Risk / size |
|---|---------------------|---------|------------|-------------|
| 0 | **Linux-testable core.** New `host/src/gfx/vk_tables.{hpp,cpp}` (pure, no Vulkan headers at test time): blend/compare/stencil-op/primitive/vertex-format/sampler/address-mode maps + `PipelineKey→create-info` hashing + fan expansion. `ctest` cases mirror GLES tables line-for-line. | none | `ctest -R vk_tables` green on Linux; table-by-table diff vs `renderer_gles.cpp:190-245` reviewed | Tiny, zero risk |
| 1 | **Instance/device/swapchain skeleton.** `renderer_vulkan.cpp` with init, `android_surface`, FIFO swapchain, `set_targets/clear/present` of a solid color; flag-gated factory; fallback path. Test on Linux via lavapipe (dynamic rendering path) + stub surface. | 0, §5 probe data | Linux `vkcube`-equivalent frame via the real class; on phone: solid-color present at 60 Hz, no crash | Medium (first device code) / ~1 wk |
| 2 | **Shader path.** shaderc (or glslang) wired in CMake as optional third-party (Apache-2.0, note in LICENSES); SPIR-V cache keyed like GLES; offline warm-set tool + precompiled blob for the traced set. | 0, warm trace (§5) | All warm-set programs compile offline with zero `report_once` fallbacks; cold runtime compile <100 ms median | Medium (build-system) / ~1 wk |
| 3 | **Draw path v1 (baked state).** Vertex input, UBO ring, texture/sampler sets, baked blend/depth/raster, fan expansion, light pools, stretch/mips/readback. No dynamic-state extensions used. | 1, 2 | Playthrough: pixel-parity vs ANGLE captures on the traced frames (reuse `PresentOptions` capture); `glitch_probe`-style thumb diff ≈ 0 | Large / ~2–3 wk |
| 4 | **Dynamic-state tiers + pipeline cache persistence.** Probe v1/v2(/v3); fold probed state into dynamic; serialize `VkPipelineCache` to shader-cache dir. | 3, §5 ext list | Pipeline count on warm scene within 1.2× of theoretical minimum (shader×vertexformat); cold start faster than stage 3 | Small-medium / ~1 wk |
| 5 | **Present tuning + A/B.** MAILBOX vs FIFO, 2 vs 3 frames in flight, acquire timeout handling, backgrounding/resize (Android surface comes and goes — same hazard the EGL path handles). | 3 | `05-measure.sh`-style runs: p50/p95 vs ANGLE; no judder regression; no leak over 30-min soak | Medium (device-only) / ~1 wk |
| 6 | **Cutover decision.** Default-on only if stage 5 shows ≥10% p95 win or ANGLE-specific glitches; else keep Vulkan as opt-in diagnostic backend. | 5, B0 | TASKS.md verdict row with numbers | — |

Total: ~6–10 weeks device-calibrated work for, per §2, an expected ~single-digit
percent frame-time change. That cost/benefit is the reason for §7.

## 5. Measurements needed from the orchestrator (phone V2244 only)

1. `vulkaninfo --json` (or `vkjson_info` from the SDK, run via adb against a
   debuggable build) — full extension + format list. Minimal grep set if the
   full tool is unavailable: `VK_KHR_push_descriptor`,
   `VK_EXT_extended_dynamic_state`, `..._state2`, `..._state3`,
   `VK_KHR_dynamic_rendering`, Vulkan API version, `D32_SFLOAT_S8_UINT`
   + `BC1/2/3_UNORM_BLOCK` `formatProperties`, `maxPushDescriptors`,
   `minUniformBufferOffsetAlignment`, `minStorageBufferOffsetAlignment`.
   Expected output: the JSON file (or the grep lines) checked into
   `/tmp/opencode/modern/02/`.
2. B0 A/B (already in progress, TASKS.md): native GLES vs bundled ANGLE,
   same scene, 3+3 runs, probe OFF — decides whether driver CPU is even worth
   chasing (§2 last row).
3. Warm-program census: one scripted playthrough with `MA_SHADER_CACHE` set;
   report `programs_.size()` (GLES log line) + count of `.bin` files and total
   bytes — sizes the offline precompile set (stage 2) and the pipeline-count
   denominator (stage 4).
4. Swapchain probe: `adb shell dumpsys SurfaceFlinger` refresh rates for the
   game window (60/90/120 Hz?) — picks FIFO-vs-MAILBOX A/B in stage 5.

## 6. ANGLE-vs-native: what the comparison actually tells us

ANGLE (bundled `libEGL_angle.so/libGLESv2_angle.so`, selected at
`host/CMakeLists.txt:136-137`) already runs this exact command stream on
Vulkan and the user confirms zero glitches on it (BRIEF). So ANGLE is the
ceiling for *correctness* and the floor for *cost*: native Vulkan can only
beat ANGLE by ANGLE's own translation overhead (state validation, key
mismatch between D3D-style usage and ANGLE's pipeline cache, extra copies).
If B0 shows ANGLE ≈ native-GLES-driver fps, ANGLE's overhead is negligible
and native Vulkan has nothing to take. If ANGLE is clearly slower, the delta
is the *maximum prize* for stages 1–5 — size the investment against that
number, not against hope. Either way the GLES-on-ANGLE path stays as the
shipped fallback (it is already built, already glitch-free).

## 7. Verdict (5 lines)

1. A native Vulkan backend is fully specifiable against this codebase —
   `DrawCall` isolation, GLSL-with-bindings generators, and the Metal/GLES
   precedents remove every architectural unknown except on-device caps.
2. Expected gain is small: the bottleneck is game-thread guest code (~83%
   of one core), not the 12.7% GL driver share, and ANGLE already banks the
   Vulkan-underneath correctness win with zero glitches.
3. Cost is large (~6–10 weeks) and device-gated (every interesting decision —
   push descriptors, dynamic-state tiers, present modes — needs V2244 probes).
4. Recommendation: do stages 0–1 only (cheap, Linux-testable, reusable
   tables + skeleton), then STOP until B0 + §5 probes prove a ≥10% prize.
5. Ship GLES-on-ANGLE; keep native Vulkan as a feature-flagged diagnostic
   backend, never as the default, until numbers say otherwise.

---
Skipped: on-device `vulkaninfo`/gpuinfo verification (no adb per BRIEF);
runtime shaderc size/compile-time measurement (needs the dependency + phone).
Risk the user must know: if B0 shows ANGLE overhead is negligible, stages 2–5
have no fps justification — build them only for correctness independence, not speed.
