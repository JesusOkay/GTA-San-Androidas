# Shadow distances

Group `shadow-distances` (mid_hooks at the eight `push 40.0`s at 0x6fd3a5, 0x6fd44e, 0x455ef2, 0x4561b2,
0x49df79, 0x53b5e1, 0x70c88a and 0x70c9f3; operand_slots at the ten `fmul [0x859aa0]`s in
`CEntity::ProcessLightsForEntity`). Settings `project2dfx.shadow_distance` (4.0, read at start) and
`project2dfx.distant_light_shadows` (on).

**What it does.** Static shadows, light pools and ped and vehicle shadows are drawn to 40 m × ShadowDistance,
and the game's static light pools use the intensity Project2DFX was tuned with (2/256 instead of 1/256), so
they match the distant pools that take over from them.

**Port.** The distances are immediates of `push`, so a mid_hook pushes the original value times the setting
and resumes after the instruction. The intensity is an x87 operand, so an `operand_slot` gives it 2/256 with
the distant pools on and the game's own value with them off. The distant pools fade near the lamps the game
draws from 3/4 of the same 40 m × ShadowDistance.

**Reproduction.** The M10 route: the pools' handover uses the patched range.

**Result.** Converted and loaded; M4 and M9 pass with it. The hooks don't log, and the longer shadow range is not
compared against Windows yet.
