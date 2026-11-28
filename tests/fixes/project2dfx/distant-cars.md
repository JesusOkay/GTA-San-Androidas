# Distant cars and boats

Group `distant-cars` (mid_hook at 0x5531f2; the simulation runs from the `CMovingThings` Init, Update and
Shutdown hooks of batch 1). Setting `project2dfx.distant_traffic` (`vehicles`; `lights` or `off`).

**What it does.** Beyond the game's own traffic, Project2DFX simulates cars and boats on the game's road and
water paths out to the far clip: they follow lanes, turn at junctions, stop at red lights, and fade in and out
instead of popping. Past 140 m (or from high above) they are drawn as low-detail models with headlights, tail
lights and boat navigation lights, or, with `lights`, as head and tail light coronas only.

**Port.** The game-independent simulation and the generated sedan and boat meshes are vendored unchanged in
`third_party/project2dfx/`. `host/src/native/project2dfx_traffic.cpp` supplies their `CVector` and the SA glue,
as `DistantCars.ixx` and `DistantCarRenderer.ixx` do:
- the path graph from `ThePaths` (0x96f050): vehicle nodes, links, lane counts, lane links and their signal
  states, speeds (highways 23, roads 16, water 8);
- each update: path nodes requested over the far clip (`CPathFind::MakeRequestForNodesToBeLoaded`), density
  from `CCarCtrl::CarDensityMultiplier` thinned at night, in rain and in fog, and the two signal groups;
- in the scene, before the fog state is reset: the game's own vehicles (the vehicle pool) fade nearby distant
  cars out; cars are culled on screen with `CSprite::CalcScreenCoors`, probed onto the ground with
  `CWorld::FindGroundZFor3DCoord` (32 probes a frame, within 600 m), boats onto the water, and drawn with
  `RwIm3D` in batches, lit for the time of day; their lamps are coronas drawn right after the models without fog.

The corona renderer gained Project2DFX's model-lamp mode for those lamps (ids 0x7C00xxxx: drawn only after the
models, without fog or the distance fade).

**Reproduction.** The M10 route at 12:00 over downtown with the default, and with `distant_traffic=off`; at
23:00 with `distant_traffic=lights`.

**Result.** Passed: at 12:00 cars and boats are simulated on the paths around the camera (12 in the first
frame) and drawn as models (4 in the first frame; the logged camera FOV of 70.0 confirms the camera offsets).
With `lights` they are drawn as coronas only, with `off` there is no traffic. In the noon capture, a white and
an orange low-detail car show on the road behind the sculpture plaza (lower right of the picture) that are not in the run without traffic. Not
compared against Windows.

Frame time on the dev build (host at `-O0`): see the roadmap. The traffic file is built at `-O2`; with models,
M4's mean frame time is 43.65 ms (35.42 ms before batch 4), and M9's 30 fps pacing check fails (38.22 ms) unless
`project2dfx.distant_traffic=off` (33.33 ms).
