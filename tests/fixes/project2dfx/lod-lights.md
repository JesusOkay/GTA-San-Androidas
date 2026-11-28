# LOD lights

Group `lod-lights` (call_redirects at 0x5386e3, 0x405c99 and 0x4061e8; mid_hooks at 0x5b925a, 0x6fc7a0,
0x717554, 0x717c21, 0x717d00 and 0x53e184). Setting `project2dfx.distant_lights` (on) and
`project2dfx.distant_light_size` (1.0).

**What it does.** The game draws a lamp's corona only while the lamp's entity is streamed in and within its
2DFX range. Project2DFX keeps lamps, traffic lights and other lights visible as coronas out to the far clip.

**Port.** As `SALodLights`:
- `CFileLoader::LoadLevel`, before `DATA\OBJECT.DAT`: `SALodLights.dat` is read and its model names are
  resolved with `CModelInfo::GetModelInfo`. The file (GPL-3.0, from the pinned commit) is bundled unchanged
  in `mods/project2dfx/data/` and compiled into `sa-host`.
- `CFileLoader::LoadObjectInstance` (0x538090) is wrapped at its three callers (the text IPL loader,
  `CIplStore::LoadIplBoundingBox` and `CIplStore::LoadIpl`). While the level loads, each instance of a listed
  model adds its lights at the instance's position and heading. Traffic lights take their group from
  `FindOrientationForTrafficLightType`; `FindTrafficLightType` itself (0x49d580) is not a lifted trace head,
  so the native classifies the angle with the game's bands (60–150° and 240–330°).
- `CMovingThings::Init`: 50,000 coronas, the `%additional_coronas` lights, and lamp collection stops.
- `CMovingThings::Update`: the lamps are registered for the frame: the night ramp, blinking modes, size and
  brightness growing with distance, the far clip fade, the handover from the game's own corona (300 m for
  lamps, 550 m for traffic lights), and traffic lights in their native phase. Lamps more than 260 m away
  that the game isn't drawing refresh one frame in four.
- `CEntity::ProcessLightsForEntity`: the entity is marked as drawn by the game, so the handover follows it.
- Before `CMovingThings::Render`: the coronas are projected with the camera's view matrix and drawn with
  `RwIm2DRenderPrimitive` as additive triangle lists, batched per corona texture, without depth writes.
- `CMovingThings::Shutdown`: every corona is dropped.

The corona list is a slot array with a free list and an id map instead of Project2DFX's linked lists;
eviction (the farthest corona, when all 50,000 are used) and the per-frame expiry are the same. Corona ids are
the lamp's index instead of its address, and the one-in-four refresh is picked by index.

The light pools and searchlights (batch 2) have their own records. Point lights from lamps with `NoDistance`
above 1 are added as upstream. The per-model visibility predicates are not ported; SA installs none.

**Reproduction.** `tools/route/m10_project2dfx.py`: New Game, the clock set to 23:00 (`--call
CClock::SetGameClock`), the camera pinned 140 m above Grove Street looking at downtown, and 160 m up at (1990, -1300)
looking west.

**Result.** Passed. 1,047 lights for 203 models are read; 21,004 lamps from 8,520 map entities are
collected (9,546 traffic lights). At 23:00 up to 4,323 distant coronas are drawn from the downtown view and
3,510 from the west view; at 12:00 up to 1,562, traffic lights only. With `project2dfx.distant_lights=false`
none are registered. The downtown capture has 4,086 bright pixels with the lights against 3,174 without: lamp
rows along the streets and the coast, hidden by buildings in front of them. No interpreter entries.
