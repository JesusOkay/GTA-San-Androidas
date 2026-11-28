# View distance and draw distance

Group `view-distance` (call_redirects at 0x53c0da and 0x53c104; operand_slots at 0x6fc65c and 0x6fc6e8).
Settings `project2dfx.view_distance` (500) and `project2dfx.draw_distance` (1.5).

**What it does.** Outdoors (no interior, cutscene, entry/exit, underwater or tunnel), the far clip and fog start
move out by ViewDistance metres, eased in over about a second, and the camera's LOD distance multiplier is
scaled by DrawDistance, so models switch to their LODs farther away. The sun's core and corona sizes grow with
the far clip, so the sun keeps its size.

**Port.** As `ViewDistance`: `CTimeCycle::Update` is wrapped (the previous addition is taken back if nothing
else changed it, the timecycle runs, then the addition is applied); `CCamera::Process` is wrapped at the call in
`CGame::Process` (offset 0xf0, `LODDistMultiplier`). The two sun constants are operand slots that return the
original times the far clip's growth. `InstallWater` only applies to III and VC.

Project2DFX caps ViewDistance at 500 and DrawDistance at 1.5 unless a limit adjuster is loaded; the port has
none, so the settings stop there, and their defaults are those caps.

**Reproduction.** The M10 route at 12:00 over downtown, with the defaults and with
`project2dfx.view_distance=0`, `draw_distance=1` and `detail_distance=1`, watching the current far clip
(0xb7c4f0) and the LOD multiplier (0xb6f118).

**Result.** Passed. At 12:00 the timecycle's far clip of 800 is pushed to 1300, and the LOD multiplier is
1.8 against 1.2 at the game's distances (× 1.5). Neither hook acts with the settings at the game's values.
In the noon capture, the far side of the bay, the Vinewood hills and the middle distance come out of the fog.
M4's mean frame time rises from 32.25 ms to 35.42 ms (p99 41.47 to 52.49 ms) with batch 3's defaults (see the
roadmap; the frame-time budget is an exit criterion). Not compared against Windows.
