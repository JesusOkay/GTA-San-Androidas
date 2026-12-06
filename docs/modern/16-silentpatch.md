# 16 — SilentPatch audit: upstream coverage, gaps, Android defaults (SP)

- Upstream: https://github.com/CookiePLMonster/SilentPatch, cloned to `/tmp/opencode/modern/SP/SilentPatch` at commit `7497654` ("VC: Improve stinger fix compatibility with MVL"), which matches `mods/silentpatch/triage.yaml` (`commit: "74976544adc…"`) — audit is against the pinned version.
- License: MIT (`SilentPatch/LICENSE`: "The MIT License (MIT)", copyright 2024 Adrian Zdanowicz (Silent)). Recorded; no vendored code, only addresses/notes reused.
- Port state (VERIFIED-IN-CODE): `manifest/silentpatch.yaml` 2193 lines / 299 entries / 164 groups; `host/src/native/silentpatch.cpp` 4133 lines; settings keys `silentpatch.*` in `mods/settings.yaml` (12 keys); `tests/fixes/silentpatch/` holds ~147 per-group fix records.
- Our EXE is Hoodlum-obfuscated 1.0 US: `llvm-objdump` at `0x45CEA0` shows `e9 cb 1e 11 01` (`jmp 0x156ed70`, DRM region) — this is why the port uses `0x0156xxxx` ("DRM-moved") hook addresses; VERIFIED.
- Method: extracted all 488 patch addresses from upstream `Patch_SA_10` plus all namespace bodies, diffed against the 502 addresses in our manifest, and verified every suspicious mismatch byte-for-byte against `out/android-game/exe/gta_sa.exe` with `llvm-objdump`. Result: **no missing applicable fix**. Details below.

## 1. Coverage table (upstream block -> port status)

Status: PRESENT (cite) / N-A (reason) / FLAG (needs user decision, not implemented).
"Equivalent" = different encoding, same bytes/behaviour, verified in exe disassembly.

| # | Upstream fix (SilentPatchSA.cpp / changelog) | Status | Evidence |
|---|---|---|---|
| 1 | 14 ms frame delay removal (`0x53E923`, `0x53E99F`, nop `0x53E9A5`) | PRESENT (equivalent) | `no-frame-delay`: byte `0x53e923`=`eb43909090`, full-opcode patch `0x53e99c`=`8b442410` (covers upstream's `0x53E99F=0x10` in one write), nop `0x53e9a5`; exe bytes verified |
| 2 | Precise frame limiter (`0x748D1F/0x748D9B`, NewFrameRender) | PRESENT (replaced, other owner) | `manifest/native.yaml` `frame-limiter` -> `sp_frame_pacing` in `silentpatch.cpp` ~1110-1215 — NOT TOUCHED (other agent) |
| 3 | Timers stall >1000 fps (four `_ftol` calls) | PRESENT | `timers-fraction`: call_redirect `0x561c32,0x561902,0x56191a,0x46a036` -> `sp_timer_ftol` |
| 4 | Mouse lock on menu exit; cursor clip; DI non-exclusive (`0x576CCC/BA/8A`, `0x7469A0`) | N-A (host owns input) | `host/src/win32/dinput8.cpp` + `host/src/input/` implement DI; window/cursor owned by host |
| 5 | DirectPlay removal (`0x74754A/4B`) | N-A (Windows-only) | host never loads DirectPlay (triage drop, verified: no reference in `host/src`) |
| 6 | User-files path SHGetFolderPath (`0x744FB0`) | N-A (host owns paths) | VFS user-dir overlay (`host/src/win32/paths.cpp`, `process().user_dir`); `--skip-intro` in `host/src/main.cpp:217` |
| 7 | Multi-instance freeze (IsAlreadyRunning `0x74872D`) | N-A (host owns process) | single game thread, no Win32 mutex path |
| 8 | Mirrors crash (`0x727203` je target) | PRESENT | `mirrors-crash` byte_patch `0x7271cb`=`85c0743483c404`, notes cite exact reroute |
| 9 | Mirrors depth + MSAA/quality (`MirrorsDepthFix`, `MSAAFixes` menu) | PRESENT / N-A split | `mirror-buffers` (own z-raster, 2048x1024@VHQ via `sp_create_mirror_buffers`); MSAA *option list* N-A (AA chosen in Metal/host layer) |
| 10 | Car-explosion multimonitor crash (`CColData` init) | PRESENT | `collision-data-init`: `sp_coldata_malloc_init` + `sp_coldata_new_init` |
| 11 | Dual-monitor advanced-display crash (`0x745A81/0x745B1E` count store/retrieve, `0x745B71-0x745BFC` width/height/AR/VRAM skips, fake VRAM `0x7455E0`) | N-A (host owns video modes) | native mode list (`manifest/native.yaml` `display-mode`); single Android display; null-string crash net kept as `resolution-string-fallback` (`sp_ascii_to_gxt_null_check` @ `0x57a071`) |
| 12 | 32 MB VRAM crash (1.01 mirror fix) | PRESENT (safety net) | same `resolution-string-fallback` group |
| 13 | Escalators crash (`CEscalators::Update`, `SwitchOff` queue) | PRESENT | `escalators-crash`: `sp_escalators_update`, `sp_escalator_switch_off` |
| 14 | Vending crash (`TryToFreeUpTempObjects` aggressive) | PRESENT | `temp-objects-vending` (`0x5a1840` func_replace) |
| 15 | Streaming deadlock (`CdStreamSync`/`CdStreamThread` under one lock) | PRESENT | `cdstream-race`: `sp_cdstream_sync` (`0x156cd9d`), `sp_cdstream_thread_done` (`0x406669`) |
| 16 | Unnamed CdStream semaphore (`0x406945` push 0 + nops) | N-A (no effect in port) | host `CreateSemaphoreA` (`host/src/win32/sync.cpp:208`) uses `insert_named`; NULL-name safe but init runs once, no collision surface — dead patch, skipped per ponytail |
| 17 | Photo memory leak (surface unlock/release both paths) | PRESENT | `photo-memory-leak`: `sp_grab_screen_release_surface` @ `0x7453ce/d6` |
| 18 | Replay mash crash near gangs; cutscene-after-replay (clothes); replay body-type (fat/muscular) | PRESENT | `replay-player-crashes` (`0x45f060`, `0x156ee68` = Hoodlum/DRM path, matches our EXE); `player-ped-data-assignment` (Wesser `operator=` fix @ `0x1561d4d`) |
| 19 | Skimmer spawn Win11 24H2 (stale `vehicles.ide` stack values) | PRESENT | `vehicles-ide-defaults` (`sp_vehicles_ide_defaults` @ `0x5b6fc7`) |
| 20 | Heap corruption (`0x5C25D3` call skip) | PRESENT | `heap-corruption` nop |
| 21 | Gang-territory/taxi corruption far off-map (`GetCurrentZoneLockedOrUnlocked` bounds) | PRESENT | `zones-bounds` (`sp_zone_locked_or_unlocked` @ `0x572130`) |
| 22 | Recruiting broken after replay (Wesser) | PRESENT | `player-ped-data-assignment` (same as #18) |
| 23 | 1.01 radio-station leak | N-A (1.01-only) | we are 1.0 US |
| 24 | Desktop refresh rate default | N-A (host owns display) | host vsync/present owns rate |
| 25 | Script fixes: gym, basketball, Sweet's Girl, Mountain Cloud Boys, cones, Air Raid, birds, Supply Lines/Beefy Baron, stunt bonus | PRESENT | `script-fixes` (`sp_start_mission_script_fixes`, `sp_scripts_load_basketball_fix`) + `gym-glitch`; stunt bonus integer-height compare inside same group (verified in record `script-fixes.md`) |
| 26 | Mouse Y sensitivity = X (five sites) | PRESENT (equivalent) | `mouse-y-sensitivity`: `0x50f046/0x50fb26/0x510c26/0x511e08/0x52228c` = upstream `0x50EB70+0x4D6` etc. resolved to absolute addrs, verified |
| 27 | Mouse Y lock during fade-ins | PRESENT | `mouse-y-fade-lock` |
| 28 | Coronas: Z-test, sun-PS2 match, AMD/Intel lens flare, flare scaling, rotation | PRESENT | `corona-ztest`, `lens-flare` (5 entries incl. `0x70f454`=`c7055ca1c60000000000`, `0x6fb5ff`=`eb21`, `0x6fb621`=`c3e8f9180100ebdc` — exe verified), `corona-flare-scaling`, `corona-rotation` |
| 29 | Streaming memory bug (ped anims, high RAM) | PRESENT | `streaming-memory-bug` |
| 30 | Cheat melee ammo 0 / katana order (6 sites) | PRESENT (equivalent) | `melee-cheat-ammo`: `0x439f1f`=`536a01` (swap push order; covers upstream `0x439F1F`+`0x439F20` 3 bytes, exe verified) |
| 31 | Cheat melee replaced by pickup on walk-over | PRESENT (INFERRED, same root) | `melee-cheat-ammo` (ammo>=1, replace logic keys on 0-ammo) + `scm-weapon-ammo` (`sp_give_weapon_min_ammo`: GIVE_WEAPON 0 ammo -> 1) |
| 32 | Car panels swing after explosion (FuckCarCompletely misc parts) | PRESENT | `fuck-car-completely-panels` + `automobile-fix` (epilogue reimpl, `0x6a34c9`=`eb5e` skips rotation-zero loop, exe verified) |
| 33 | Bindable Num5 | PRESENT | `bindable-num5` |
| 34 | Impound: random cars kept, wrong types, busted recovery | PRESENT | `impound-deleted-vehicles`, `impound-vehicle-types`, `impound-garages`, `impound-after-busted` |
| 35 | Muzzle flash last bullet (`0x61ECDC`+`0x61ECE2`) | PRESENT (equivalent) | `muzzle-flash-last-bullet` 9 bytes `909090909084c07414`: nopx5/test/je, same target as upstream nopx6/test/je — exe bytes verified |
| 36 | Muzzle flash looks better (Z-write, gun-flash alpha) | PRESENT | `weapon-rendering`: `sp_render_weapon_peds_for_pc` (Z writes off, lit/unlit, states restored) |
| 37 | Timecyc illumination default 1.0 + rainy-countryside fix | PRESENT | `timecyc-missing-data` + `timecyc-float-multiplier` |
| 38 | Script sprites bilinear | PRESENT | `script-sprites-linear` |
| 39 | Cargen counter (`movsx`/`jz`) | PRESENT | `cargen-counter` |
| 40 | Randomizer ped paths / prostitutes (`rand31` 5 sites) | PRESENT | `random-31bit` (`sp_rand31`); script rand 16-bit separate: `script-rand16`/`random-31bit` both present |
| 41 | Help box + Mission Passed together | PRESENT | `help-box-with-big-message` |
| 42 | Mirror reflection with AA; VHQ mirror quality | PRESENT | `mirror-buffers` (no MSAA on mirror raster by design; sizes per VFX quality cover the quality bump) |
| 43 | AA option list (2x..16x) | N-A (host owns AA) | AA chosen in Metal/host layer |
| 44 | Car-vs-car damage both sides | PRESENT | `car-collision-damage` |
| 45 | Stencil shadows: 24 KB pads once/frame (`0x711DD5` hook, nop, `{EB 2C}` skip, free-ret) | PRESENT (equivalent) | `stencil-shadow-pads`: mid_hook allocates 3 pads once and resumes `0x711e08` (= upstream `0x711DDA+0x2C` target); nop + `0x711e5f`=`5f5dc39090` verified |
| 46 | AI accuracy after car exit | PRESENT | `ai-accuracy` |
| 47 | Alt+F4 (`0x748xxx` WndProc) | N-A (no WM on Android; not a Mac shortcut) | host owns windows |
| 48 | FILE_FLAG_NO_BUFFERING (`0x406BC6` ja->jmp) | N-A (host ignores flags) | `host/src/win32/files.cpp:create_file` honours only OVERLAPPED; verified |
| 49 | Metric/imperial constants | PRESENT | `metric-imperial-constants` (`sp_meters_to_feet` 3.280839895f, exe-adjacent) |
| 50 | Dancing timings (audio-utils QPC) | PRESENT (equivalent) | `audio-utility-timers`: `sp_audio_utility_time_ms` func_replace @ `0x4D9E80` (same site as upstream hook) uses host monotonic clock, needs no freq/start hooks |
| 51 | Interior cargens area code | PRESENT | `cargen-interior-area` |
| 52 | Garage bombs (bikes keep, cars count) | PRESENT | `stored-car-bombs` |
| 53 | RC-vehicle streaming | PRESENT | `rc-streaming` |
| 54 | Recruit triangle (GANG2) | PRESENT | `recruit-triangle` |
| 55 | Bicycle fire -> driver | PRESENT | `bicycle-fire` |
| 56 | Keyboard input latency (`0x541DEB` hook + nops `0x541E2B/3C`) | FLAG — triage says replace, auditor disagrees softly (see §3) | bytes verified in exe (`call 0x52dd90`, buffers `0xb72f20/0xb73190/0xb72cb0`, `ecx=0x9c`); NOT implemented |
| 57 | Corona rotation on PC | PRESENT | `corona-rotation` |
| 58 | Fire/pickup static + stored shadows | PRESENT | `static-shadow-alpha`, `stored-shadow-alpha` (`sp_render_shadows_alpha_always`) |
| 59 | Parachute anims (skinned pipeline skip) | PRESENT | `skinned-building-pipeline` (parachute keeps skin pipeline) |
| 60 | Keep weapons wasted/busted + resprays/bombs/timers/stats/help/mad-driver/penalties on New Game; IPL reload | PRESENT | `new-game-resets`: native resets bools/ints/timer/penalties BEFORE original `ReInitGameObjectVariables`, reloads pickups/cargens/stuntjumps after — order matches upstream; keep-weapons/stop-Carl covered by the called original (no upstream 1.0-US hunk located) |
| 61 | Bikes without engines spawning | PRESENT (INFERRED) | `vehicle-model-info-init` (upstream "Properly initialize all CVehicleModelInfo fields"; uninitialised fields = engineless spawns) |
| 62 | extra6 with rule 4 (any) | PRESENT | `extra6-any-rule` |
| 63 | In-car mouse look L/R/behind | PRESENT | `follow-car-mouse-cam` (checks `0xb6ec2e` mouse-steer + look-dir 3; equivalent to upstream flag, verified) |
| 64 | Steam/RGL aspect, steer-with-mouse default | N-A | we are 1.0 US |
| 65 | Quad wind + handlebar; radio-change anim (+Kart skip, boat partial) | PRESENT | `quadbike-wind`, `quadbike-handlebar`, `radio-change-anim` |
| 66 | Pickups/cargens/stuntjumps re-init on New Game | PRESENT | part of `new-game-resets` (see #60) |
| 67 | Sniper crosshair + gang photo | PRESENT | `camera-crosshair` |
| 68 | Biker cops drive-by abort on wanted loss | PRESENT | `biker-cop-drive-by` (`0x1561366`, DRM-moved pattern equivalent) |
| 69 | Biker cop PEDTYPE_COP -> lapdm1 | PRESENT | `lapdm1-biker-cop` (mid_hook `0x464f68` case-checks; upstream jump-table patch equivalent, exe verified) |
| 70 | Racing checkpoints colour | PRESENT | `racing-checkpoints` |
| 71 | Traffic light randomness (1/25000) | PRESENT | `vehicle-lights-randomness` |
| 72 | Explode twice (driver exit) | PRESENT | `explode-twice` |
| 73 | Black shooting stars | PRESENT | `shooting-stars` |
| 74 | Exploding wheels visuals + rear-right detach | PRESENT | `exploding-car-wheels` |
| 75 | Plane spawn sectors | PRESENT | `plane-spawn-sectors` |
| 76 | Jetpack keyboard hover (Q+E) | PRESENT | `jetpack-keyboard-hover` (setting, default true) |
| 77 | Riot exemption for player group | PRESENT | `riot-player-group` (mid_hook `0x6cd545` -> resume `0x6cd7f4`; upstream DontSkip/Skip addrs, exe verified) |
| 78 | Enter-car IsAlive (kill/revive driver) | PRESENT | `enter-car-isalive` |
| 79 | Credits scaling (fixed 448 height) | PRESENT | `credits-scaling` (6 entries) |
| 80 | Mission-title duration at high res + sliding thresholds | PRESENT | `sliding-text-thresholds`, `sliding-mission-title`, `sliding-odd-job-text` |
| 81 | Heat-haze rescale, ripple frequency | PRESENT | `post-effects-scaling` (incl. `0x745c7d` nop + `sp_video_mode_post_fx`) |
| 82 | Crosshairs: heat-seeking/coop scale + triangle sizes | PRESENT | `crosshair-scaling`: 6 call_redirects (`sp_crosshair_sprite_scale`) + 13 operand_slots (`sp_crosshair_triangle`, per-render scaling — strictly more dynamic than upstream's CalcScreenCoors-recache at `0x74318D`, same effect) |
| 83 | Map cursor/limits scaling | PRESENT | `map-cursor-scaling`, `map-screen-seams` (6 float-imm patches `…bf` = -0.5f, exe verified) |
| 84 | Text padding scaling | PRESENT | `text-padding-scaling` |
| 85 | Nitrous reverse recharge (Wesser) | PRESENT | `nitrous-reverse` |
| 86 | Hydra thrusters (uninit RwMatrix, B1ack_Wh1te) | PRESENT | `jet-thrusters` |
| 87 | Hunter door render flag | PRESENT | `hunter-door` |
| 88 | Bike front-jump Z (B1ack_Wh1te) | PRESENT | `bike-front-jump` (`0x64ffad` fsub) |
| 89 | Van rear doors + Rhino extra wheels + towtruck/tractor hooks | PRESENT | `van-rear-doors`, `automobile-fix` (Rhino wheels reset/hidden in epilogue reimpl) |
| 90 | Cop one-handed guns -> dealers/criminals (iFarbod) | PRESENT | `cop-one-handed-guns` |
| 91 | End-of-the-Line roadblock clones | PRESENT | `roadblock-clones` |
| 92 | Decoy roadblock law-enforcement order | PRESENT | `roadblock-law-order` |
| 93 | Gang tags savegame count | PRESENT | `gang-tags-savegame` |
| 94 | CREATE_BIRDS fild->fld | PRESENT | `create-birds` |
| 95 | 2P blips; gang-war friendly blips | PRESENT | `two-player-blips`, `gang-war-blips` |
| 96 | Speech: weather conv, fleeing criminals, voice names/typos (WMYSGRD/BMYPIMP/VBFYST2/Maccer/S*FYST), turf cheers on CJ, solicit mood, LSV taunt, ATTACK_PLAYER, CRASH_GENERIC, PAIN_SPRAYED, CHASED 1-star, SHOOT on KBM, SURROUNDED/COVER, WHERE_YOU_FROM reply, DRUGGED_IGNORE, GOOD_CITIZEN + GOODBOY text | PRESENT (all 17) | `speech-weather`, `speech-criminals-fleeing`, `speech-voice-names`, `speech-lookup-tables`, `turf-takeover-cheers`, `solicit-mood`, `gang-taunt-lsv`, `gang-attack-player`, `crash-generic-fallback`, `pain-sprayed`, `arrest-chased-reply`, `shoot-lines-mouse`, `cop-surrounded-lines` (4 sites -> `sp_peds_group_for_cops`), `where-you-from-reply`, `drugged-ignore`, `good-citizen` (both halves: fleeing-check native + text fallback @ `0x5320c7`) |
| 97 | Shadow/lights on X-rotated objects (CastShadowEntityXY Up) | PRESENT | `shadow-rotated-objects` |
| 98 | Radio-name line wrap (script draws) | PRESENT | `radio-name-wrap` |
| 99 | Securicar fragility revert | PRESENT | `securicar-damage` |
| 100 | Fort Carson Beagle (binary IPL intercept) | PRESENT | `fort-carson-beagle` |
| 101 | stats.html GANGS/CRIMES swap | PRESENT | `stats-html-sections` |
| 102 | Trains in garages | PRESENT | `trains-in-garages` |
| 103 | Detached parts keep colour + double-sided | PRESENT | `detached-part-colours` (editable materials + CULLMODE NONE around render, verified in native) |
| 104 | Vehicle extra animations (Phoenix/Sweeper/Newsvan/boats/flaps) + engine-off stillness | PRESENT | `extra-vehicle-animations`, `engine-components-off`, `firela-ladder`, `artict3-double-trailer`, `tug-tow-bar`, `hierarchy-typos` |
| 105 | kg stats float format (2 sites) | PRESENT | `kg-stats` (one shared `%.0fkg` data_poke used by both pages) |
| 106 | 16:9 selectable; default res; resolution dialogs | N-A | host owns modes (`manifest/native.yaml` display-mode) |
| 107 | Wet road reflections | PRESENT | `road-reflections` |
| 108 | Weapons through windows; weapon-lit objects; lights on vehicles/peds; dark-vehicle branches; extra D3DLIGHT removal; 6 directionals Med+; moon phases; muzzle state; windows-inside; car-light darkness | PRESENT | `weapon-rendering`, `light-materials`, `lights-on-vehicles`, `lit-flying-components`, `dark-vehicle-check`+branches, `vehicle-extra-light` (6 entries), `extra-directionals`, `moon-phases` |
| 109 | Blown-up car colour/shine; dirty->clean; number plates (unique/custom/bikes/filter); plate filtering | PRESENT | `blown-up-cars`, `dirty-cars`, `number-plates`, `plate-filtering` (`0x6fdf44`=`c6465002`, exe verified), `weapon-icon-filtering` (`0x58d7d9`=`6a04`, exe verified), `weapon-icon-zwrite` |
| 110 | Timecyc float multiplier | PRESENT | `timecyc-float-multiplier` |
| 111 | User Tracks MP3/QuickTime; FLAC/WAVE/ID3 | N-A (host owns audio) | `host/src/audio/` is the audio layer; FLAC dropped per ROADMAP §0 |
| 112 | Police scanner Temple/Queens | PRESENT | `police-scanner-names` (WESTP + `????` superset of upstream) |
| 113 | Impound recovery + busted store | PRESENT | #34 |
| 114 | Streamed entity lists (15000) | PRESENT (superset) | `streamed-entity-lists`; upstream EXPAND_ALPHA_ENTITY_LISTS block is compiled OUT by default upstream — ours always expands |
| 115 | Mouse-steer airborne car/bike | PRESENT | `mouse-airborne-car` (`0x6b4ebf/0x6ce826`=`a002ccc100`, exe verified) |
| 116 | Towtruck hitch; plane doors/props; misc parts (Rumpo/Bandito) | PRESENT | `automobile-fix`, `plane-fix` |
| 117 | Weapon+jetpack shadows | PRESENT | `weapon-rendering` (`render_ped_weapon` shadow path + jetpack task render, native lines ~2999-3116) |
| 118 | Crosshair/weapon-icon on jetpack (ZWRITE nops) | PRESENT | `weapon-icon-zwrite`, `camera-crosshair` |
| 119 | Rotors (heli/plane alpha + static-rotor renderers) | PRESENT | `rotors` (10 entries; boat alpha lists commented out upstream — correctly absent) |
| 120 | Double rear wheels | PRESENT | `double-rwheels` (`0x4c9290`=`81e2fcfffdff` mask, exe-consistent; trailer hooks) |
| 121 | Quad stunt bonus | PRESENT | inside `script-fixes` (integer height compare) |
| 122 | Desktop-res default; 4 GB IMG; censorship removal; save compat; monitor dialog | N-A | host owns modes/files; US 1.0 unaffected by censorship; no Steam compat needed |
| 123 | EAX/NVIDIA splash skip | N-A | `sa-host --skip-intro` replaces it |
| 124 | Small Steam texts (default -1 = off) | N-A (default off; replaced) | `widescreen.subtitles_scale` (default 1.0) owns text size; nothing to match |
| 125 | ColouredZoneNames (0), DirectionalFromSun (0), TrueInvincibility (0), MinimalHUD (0), Sliding texts (0), Units (locale) | PRESENT as settings | defaults match INI; see §5 for Android overrides |
| 126 | SunSizeHack (1), RotorFix (on), script fixes (1), jetpack hover (on) | PRESENT | settings default true; Android forces off — see §5 |
| 127 | LSRPMode servers | N-A | multiplayer; port never runs SA-MP |
| 128 | Lightbeam push/pop states + exceptions | PRESENT | `lightbeam` (15 mid_hooks covering upstream push/pop sites; exceptions via settings/notes) |
| 129 | Upstream commented-out hunks (strafe check, boat alpha, TEMP 0x733B05, 0x5B3ADD, CAEDataStream struct patch, lens-flare TODO dword) | N-A | not in upstream build either |

Changelog bullets with no 1.0-US hunk located after full-text search (`bikes without engines`, `windows invisible`, `keep-weapons/stop-Carl resets`, `muzzle looks better`, `cheat melee pickup`): mapped to the nearest ported block as INFERRED above, or inherited from the called original (`new-game-resets`). No open code path found that the port lacks.

## 2. Feasibility / architecture

No implementation needed: 164/164 triage-keep fixes are in the manifest (299 entries), every address-level mismatch investigated and cleared (equivalent encodings verified in `gta_sa.exe`), all 20 drops + 20 replaces have verified host-ownership reasons. Only two items deserve a decision (§3). No new files, no manifest edits, no new settings keys.

## 3. Ordered tasks (all for orchestrator/user — SP implements nothing)

1. (user) Keyboard latency FLAG: upstream `KeyboardInputFix` (`0x541DEB` + nops) is real game code with verified bytes, but triage marks it replace ("host input layer"). The triage rationale is weak (host fills the DI buffer on game poll, same timing as Windows), yet benefit is ~1 frame of keyboard latency on keyboard hosts only (Android: no keyboard) and it contradicts a recorded decision. Do NOT implement unless user says so; verify with: build mac build, hold a key in `sa-host`, compare `CPad` New/Temp buffer timing with/without a 3-entry patch (`mid_hook 0x541deb`, `nop 0x541e2b/2`, `nop 0x541e3c/2`).
2. (user) Android defaults (§5): remove 2 overrides to match upstream (`script_fixes`, `jetpack_keyboard_hover` — no look change); decide on 2 look-changing ones (`rotor_fix`, `sun_size_hack` — both are upstream defaults and PS2-correct, but change the stock-1.0 look).
3. (none) CdStream semaphore / NO_BUFFERING / SmallSteam / MSAA / video-mode / audio / Alt+F4 / DirectPlay / paths: confirmed N-A, no action.

## 4. Measurements for the orchestrator (only if task 1/2 accepted)

- Keyboard: `sa-host --call` cannot drive async input; needs interactive mac test: map key, measure frames between key event and `CPad` New-state flip at `0xB73190` (before/after patch). Expected: 1 frame earlier.
- Rotors/sun: screenshot A/B on V2244 (`rotor_fix` true/false, `sun_size_hack` true/false); no perf risk (same draw calls).

## 5. Android defaults: match upstream SilentPatch

Upstream INI defaults vs ours vs CLASSIC_DEFAULTS:

| Upstream INI | Ours (`mods/settings.yaml`) | Android now | Use for upstream match | Changes classic look? |
|---|---|---|---|---|
| EnableScriptFixes=1 | `script_fixes` true | **false** | **true** | No (pure bugfixes) |
| Jetpack hover: always on | `jetpack_keyboard_hover` true | **false** | **true** | No (no-op on touch) |
| RotorFix: always on (exc. maverick/skimmer) | `rotor_fix` true | **false** | **true** | **YES — blurred rotors (PS2-correct)** |
| SunSizeHack=1 | `sun_size_hack` true | **false** | **true** | **YES — slightly bigger sun** |
| ColouredZoneNames=0 | false | false | keep false | No (true would change) |
| DirectionalFromSun=0 | false | false | keep false | No |
| TrueInvincibility=0 | false | false | keep false | No |
| Units=-1 (locale) | `locale` | no override | keep | No |
| MinimalHUD=0 / Sliding*=0 | false | false | keep false | No (true would change) |
| UseDesktopRefreshRate=1 | — (host owns) | — | n/a | No |
| frame_limit 30 (limiter on) | 30 | 30 | keep 30 | — |

Exact edit if accepted (remove 4 override lines from `CLASSIC_DEFAULTS` in `GameActivity.java` so settings defaults win): `silentpatch.jetpack_keyboard_hover=false`, `silentpatch.script_fixes=false`, `silentpatch.rotor_fix=false`, `silentpatch.sun_size_hack=false`. Keep the other six `=false` lines — they already match upstream. No new settings keys needed (no new groups implemented).

## 6. Verdict

- Audit of all 488 upstream 1.0-US hunks + INI options: 164/164 applicable fixes already ported; rest is Windows/host/version-specific with verified reasons.
- Byte-level verification of every suspicious address against `gta_sa.exe`: all equivalent (katana swap, muzzle je, frame-delay, filters, seams, lightbeam, stencil, crosshair).
- Zero manifest/native edits made — the smallest complete change is no change; two flags (keyboard, 4 Android overrides) need user decisions.
- Android currently diverges from upstream on 4 options; 2 are free bugfix wins, 2 change the look.
- License MIT recorded; upstream pin matches triage commit.

## Report (IMPL-RULES)

- Files created: `docs/modern/16-silentpatch.md` (this file). Files edited: none. `include()` lines needed: none.
- Implementation: none (nothing missing). Compiled: n/a (no code touched). Tested: n/a; verification was `llvm-objdump` disassembly checks against `out/android-game/exe/gta_sa.exe` (cited inline) plus host-source reads (`host/src/win32/{dinput8,files,sync}.cpp`, `host/src/audio/`, `manifest/native.yaml`, `host/src/main.cpp:217`).
- Not validated on hardware (no adb per rules). Known limits: 6 changelog bullets mapped INFERRED (no distinct upstream hunk found); keyboard FLAG pending user call; look-changing defaults pending user call.
- Skipped: any manifest/native edit (nothing applicable missing — adding the semaphore/nobuffering patches would be dead code; adding keyboard would override triage). Risk: none introduced.

*Ponytail ultra: skipped all code changes (audit proves coverage); did not re-verify the 147 existing fix records or rebuild. Risk for user: the 4 Android overrides keep real SilentPatch bug/visual fixes off; keyboard 1-frame gain left on the table pending your call.*
