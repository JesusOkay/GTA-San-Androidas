# NN-12 — Native in-game menus (CMenuManager extension) — audit + design

Ponytail ultra verdict up front: do NOT build nine submenus. The game's real menu
system (`aScreens` data + `CText` + existing input/sound/draw) already does
fonts, colours, sounds, navigation, gamepad and mouse for free; a trainer-style
custom overlay would reimplement all of that and is the wrong starting point.
Smallest complete change: patch the game's own menu data, add ONE new screen
with ONE real toggle backed by the existing `mods/settings.yaml` pipeline, then
grow screen-by-screen. Custom overlay rendering is rejected for M0 (and probably
forever); per-row custom draw is only justified if a row needs a slider the game
cannot draw.

Skipped / not checked: full `MenuManager_Process.cpp` action-handler
decompilation (only the two switch sites are cited, not every case); exact
`CText::Get`/`SaveSettings`/`LoadSettings` function addresses (left as
verify-on-device tasks); Fold5 hardware (none exists — everything is V2244-only).
Risk: `aScreens` surgery writes into game `.data`; a wrong offset corrupts the
whole frontend — every poke must be validated against the struct sizes first.

## 1. Current state (with evidence)

### 1.1 How this repo already hooks the frontend

- Central pattern: `manifest/*.yaml` declares patches; the host implements them
  in `host/src/native/*` and reads values from `mods/settings.yaml` via
  `mod_settings()` (`host/src/mod_settings.cpp:22-53`, schema+values+`--set`
  overrides; schema lib `runtime/settings/include/macandreas/settings.hpp:51-70`,
  `runtime/settings/src/settings.cpp:407-415` for `Values::set`/`serialize`).
- Precedents touching the game's own UI (no custom UI toolkit anywhere):
  - `manifest/widescreen-hud.yaml:414-452` — `CMenuManager::DrawFrontEnd`
    (`0x57C290` per `ROADMAP.md:1462`) and `CMenuManager::ProcessInput` are
    wrapped in a "menu canvas" (host `host/src/native/widescreen_hud.cpp:491-519`
    `menu_with_canvas`); mouse hit-testing fields are remapped
    (`widescreen_hud.cpp:507-509`). Mouse position globals live in the manager
    object at `0x00BA6748` (`widescreen_hud.cpp:42` `kMenuManager`).
  - `manifest/widescreen-hud.yaml:204-209` — `CMenuManager::StretchX`
    (`0x5733E0` per `ROADMAP.md:1418`) is a `func_replace`
    (`widescreen.cpp:383`).
  - `manifest/silentpatch.yaml:836` — `CMenuManager::PrintMap` wrap width.
  - `manifest/native.yaml:135-148` — the trainer (`host/src/native/trainer.cpp`)
    is the repo's only custom-drawn menu: `tr_process` at `0x0053E981`
    (before `CGame::Process`), `tr_draw` at `0x0053EBB1` (after the frame's
    last `CFont::DrawFonts`), drawing with the game's own `CFont`/`CSprite2d`
    (`trainer.cpp:332-464`, font addresses `0x00719380`-`0x0071A700` at
    `trainer.cpp:29-43`, pause via `m_UserPause` `0x00B7CB49` at
    `trainer.cpp:238-249`). It reads keyboard (`input::vk_down`) and gamepad
    (`input::pad_state`, `trainer.cpp:267-315`). This is the fallback pattern
    if a row ever needs what the real menu cannot draw — and the reason to
    avoid it: no menu sounds, no mouse, hand-rolled layout.
- Widescreen Fix's own approach (NOT ported, deliberately): it added its own
  settings rows by hooking menu code (`source/GTASA.FusionFix/Menu.ixx:645`,
  `Options.ixx`, SafetyHook lambdas at `0x0057706B`/`0x0057CEC7`/`0x00748D68`/
  `0x00748D96` — `mods/widescreen/inventory.yaml:6395-6469`) with values owned
  by its `.ini`. Triage decision `replace`: "the launcher owns those settings"
  (`mods/widescreen/triage.yaml:672-675`). Our design follows that decision:
  settings live in `mods/settings.yaml`, never in menu code.
- GXT fallback precedent (no `AMERICAN.GXT` edits anywhere in repo):
  `sp_good_citizen_text` (`host/src/native/silentpatch.cpp:2007-2016`,
  `manifest/silentpatch.yaml:1160-1165`): a `call_redirect` on the
  `CText::Get` call site checks for empty result and substitutes a host
  literal (`guest_literal`). Same mechanism serves custom menu strings.

### 1.2 The game's menu system (public RE sources — PC 1.0 US)

- `CMenuManager` singleton `FrontEndMenuManager` at `0xBA6748` (plugin-sdk
  `plugin_sa/game_sa/CMenuManager.h`; matches repo `widescreen_hud.cpp:42`).
  Size `0x1B78`. Relevant prefs fields with offsets (plugin-sdk header):
  `m_bPrefsFrameLimiter` is at manager+`0xEC`?? — NO: frame limiter pref is a
  separate global the repo already uses: `kPrefsFrameLimiter = 0x00BA6794`
  (`silentpatch.cpp:1109`), i.e. manager+`0x4C` = `m_bPrefsVsync`?? Careful:
  `0xBA6748+0x4C = 0xBA6794` = `m_bPrefsVsync` per plugin-sdk layout; the
  repo treats it as the menu Frame Limiter pref (`silentpatch.cpp:1135`).
  INFERRED: the pref byte at manager+`0x4C` is what the menu's Frame Limiter
  row toggles; name it `kPrefsFrameLimiter` as the repo does, do not trust
  the SDK field name blindly — verify on device (task O2).
- Menu data: `tMenuScreen aScreens[44]` at `0x8CE008`
  (gta-reversed `source/game_sa/Frontend/MenuManager_Internal.h`: "Screens
  data (From 0x8CE008)"). `tMenuScreen` = 8-byte title GXT key + parent
  (`eMenuScreen`) + start entry + 12 `tMenuScreenItem` of 0x12 bytes
  (action `eMenuAction`, 8-byte name GXT key, type `eMenuEntryType`,
  target screen, x/y, align). Total struct `0xE2` (plugin-sdk
  `VALIDATE_SIZE(CMenuScreen, 0xE2)`). Screen indices: `SCREEN_DISPLAY_SETTINGS
  = 4`, `SCREEN_DISPLAY_ADVANCED = 27`, `SCREEN_OPTIONS = 33`,
  `SCREEN_CONTROLLER_SETUP = 36`, `SCREEN_PAUSE_MENU = 41`,
  `SCREEN_INITIAL = 42`, `SCREEN_EMPTY = 43`, `SCREEN_COUNT = 44` (gta-reversed
  enum; plugin-sdk calls 42 `MENUPAGE_QUIT`/`QUIT_GAME_2`, 43 `MENUPAGE_EMPTY`).
- Display Advanced (screen 27) today has 8 rows (LOD, FRM, WIS, FXQ, MIP, AAS,
  RES + back) — **4 spare slots** (12 max). Screens 42/43 are the only ones
  never targeted by vanilla flow (42 is a duplicate quit screen; 43 empty).
- Action processing has exactly two switch sites: `0x57702E` and `0x57CD88`
  (plugin-sdk `CMenuManager.h` `eMenuActions` comment; gta-reversed
  `MenuManager_Process.cpp:179-195` implements `ProcessMenuOptions`). Free
  action ids usable for custom rows without colliding with game logic:
  15, 16, 17, 19, 23, 45 (gaps in both headers' enums).
- Text: `CText TheText` at `0xC1B340` (gta-reversed `Text.h`:
  `StaticRef<CText>(0xC1B340)`; corroborated by fastman92/GTAForums).
  `CText::Get(key)` returns `NULL`/empty for unknown keys (GOODBOY precedent
  relies on this). GXT keys are 8-char (`m_szName[8]`).
- Sounds/fonts/colours/navigation come free with real screens: the game draws
  rows, plays frontend audio, and navigates via keyboard AND joypad
  (`CheckFrontEnd*Input`, `UserInput` in plugin-sdk class listing) AND mouse
  (hover fields remapped by our canvas code). Gamepad path on Android is
  VERIFIED-IN-CODE: `dispatchKeyEvent`/`dispatchGenericMotionEvent` →
  `nativePad` (`GameActivity.java:355-382,391-411`) → `input::set_device_pad`
  → game reads joystick. Keyboard path likewise (`nativeKey`,
  `GameActivity.java:380`).
- Touch gap (VERIFIED-IN-CODE by absence): `GameActivity.java` forwards only
  `SOURCE_MOUSE` motion/buttons/wheel and pad/key events. There is NO
  `dispatchTouchEvent`/`onTouchEvent` override, so on the touch-only V2244
  taps do nothing in ANY menu today. A touch→mouse bridge (touch
  down/move → `nativeMouseMove`+`nativeMouseButton(0)`) is a prerequisite for
  touch menu use, shared by vanilla and new screens alike.
- Persistence today: `CMenuManager::SaveSettings/LoadSettings` read/write
  `gta_sa.set` for VANILLA prefs only. Mod settings load once at startup
  (`main.cpp:365`) and several readers cache them in `static const`
  (`widescreen.cpp:98-99` fov factor; `widescreen_hud.cpp:486-488` fullscreen
  map; `silentpatch.cpp:3105` rotor flag) — i.e. **even a restart-free design
  must first convert these to live reads**. `manifest_runtime.cpp:17-29`
  gates entries on bool settings AT STARTUP ONLY (`--set` / yaml). There is
  NO runtime save path: `Values::serialize()` exists
  (`settings.cpp:407-415`, `key = value` lines) but nothing writes it to
  disk; `GameActivity.java:244-247` passes `--settings <files>/mod-settings.yaml`
  and `CLASSIC_DEFAULTS` (`GameActivity.java:68-94`) as `--set` overrides.
  Android FPS overlay already exists as a Java `TextView` polled from
  `nativeFps()` (`GameActivity.java:146-173`, JNI in
  `host/src/platform/android_jni.cpp:27`).

## 2. Feasibility verdict per requested submenu

| Submenu | Verdict | Why (one line) + prerequisite |
|---|---|---|
| Display (resolution, fullscreen, vsync, confirm/revert) | Viable after P0 | Resolution row exists (`MENUACTION_SCREENRES`, game implements); our mode list already feeds it (`natives.cpp:37-74`); dangerous-change timer is NEW host logic (P0-c). |
| Graphics (LOD/draw distance, FX quality, AA, mipmapping) | Viable, single-owner rule | Game implements DRAWDIST/FXQ/MIP/AAS rows; CONFLICT: `project2dfx.*_distance` mods override the same distances — menu must write the SETTINGS keys, never game globals (P0-b). |
| Upscaling (FSR/XeSS-style) | Not viable | No upscaler in game, host, or ANGLE-on-device; needs new GLES3/Vulkan compute chain — separate NN topic, not a menu row. |
| Frame Generation | Not viable | Fixed-function RenderWare on a single game thread; no motion vectors, no spare GPU budget (V2244 is CPU-bound per BRIEF). |
| CPU & Multithreading | Partially viable | Engine MT is a rewrite (reject); what IS viable: thread affinity/priority + streaming-thread knobs as choices. Rename to "CPU & Threading", no "multithreading engine" promises. |
| Memory & Streaming | Viable now | Precedent: streaming budget already poked 50→512 MB (`native.yaml:121-127`); expose budget + a few pool sizes as `choice` rows. |
| Vulkan Drivers (ANGLE vs native GLES, validation) | Viable, restart-required | Host owns the backend select (`MA_ANDROID_ANGLE_DIR`, `docs/android.md`); menu row = choice written to settings + "restart required" (game cannot re-create device losslessly). |
| Performance & Battery (frame limit, battery saver preset) | Viable now | `silentpatch.frame_limit` 30/60/uncapped already works (`silentpatch.cpp:1128-1170`); battery saver = one-tap preset writing several keys (needs multi-key apply, P0-b). |
| Advanced Diagnostics (FPS counter, frame-time graph, probe toggles) | Viable now | FPS value exists (`ma_host_android_fps`); draw via trainer-pattern CFont overlay OR reuse Java overlay via new JNI setter (M0 picks JNI — zero new game hooks). |

Global constraints: max 12 rows/screen incl. back row (struct limit — split
wide submenus across two screens chained with CHANGEMENU); GXT keys ≤7 chars
+ NUL; confirmation/revert timer must live in host (game has no generic
countdown row); disabled entries = `MENU_ACTION_SKIP` rows + helper-text
explanation (`SetHelperText`/`DisplayHelperText` exist in class API).

## 3. Proposed architecture (adapted to THIS codebase)

New file, one owner: `host/src/native/menu_frontend.cpp` (+ entry in
`host/src/native/natives.hpp:39-53` tables). It owns ALL of: aScreens
patches (via manifest `data_poke`/`byte_patch` entries, applied by the
existing `apply_runtime_manifest`), one `mid_hook` at the option-processing
switch (`0x57CD88` region, same `resume:` style as `native.yaml:57-63`),
one `call_redirect` on a `CText::Get` call site inside menu drawing for the
custom-key fallback (GOODBOY pattern, `silentpatch.cpp:2007-2016`), and the
settings read/write bridge. Nothing else touches `0x8CE008`, `0xBA6748`
menu fields, or the new action ids.

- **Data-driven registry (no new format): `mods/settings.yaml` stays the
  schema.** Each menu row maps 1:1 to a typed key (`bool`→ON/OFF option row,
  `choice`→cycling option row, `number`→game slider row ONLY where the game
  already implements that slider, e.g. brightness; otherwise choice with
  stepped values). `title`/`notes` become the row label + helper text via the
  GXT fallback hook (key → title string), so localisation = translated
  fallback tables per `m_nPrefsLanguage`, English default. No GXT file edits.
- **Persistence: `files/mod-settings.yaml`.** At menu close (`m_bMenuActive`
  1→0, observed from the existing `tr_draw`/idle hook position) the host
  writes `mod_settings().serialize()` to the `--settings` path IFF dirty.
  New tiny saver in `runtime/settings` (`save_values(path, values)`,
  ~15 lines; file owner: settings-lib owner, shared). Game restart replays
  it via the existing load path (`main.cpp:365`). `gta_sa.set` keeps vanilla
  prefs; mod keys never touch it (avoids version-stamp corruption).
- **Apply model per key** (new optional field in `mods/settings.yaml`,
  default `immediate`): `immediate` (live-read natives — requires converting
  the `static const` caches of §1.2 to per-frame reads), `restart` (row shows
  "restart required" helper text; applied next launch), `confirm` (display
  rows: apply + 10 s host-clock countdown drawn as helper text; timeout or
  reject reverts to the previous value and re-applies). Dangerous rows are
  `confirm`; backend select rows are `restart`; everything else `immediate`.
- **Input: zero new game-side code.** Keyboard + gamepad already navigate
  real screens. Touch needs the one shared bridge: `GameActivity`
  `dispatchTouchEvent` → `nativeMouseMove`/`nativeMouseButton`
  (Android owner file only; host mouse path already feeds menu hit-testing
  through the canvas remap). This fixes vanilla menus too, so it is P0, not
  menu-feature work.
- **Rendering: zero custom drawing for M0–M2.** Real screens render with game
  fonts/colours/sounds. First custom-drawn need (frame-time graph) reuses
  the `tr_draw` position pattern from `trainer.cpp:477-485` in the SAME new
  file (never a second hook on `0x0053EBB1` — chain inside one target).

## 4. Ordered tasks (file ownership — no two agents share a file)

- P0-a Touch→mouse bridge. Owner: `android/.../GameActivity.java` (Android
  agent). Map touch down/move/up to existing `nativeMouseMove/Button`.
  Accept: on V2244, taps navigate the vanilla pause menu (orchestrator
  observes). Size S. Risk low.
- P0-b Live settings reads + saver. Owner: `runtime/settings/*`
  (`save_values`) + each native file's own `static const` cache conversion
  (respective file owners; menu agent only touches `menu_frontend.cpp`).
  `manifest_runtime.cpp` bool-gating stays startup-only — document, don't
  change. Accept: `ctest` round-trip save/load; flip `widescreen.hud` twice
  without restart. Size M. Risk medium (per-frame string compare cost —
  cache `std::string` per frame, compare generation counter).
- P0-c Confirm/revert helper. Owner: `menu_frontend.cpp` (menu agent).
  Host-clock countdown + helper-text drawing + revert. Accept: Linux
  `ctest` on timer logic with fake clock. Size S.
- M0 (first milestone) ONE new submenu, ONE real toggle. Owner files:
  `manifest/menu-frontend.yaml` (new) + `host/src/native/menu_frontend.cpp`
  (new) + `mods/settings.yaml` (+1 key `diagnostics.fps_counter`) +
  `host/src/platform/android_jni.cpp` (+1 setter). Steps: (1) `data_poke`
  screen 43 (`0x8CE008+43*0xE2`): title key `MA_DIAG`, 2 rows
  (toggle action 45 + BACK); (2) `data_poke` one spare row of screen 27 →
  CHANGEMENU to 43; (3) `mid_hook` at option switch mapping action 45 to
  `Values::set("diagnostics.fps_counter")` + dirty flag; (4) `call_redirect`
  on menu `CText::Get` site returning title/ON/OFF strings; (5) JNI setter
  read by existing `fpsHandler` loop to show/hide the Java overlay.
  Accept: on V2244 — open Display Advanced → new row → submenu shows
  `FPS COUNTER: OFF` → toggle → overlay appears → close menu →
  `files/mod-settings.yaml` contains `diagnostics.fps_counter = true` →
  relaunch → still ON. Size M. Risk medium (first aScreens write).
- M1 Display submenu (resolution reuse + vsync + confirm timer). Owner:
  same menu files. Accept: change resolution, confirm within 10 s keeps it,
  timeout reverts (orchestrator times it). Size M.
- M2 Graphics submenu (choice rows writing `project2dfx.*` keys;
  single-owner rule enforced in code review). Size M.
- M3 Diagnostics submenu (frame-time graph overlay — first custom draw,
  chained in menu file's own draw target). Size L.
- M4 Battery saver preset (multi-key apply — needs P0-b dirty/write path).
  Size S.
- M5 CPU/threading + Memory/streaming + Vulkan-driver rows (all `restart`
  or `confirm` apply model). Size M. Upscaling/frame-gen stay OUT (see §2).

Dependencies: P0-a..c → M0 → M1..M5 (M1..M5 parallelisable after M0 proves
the pipeline; different screens, same two files — serialize by screen).

## 5. Measurements the orchestrator must take (V2244 only)

1. Confirm `aScreens` base: dump 16 bytes at `0x8CE008` at menu open —
   expect first screen title `FEP_STA` (bytes `46 45 50 5F 53 54 41 00`).
2. Confirm screen 43 unused: watch writes to `0x8CE008+43*0xE2`
   (`--watch` already supports ranges) while navigating every vanilla menu;
   expect zero hits.
3. Confirm pref byte: `--watch 0x00BA6794` while toggling the vanilla Frame
   Limiter row; expect 0/1 flips (names the byte M0's hook must mirror-read).
4. Confirm `CText::Get` address + empty-on-missing behaviour for `GOODBOY`
   (validates fallback-hook design); report exact call-site bytes at
   `0x005320C7`.
5. M0 acceptance run per §4 (toggle → overlay → yaml → relaunch).
6. Touch bridge check: tap coordinates observed in host mouse cursor vs menu
   highlight before/after P0-a.

## 6. Verdict (5 lines)

1. Extend the ORIGINAL frontend by patching its own data (`aScreens`
   `0x8CE008`, 12 rows max, free action ids 15/16/17/19/23/45) — no custom UI.
2. Strings via `CText::Get` fallback hook (GOODBOY precedent), never GXT edits.
3. Settings registry stays `mods/settings.yaml`; add runtime saver to
   `files/mod-settings.yaml` + live reads (kill the `static const` caches).
4. Upscaling and frame generation are not viable on this device/pipeline;
   everything else maps to real rows with immediate/restart/confirm semantics.
5. M0: one submenu (screen 43) + one toggle (`diagnostics.fps_counter` →
   existing Java FPS overlay), testable on V2244 end-to-end.

Sources: plugin-sdk `plugin_sa/game_sa/CMenuManager.h` (+`CText.h`) —
  DK22Pac/plugin-sdk (verify MIT LICENSE at clone);
  gta-reversed `source/game_sa/Frontend/MenuManager_Internal.h`,
  `source/game_sa/Text/Text.h` (`TheText = StaticRef<CText>(0xC1B340)`) —
  gta-reversed/gta-reversed (verify MIT LICENSE at clone);
  in-repo: `host/src/native/trainer.cpp`, `widescreen_hud.cpp:42,491-519`,
  `silentpatch.cpp:1108-1170,2007-2016`, `manifest/native.yaml`,
  `widescreen-hud.yaml:414-452`, `android/.../GameActivity.java:68-94,355-433`,
  `runtime/settings/*`, `ROADMAP.md:1418,1462`.
  Statement labels: repo mechanics VERIFIED-IN-CODE (file:line above);
  game-binary facts (addresses/structs) INFERRED from the two RE sources,
  pending orchestrator measurements O-1..O-4.
