# 15 — Advanced graphics options & presets (AUDIT + DESIGN)

NN=15. Ponytail ultra applied: several requested features are cut or deferred below with reasons
(MSAA, new motion-blur pass, SSAO, water reflections, dithering toggle).
Honesty labels: MEASURED = V2244 numbers from BRIEF; VERIFIED-IN-CODE = read the cited lines;
INFERRED = GTA:SA PC 1.0 knowledge or standard API layout, needs on-device confirmation.

## 1. Current state (with evidence)

### 1.1 What the game + repo already expose

| Knob | Where | Values today |
|---|---|---|
| Frame limit | `mods/settings.yaml:85-91` (`silentpatch.frame_limit`), game pref `0x00ba6794` (`silentpatch.cpp:1109-1152`) | 30 / 60 / uncapped menu-side; game 14 ms delay removed (`silentpatch.yaml:224`) |
| Visual Quality (game's own) | game pref `0x00a9ae54` (`project2dfx.cpp:117`, `silentpatch.cpp:613` as `kFxQuality`) | Low/Med/High/Very High. VERIFIED effects: grass density (`project2dfx.cpp:1625-1628`: `<2` scales `kGrassFar` down); mirror raster 512 / 1024 / 2048 px (`silentpatch.cpp:810-824`); extra directionals 4 vs 6 (`silentpatch.cpp:3441-3448`) |
| Shadow distance | `mods/settings.yaml:236-244`, 8 mid-hooks scaling the game's `push 40.0` (`manifest/project2dfx.yaml:105-175`) | 1.0–8.0 (step 0.5). CLASSIC default 1 (= vanilla scale) |
| View / draw / detail distance | `mods/settings.yaml:246-274`, hooks on timecycle/camera/LOD (`project2dfx.yaml:257-466`) | view 0–500 m; draw/detail 1.0–1.5 (port cap: no limit adjuster, notes in yaml) |
| Distant lights / pools / searchlights / traffic | `mods/settings.yaml:205-282` | bool/choice; light-pool pass injected after `RenderRoads` (`project2dfx.yaml:97-103`) |
| Stencil shadows | game + SilentPatch: 3×24 KB pads alloc-once (`silentpatch.cpp:844-854`, `silentpatch.yaml:448-463`); shadow-camera entity fix (`silentpatch.yaml:1790-1799`) | always on; no quality knob exists |
| Road (wet) reflections | RefFix: quad depth forced to 1.0 (`silentpatch.cpp:2679-2684`, `silentpatch.yaml:1387-1390`) | always on |
| Vehicle env reflections | RenderWare texture stages through the FF pipeline (`ff.cpp` envmap/bumpenvmap stages `627-628`; `CAMERASPACEREFLECTIONVECTOR` in `d3d9_defs.hpp:234`); sun-direction variant (`silentpatch.directional_from_sun`, `settings.yaml:51-55`) | always on (content-driven) |
| Mirrors (rear-view) | own raster + z-raster, MSAA stripped, size by FX quality (`silentpatch.cpp:810-824`, `silentpatch.yaml:433-435`) | 512×256 / 1024×512 / 2048×1024 |
| Motion blur (trails) | game's own trails effect (backbuffer/raster feedback inside RenderWare). Repo touches only the camera motion-blur alpha field `+0xa4` for cutscene borders (`widescreen.cpp:223-226`) | game menu toggle (INFERRED, verify on device); no host reimplementation |
| Colour look | timecyc-driven ambient/directional/fog per weather (`sp_timecyc_line`, `silentpatch.yaml:384-391`). No PC-1.0 post-process colour pass exists | vanilla only |
| CLASSIC baseline | `GameActivity.java:68-94` (`CLASSIC_DEFAULTS`): all SilentPatch/Project2DFX extras off, `shadow_distance=1`, `view_distance=0`, `draw/detail=1`, `distant_traffic=off`, but `widescreen.aspect_fov/hud=true` (deliberate, documented `GameActivity.java:61-67`: avoids stretched 4:3) | this is the Classic anchor |

### 1.2 What the renderer already supports (VERIFIED-IN-CODE)

- **Anisotropy path exists end-to-end.** Game/host sampler state → `sampler_desc()` clamps `max_anisotropy` 1–16 (`d3d9.cpp:1066`); GLES backend applies `GL_TEXTURE_MAX_ANISOTROPY_EXT` only when min/mag filter is anisotropic (`renderer_gles.cpp:1650-1651`), gated on `GL_EXT_texture_filter_anisotropic` probed at startup (`renderer_gles.cpp:390`); Metal parity clamps 1–16 (`renderer_metal.mm:1368`). Host default state is 1 (`ff.cpp:245`) and caps report 16 (`d3d9.cpp:2771`: offset 108 = `MaxAnisotropy` per D3DCAPS9 layout — INFERRED offset meaning, value 16 VERIFIED). The game has no aniso menu option (INFERRED; SA PC menu exposes none), so the path sits at 1× unless a hook forces it.
- **Trilinear path exists.** Full mipfilter branch (`renderer_gles.cpp:1641-1647`); autogen-mipmap supported (`d3d9.cpp:527-528,1714-1715,2877`). Game menu "Mip Mapping" is on/off only (INFERRED): LINEAR vs POINT selection is the missing knob.
- **MSAA is denied everywhere.** `CheckDeviceMultiSampleType` returns `NotAvailable` for any `ms>0` (`d3d9.cpp:2883-2890`); the EGL window config requests RGBA8888 with no `EGL_SAMPLES` (`renderer_gles.cpp:366-377`); all RTs are single-sample `bgra8`/depth (`formats.hpp:8-16`, `renderer_gles.cpp:478-535`). The game therefore can never enable its own AA (its FSAA menu, if present, is dead — INFERRED, verify on device).
- **Backbuffer-copy dependents (MSAA-hostile).** `GetRenderTargetData`/`GetFrontBufferData` CPU readbacks (`d3d9.cpp:1899-1914`), GPU→GPU `StretchRect` blits (`d3d9.cpp:1924-1935` → `renderer_gles.cpp:889-907`), mirror rasters created with MSAA explicitly stripped (`silentpatch.cpp:812-822`), trails feedback, `present()`-time `show()` blit + glitch-probe blit/readback (`renderer_gles.cpp:1031-1044`, `1812-1861`). Any MSAA scheme must resolve before ALL of these — there is no resolve point today.
- **Post insertion point exists and is trivial.** `show()` (`renderer_gles.cpp:1812-1861`) draws the backbuffer texture fullscreen with a `quad_program_`; FXAA/SMAA/bloom/grade are extra fullscreen passes on the same quad before `eglSwapBuffers`. `capture()`/`read_back` read the pre-`show()` texture, so diagnostics stay unfiltered (good). Metal needs the same 1-hook parity.
- **Device is CPU-bound, GPU has headroom.** MEASURED: 20–25 fps probe-off, game thread ~83% of one core (BRIEF). Fullscreen post at 1280×720 on Adreno 619 is therefore GPU-cheap relative to the bottleneck — but every post pass still costs bandwidth/thermals (shared memory, no desktop assumptions).
- **Dithering is a no-op.** `DITHERENABLE` exists (`d3d9_defs.hpp:91`) but no backend reads it (grep: zero hits in `ff.cpp`/`d3d9.cpp` handling); backbuffer is 32-bit. Nothing to expose.

## 2. Feasibility verdict per requested feature

| Feature | Verdict | Cost on Adreno 619-class TBDR | Changes classic art? | Implementation point |
|---|---|---|---|---|
| FXAA | **viable now** | ~1 fullscreen LUMA pass @720p, negligible vs CPU-bound frame; slight text/HUD soften (HUD split is 04's — FXAA must run before HUD composite or exclude HUD; see §3) | barely (Classic=off) | new `post` pass in `show()` + Metal parity |
| SMAA 1x | **viable now (after FXAA lands)** | ~2–3× FXAA (edge detection + blend); still small @720p | less than FXAA | same hook, second shader |
| MSAA 2x/4x | **not viable — cut** | multiplies tile memory + resolve bandwidth; breaks every copy path in §1.2 (no resolve point; stencil/depth sharing with shadow cameras); game never requests it (denied in caps). Revisit only with a Vulkan backend (02) | no | none — do not implement; keep `CheckDeviceMultiSampleType` denial |
| TAA | **viable only after 06** (motion vectors) + conflicts with game trails (double history → must force trails off when on). History buffer = 1 extra fullscreen texture | yes (ghosting risk on this art) | `post` pass + 06 vectors + jitter (06 owns jitter) |
| Aniso up to 16x | **viable now** | near-zero on TBDR (texture cache; only bandwidth on misses). Verify EXT present on ANGLE (expected: Vulkan anisotropy is core, ANGLE exposes it — INFERRED) | no (pure sharpness) | force `max_anisotropy` in `sampler_desc()` (`d3d9.cpp:1058-1071`) or upgrade filter mode; new `graphics.aniso` key |
| Texture filtering (bilinear/trilinear) | **viable now** | trilinear = +1 mip fetch, noise | no | `graphics.trilinear` forces `mipfilter` LINEAR in `sampler_desc()`; game Mip Mapping toggle untouched |
| Dithering | **cut** — no-op (32-bit, backend ignores the state) | — | — | none |
| Shadow quality / resolution / distance | **distance viable now** (exists); **resolution partially viable** (see below); **quality toggle = cut** (stencil shadows have no quality levels; on/off only) | distance scales vernacular draw counts (CPU! — this device's bottleneck); resolution scales RT fill | distance>1 changes look (more shadows) but matches Project2DFX intent; Classic=1 | distance: existing key. Resolution: hook `CShadowCamera`/raster alloc size — INFERRED hook point, needs trace verification (rt size unknown in code; task brief claims 128×128 — UNVERIFIED, see §5 M3) |
| Reflections / env mapping | **no new work viable** — vehicle envmaps + road reflections + mirrors already on; planar water/building reflections = full scene re-render = doubles CPU-bound cost → **cut** | prohibitive (CPU) | — | `graphics.reflections` = mirror-size override only (§3 T4), else game FX quality |
| Water | **no knob exists** — vanilla water has no reflection/quality tiers; "enhanced water" = new shader pass → **deferred** (needs 02/04 design) | — | — | none now |
| Particles | **viable after investigation** — no verified spawn-scale hook; gating by FX quality unconfirmed | fill-rate only | density changes look (Classic=1.0) | T-INV task: find spawn choke point, add multiplier (new `graphics.cpp`) |
| Vegetation density | **viable now** — choke point VERIFIED (`procedural_draw_distance()`, `project2dfx.cpp:1625-1628`) | grass draws are CPU+fill; scales with detail key already | yes if >1 (Classic=game default) | extend `procedural_draw_distance()` with `graphics.vegetation` multiplier |
| Draw/LOD distance | **exists** (view/draw/detail keys) | CPU-bound cost — the expensive direction on this device | yes if raised | existing keys; presets only |
| Bloom | **viable now (post)** | 1 bright-pass + 2–3 blur mips @720p, cheap on Adreno; threshold it so noon doesn't glow | YES — non-classic (no bloom in 2004) → off up to High, on only in Ultra | `post` pass |
| Colour correction | **viable now (post)** | 1 LUT/grade in the AA shader (fused, ~free) | YES if strong → `subtle` max, Classic=off | fused into final post pass |
| Motion blur (post) | **cut** — game's trails already do this; a second blur pass doubles smear | — | — | none; presets use the game trails toggle |
| Depth of field | **deferred** — needs depth routed into `show()` (it only receives colour) + circle-of-confusion pass; focus logic game-specific | medium (depth sample + gather) | YES | after post chain lands; off in all 619 presets |
| Ambient occlusion | **cut** — no G-buffer/normals; depth-only SSAO looks wrong on flat-shaded RW art and costs depth bandwidth per pixel | — | — | none |
| Dynamic lighting | **no new system** — already game-driven: extra directionals by FX quality (VERIFIED), distant pools/searchlights (existing keys) | pools/searchlights = additive draws (CPU) | pools change night look (Classic=off) | presets map to existing keys + game FX quality; no code |

## 3. Proposed architecture (this codebase)

```
mods/settings.yaml          NEW graphics.* keys (bool/choice/number, same schema as siblings)
        │  (--set args, GameActivity preset tables / agent-12 menu)
        ▼
host/src/native/graphics.cpp   NEW — preset applier + game-pref pokes (visual/FX quality,
        │                      trails, mipmapping addrs incl. 0x00a9ae54 pattern) +
        │                      vegetation/particle multipliers at VERIFIED choke points
        ▼
host/src/gfx/post.{hpp,cpp}    NEW — backend-agnostic post chain (FXAA → SMAA → bloom → grade),
+ post_gl.cpp fragment          one fullscreen pass each, fused grade; unit-testable on Linux (ctest)
        │  (Metal: same chain as .metal functions — parity task)
        ▼
renderer.hpp  ADDITIVE-ONLY: e.g. `set_post_chain(const PostChain&)` — no signature changes
              (coordination: 02/04/05/06 must not rework present/show; post owns only show()'s quad)
renderer_gles.cpp::show()  3-line hook: bb → post FBO → window (1812-1861)
renderer_metal.mm          same 3-line hook (parity, macOS source-of-truth untouched otherwise)
```

Boundaries: render resolution/scale + HUD split = 04 (post runs pre-HUD or 04 composites after — decide in T0);
jitter/vectors/TAA-history = 06; menu/Java = 12 (this doc supplies key names + preset tables);
Vulkan backend = 02 (MSAA/post stays backend-local, no cross-work).

## 4. Ordered implementation tasks

| # | Task | Files (owned) | Deps | Acceptance (Linux ctest / on-device) | Risk / size |
|---|---|---|---|---|---|
| T0 | Post-chain skeleton: `PostChain` struct, no-op passthrough in `show()`, Metal parity, EXT-aniso log line | NEW `host/src/gfx/post.*`; 3-line edits `renderer_gles.cpp:show`, `renderer_metal.mm`, additive `renderer.hpp` | none | ctest: chain unit tests; device: identical pixels (capture before/after), logcat shows aniso EXT y/n | low / S |
| T1 | `graphics.aniso` (1/2/4/8/16) + `graphics.trilinear` forcing in `sampler_desc()` | `host/src/native/graphics.cpp` (NEW), `d3d9.cpp:1058-1071` (clamp-only edit), `settings.yaml` (append) | T0 (settings pattern) | ctest: desc-mapping tests; device: ground-texture sharpness screenshot A/B; fps delta ≤1 | low / S |
| T2 | `graphics.aa_mode` off/fxaa (+smaa): FXAA 3.11 pass in chain (fused grade slot) | NEW post shaders; `settings.yaml`; GameActivity/12 preset rows | T0 | ctest: shader compiles (glslang); device: edge shimmer A/B + fps overlay | med (HUD interplay w/ 04) / M |
| T3 | `graphics.vegetation` 0.5–1.5 multiplier in `procedural_draw_distance()`; `graphics.particles` behind T-INV | `project2dfx.cpp:1625-1642` (additive), NEW `graphics.cpp` | none | device: grass count vs game Quality Low/Very High matrix; fps | low / S (+T-INV spike / S) |
| T4 | `graphics.reflections` = mirror-raster size override (decouple from FX quality); `graphics.shadow_resolution` behind M3 trace | `silentpatch.cpp:810-824` (size-source edit), `settings.yaml` | M3 | device: mirror legibility + fps at 512/1024/2048 | low / S |
| T5 | Bloom (thresholded) + subtle grade in final pass; `graphics.bloom`, `graphics.colour_correction` | post shaders only | T2 | device: night-neon A/B, noon no-glow check, fps | med (art direction) / M |
| T6 | Preset applier: tables §6 → `--set` keys + game-pref pokes (quality/FX/trails/mip addrs) + Classic verification | NEW `graphics.cpp` applier, `settings.yaml` keys, Java rows (owner: 12, values here) | T1–T5, 10 (60fps caveat), 12 (UI) | device: each preset boots, screenshot matches Classic except intended deltas; fps per preset logged | med / M |
| T7 | TAA + DOF plumbing (depth into `show()`), behind 06 vectors; Ultra-gated | post chain + 06 interface | 06, T2 | device: ghosting test (trails forced off), fps | high / L — do last |

Deferred/cut (no tasks): MSAA, post motion blur, SSAO, water+, dithering — see §2.

## 5. Measurements the orchestrator must take (phone only; I never touch adb)

- M1: aniso EXT: `adb logcat -s GLES | grep -i aniso` after T0 (expect `GL_EXT_texture_filter_anisotropic present`), then ground-texture screenshots at aniso 1/4/16 (same stand, noon).
- M2: per-preset fps: FPS overlay readings (3 runs × 60 s, same save/spot/time) for Classic/Battery/Low/Med/High — fills the Device-tuned table and validates Ultra-gating.
- M3: shadow RT size: drop `files/trace_now`, play 2 frames, `grep -o 'rt=[0-9]*x[0-9]*' trace | sort | uniq -c` → confirms/denies the 128×128 claim for `graphics.shadow_resolution`.
- M4: game Display menu: photograph every option row (proves which of FSAA/MipMapping/Trails/Visual Quality/FX Quality/Draw Distance exist → drives the T6 pref-poke address list).
- M5: FXAA/SMAA/bloom A/B: same-scene screenshots + fps for T2/T5 acceptance; trails-on vs TAA-off interplay note for 06.

## 6. Preset tables (concrete values; `game:*` = game pref poke by T6 applier, verify via M4)

Columns: Classic (pixel-faithful) · Battery · Low · Medium · High · Ultra (619: capped; full Ultra pending Fold5 hw) · Performance · Device-tuned (ORCH fills from M2 ONLY).

| Setting | Classic | Battery | Low | Medium | High | Ultra | Perf | Tuned |
|---|---|---|---|---|---|---|---|---|
| `silentpatch.frame_limit` | 30 | 30 | 30 | 30 | 30 | 30¹ | 30¹ | TBD |
| `game:visual_quality` | as-shipped² | Low | Low | Med | High | V.High | Low | TBD |
| `game:fx_quality` | as-shipped² | Low | Low | Med | High | V.High | Low | TBD |
| `project2dfx.shadow_distance` | 1 | 1 | 1 | 2 | 4 | 4 | 1 | TBD |
| `project2dfx.view_distance` | 0 | 0 | 0 | 150 | 300 | 500 | 0 | TBD |
| `project2dfx.draw/detail_distance` | 1 / 1 | 1 / 1 | 1 / 1 | 1.25 / 1.25 | 1.5 / 1.5 | 1.5 / 1.5 | 1 / 1 | TBD |
| `project2dfx.distant_lights/pools/searchlights` | off | off | off | on/off/on | on/on/on | on/on/on | off | TBD |
| `project2dfx.distant_light_size` | 1.0 | 1.0 | 1.0 | 1.0 | 1.0 | 1.25 | 1.0 | TBD |
| `project2dfx.distant_traffic` | off | off | off | lights | vehicles | vehicles | off | TBD |
| `graphics.aa_mode` | off | off | off | fxaa | fxaa | smaa | off | TBD |
| `graphics.aniso` | 1 | 1 | 2 | 4 | 8 | 16 | 2 | TBD |
| `graphics.trilinear` | off³ | off | on | on | on | on | on | TBD |
| `graphics.shadow_resolution` | low | low | low | low | high⁴ | high⁴ | low | TBD |
| `graphics.reflections` (mirror px) | game⁵ | 512 | 512 | 1024 | 1024 | 2048 | 512 | TBD |
| `game:trails` (motion blur) | as-shipped² | off | off | on | on | on | off | TBD |
| `game:mipmapping` | on | on | on | on | on | on | on | — |
| `graphics.vegetation` | 1.0 | 0.5 | 0.75 | 1.0 | 1.25 | 1.5 | 0.5 | TBD |
| `graphics.particles` | 1.0 | 0.5 | 0.75 | 1.0 | 1.0 | 1.25 | 0.5 | TBD |
| `graphics.bloom` | off | off | off | off | off | on | off | TBD |
| `graphics.colour_correction` | off | off | off | off | subtle | subtle | off | TBD |
| `graphics.dof` / `graphics.ao` | off | off | off | off | off | off⁶ | off | — |
| `render_scale` (04 owns) | 1.0 | ≤1.0 | 1.0 | 1.0 | 1.0 | 1.0 | ≤1.0 | TBD |

¹ 60/uncapped only if 10 certifies physics/stability; else 30 everywhere.
² Classic never touches the player's `gta_sa.set`: game prefs stay as-shipped (= vanilla unless the user changed them).
³ `trilinear off` = game's mipfilter passes through untouched (vanilla bilinear-mip behaviour).
⁴ `high` only if M3 confirms a safe raster-scale hook; else `low` everywhere until then.
⁵ Classic keeps mirror size driven by the game's FX quality (vanilla behaviour).
⁶ DOF stays off on the 619 even in Ultra (thermal/CPU headroom); revisit on Fold5 hardware.

Custom = any per-key override from the menu (12); Device-tuned row starts as a copy of Medium and moves ONLY on M2 numbers — never on guesses, never "Snapdragon 8 Gen 2 Optimized".

## 7. Verdict (5 lines)

1. Ship FXAA→SMAA, aniso≤16, trilinear, vegetation/particle multipliers, bloom+subtle grade as one post-chain + one settings module — everything else requested is cut or deferred.
2. MSAA is architecturally incompatible (denied caps, zero resolve points, copy-hungry game) — post-AA only.
3. Classic = CLASSIC_DEFAULTS + all new keys off + game prefs untouched; any preset touching game prefs goes through the T6 applier, not `--set` alone.
4. Shadows/LOD/pools cost CPU on this CPU-bound device — presets scale distance, not pixels, first.
5. No preset is final until M2 numbers exist; Ultra-full and any Fold5 claim stay pending hardware.

---
Skipped: per-game-menu-option binary verification (needs M4 screenshots, orchestrator-owned).
Risk: T2/T5 post passes interact with 04's HUD split and 06's future jitter — T0 must fix pass ordering first.
