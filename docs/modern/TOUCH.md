# Touchscreen controls (TOUCH)

Fixed, DuckStation-style virtual gamepad: one layout always, thin white
strokes over dark semi-transparent discs, no color fills (gray knob). Drawn
by a Java overlay; the game's HUD stays vanilla PC. While the overlay is up
over gameplay (touch play, no physical pad) the radar moves to the top of the
game image and right of any control it would touch, and the help box goes
below it (`touch_map.hpp radar_offset`, `widescreen_hud.cpp` radar/help
redirect sites 0x58FC53/0x58FCFA, 2D offset via `depth_range.zw`).

Reference (read-only, NOT copied: restrictive license, no code or assets
reused — only the visual style is reproduced with our own vector shapes):
the user's DuckStation screenshot, plus the official mobile port as
reconstructed by Almamu/gtasa-android-matching (GPLv3, read-only):
`TouchInterface.h` (widget catalog, `HID_MAPPING_*` action vocabulary),
`WidgetRegionMove.cpp` (stick physics), `WidgetRegionLook.h` (right-half drag
= camera). Positions there are data-driven; ours are fixed.

## Integration

- Render: `TouchOverlayView` (draw-only `View`, never clickable) in the same
  root `FrameLayout` as the fps overlay (`GameActivity.java`). No renderer
  changes (GLES + Vulkan untouched).
- Input: `TouchControls` (pointer state machine: fixed stick, camera drag,
  buttons, R3 double-tap) -> `GameActivity.sendPad()` merges into the
  existing `nativePad()` (`android_jni.cpp`) -> `ma_host_android_pad`
  (`gamepad_android.cpp`) -> `set_device_pad()` (`input_state.cpp`) ->
  `write_joystick_state` (`dinput8.cpp`). Same as a physical gamepad: the
  game's own CPad decides what each bit does on foot vs in vehicle.
- Visibility: hidden when `input.touch_controls=off`, while the frontend menu
  or loading owns the display (host mirror `ma_host_android_touch_ui()`,
  published per present in `graphics_tick`), and in `auto` (default) shortly
  after physical-pad input. Menus stay fully tappable through the existing
  touch->mouse bridge.
- Settings: `input.touch_controls` (auto/on/off), `input.touch_size`,
  `input.touch_opacity` (`mods/settings.yaml` + MODERN > PERFORMANCE rows,
  applied live by mtime polling). `manifest-check` covers the schema.
- Tests: `tests/input/test_touch_map.cpp` (vectors, fixed layout geometry,
  visibility, double-tap rule).

## Button table (virtual -> pad bit -> SA action)

Every virtual button is the same pad bit the physical controller uses, so
behavior is identical to a real gamepad. Verified = seen on the V2244
(gameplay log `touch pad buttons=` + screenshots); expected = pad parity
(the game reads one joystick snapshot; touch and pad are indistinguishable).

| Virtual | Pad bit | On foot (SA) | In vehicle (SA) | Status |
|---|---|---|---|---|
| Left stick (fixed) | lx/ly | move | steer | verified (CJ walks) |
| Camera drag (free right half) | rx/ry | look | look | verified (view rotates) |
| Double-tap right zone | 11 rs (R3) | look behind (hold) | look behind (hold) | expected |

Notes: taps shorter than one game frame can be missed by the game's polling
(physical or touch alike): hold menu buttons ~0.3 s. No d-pad in this layout
by design; weapons and radio use the context buttons, NPC answers use the
cluster below (the physical pad path is untouched).

## Context switches keep held controls (v6)

Getting in or out of a vehicle no longer cuts what the player is doing: the
held stick, camera drag and still-active buttons carry across foot <-> vehicle
switches, exactly as a physical pad would (the game reads held levels:
`CPad::GetAccelerate`/`GetHorn`/`GetExitVehicle` all read `NewState`,
`Pad.cpp`, so no fresh press is needed — holding X while getting in drives
off immediately, holding the stick while getting out keeps walking).
Only controls that stop being active are released (radio tabs on radio-less
vehicles, RECRUIT/DISBAND on foot only, NPC answers, menu/cutscene
transitions); entering a cutscene still drops everything. A stick carried
into a vehicle never horns (treated as steering until a fresh press) and a
foot tap never leaks into the stick double-tap siren.

## Sizes (v6, V2244 2400x1080 landscape)

- Stick base radius 0.140 -> 0.182 (+30%): 151 -> 197 px; home raised
  0.840 -> 0.800 so the base stays fully on-screen (center (384, 907) ->
  (384, 864); margins: 187 px left, 20 px bottom). Grab radius and knob
  scale with it. Verified clear of L1/select/prev-tab at 16:9 and 20:9.
- Face buttons keep their drawn size but hit ~38 px wider
  (`FACE_HIT_EXTRA = 0.035` of min(w, h), scaled by `touch_size`): touches in
  the gaps resolve to the nearest centre and never double-trigger. The extra
  ring is the minimum that closes the smallest gap (tri-sq ~69 px); camera
  drag loses nothing beyond that ring.| △ (top) | 3 north | enter vehicle | exit vehicle | verified (in+out) |
| ✕ (bottom) | 0 south | sprint | handbrake/accel per CPad | verified bit; sprint seen |
| □ (left) | 2 west | jump | brake/reverse per CPad | verified bit |
| ○ (right) | 1 east | fire/attack | drive-by/fire per CPad | verified bit |
| L1 / R1 | 4 lb / 5 rb | (CPad) | handbrake/aim per CPad | expected |
| L2 / R2 | 6 lt / 7 rt | (CPad) | brake/accelerate per CPad | R2 verified bit (drove) |
| Select | 8 back | (CPad) | (CPad) | expected |
| Center (dot) | 10 ls (L3) | (CPad) | (CPad) | expected |
| Start ▷ / Pause ‖ | 9 start | pause menu (escape) | pause menu | verified (menu opens/resumes) |
| Double-tap right zone | 11 rs (R3) | look behind (hold) | look behind (hold) | expected |

Notes: taps shorter than one game frame can be missed by the game's polling
(physical or touch alike): hold menu buttons ~0.3 s. No d-pad in this layout
by design; weapons and radio use the context buttons, NPC answers use the
cluster below (the physical pad path is untouched).

## Context buttons (v4)

`graphics_tick` publishes the context (cutscene = `0xB5F851`; vehicle =
player ped `0xB7CD98` -> `+0x46c` bit `0x100` bInVehicle), polled by Java.

| Context | Buttons | Action |
|---|---|---|
| On foot | ◁ ▷ tabs, bottom center | lt/rt = DI 5/6, previous/next weapon |
| Vehicle with a radio | ◁ ▷ tabs, top center (well apart) | up/down = DI 13/15, radio station up/down; hidden on bikes, emergency scanners and radio-less vehicles (gVehicleAudioSettings 0x860AF0 RadioType != 0, context bit 4) |
| Vehicle, armed | L2 / R2 held | also fire (south = DI 2, VEHICLE_FIREWEAPON): drive-by while looking left/right; only when the current weapon has ammo (context bit 3) |
| Vehicle | stick held still > 0.3 s | horn (ls = DI 10) while held; steering past 25 % stops it |
| Vehicle | stick double tap | 80 ms horn pulse = siren toggle in vehicles with one (horn history, Vehicle.cpp:7040) |
| Cutscene | only SKIP, bottom right | left click (`IsCutsceneSkipButtonBeingPressed`) |
| Menus | ◁ ▷ tabs, bottom center | Left/Right arrow keys (adjust option values) |

## NPC answers (v5)

With a physical PS2 pad these are d-pad actions; the touch overlay's fixed
gamepad has no d-pad, so a compact 2x2 cluster right of center (between the
HUD bands, clear of the face buttons) appears only while the game says an
answer applies. `graphics_tick` publishes a second mirror, polled by Java as
`nativeTouchNpc()` (bit 0 = YES/NO, bit 1 = RECRUIT/DISBAND):

- YES/NO: a random ped waits for CJ's answer
  (`CPedToPlayerConversations::m_State` `0x969A20` ==
  `P2PSTATE_PEDHASOPENED`, `conversations.h/cpp`: the 4 s reply window), or CJ
  is on foot locked onto a ped (`CPed::m_pEntLockOnTarget` at ped `+0x71c`,
  `CEntity::m_info` type at `+0x36` == `ENTITY_TYPE_PED`). Shown on foot and
  in a vehicle. Covers street chatter (incl. gang "where you from"),
  dealers, prostitutes and scripted dialogues while aiming. A car solicit
  with no lock-on and no open street talk has no cheap global signal, so the
  buttons stay hidden there.
- RECRUIT/DISBAND: CJ on foot locked onto a ped (`CPlayerPed::
  ProcessGroupBehaviour` reads `GROUP_CONTROL_FWD/BWD` while aiming at a
  gang member). Gang membership itself has no cheap signal, so it shows for
  any locked-on ped; hold RECRUIT to disband (1200 ms, same as the pad).

| Button | Pad bit | SA action (PC joypad defaults) |
|---|---|---|
| YES | 15 right (DI 14) | `CONVERSATION_YES` (`CPad::ConversationYesJustDown`: scripted nodes, street talk, prostitute solicit) |
| NO | 14 left (DI 16) | `CONVERSATION_NO` (same readers) |
| RECRUIT | 12 up (DI 13) | `GROUP_CONTROL_FWD` (recruit aimed-at gang member; hold = disband) |
| DISBAND | 13 down (DI 15) | `GROUP_CONTROL_BWD` (send group back / disband on hold) |

The stick is physical-feel: only a touch that lands on it grabs it, and the
deflection is the drag from that landing point (no jump), recentering on
release.

## History (superseded)

- v1: mobile-port-style overlay (floating stick, foot/vehicle sets, radio key).
- v2: fixed stick + always-visible base, context sets with 10-present
  hysteresis on `CWorld::Players`/`m_pMyVehicle`, vector icons.
- v3: fixed DuckStation-style gamepad; context detection, radio key and
  hysteresis removed per the user's design change.
- v4: DuckStation layout + context buttons (weapons/radio/skip/menu
  arrows), radar to the top under touch, physical-feel stick.
- v5 (current): NPC answer cluster (YES/NO + RECRUIT/DISBAND) on a second
  `graphics_tick` mirror, shown only while the game says an answer applies.
