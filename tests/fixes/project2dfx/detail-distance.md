# Detail and object draw distance

Groups `detail-distance` (mid_hooks at 0x5b3d9f and 0x5b3f4c), `object-distance` (a jump at 0x5545e2, a
mid_hook at 0x554028, 15 operand_slots on the 300 m cap, a call_redirect at 0x732b92) and `procedural-objects`
(call_redirects at 0x554937 and 0x5a3f4a). Setting `project2dfx.detail_distance` (1.5, read at start).

**What it does.** Objects and vegetation the IDE files give 300 m or less (interior furniture excepted) are
drawn DetailDistance times farther, and the renderer's 300 m cap on objects without LODs becomes 300 ×
DetailDistance, with the fade and visibility range worked out from the model's distance, the far radius and
that cap. Procedural objects are drawn to the grass distance, and procobj.dat's near cutoff is ignored.

**Port.** As `IncreaseDrawDistanceFor(Timed)ObjectsHook` and `ObjectDistance::Install`: the two IDE hooks
replace the instructions they wrap and resume after them; `SetupMapEntityVisibility` gets the range and width
in a mid_hook; `CalculateFadingAtomicAlpha` and `SetupEntityVisibility` for procedural objects are wrapped at
their only callers; `ProcSurfaceInfo::AddObjects` runs with its near distance zeroed. The 300 m constant is
an operand slot at 15 of upstream's 16 sites. The 16th (0x5545e6) is cut into by the jump upstream writes at
0x5545e2, so the port writes the jump and NOPs the rest of that `fcomp`.

Dropped:
- The IPL request extension (`InstallIplStreamingHook`). It requests every exterior IPL within the longer
  object distance. On the M10 route at detail distance 1.5, the game's building pool overflowed:
  `CBuilding::operator new` returned null in `CFileLoader::LoadObjectInstance`, called from
  `CIplStore::LoadIpl`, and the game crashed. The same run without the extension, and the run at detail
  distance 1, did not crash. Project2DFX relies on a limit adjuster here, and the port has none. Objects keep
  the longer distance within the IPLs the game streams itself.
- Procedural object scaling (`UpdateProceduralDistance` and its operands, jumps and radius). It only acts
  when a limit adjuster reports larger procedural pools; without one the scale stays 1 and the game's values
  stay.

Project2DFX caps DetailDistance at 1.5 without a limit adjuster; the setting stops there.

**Reproduction.** The M10 route at 12:00 over downtown, against a run at the game's distances.

**Result.** Passed: at 12:00 the detail distance hooks log while the IDE files load (not at the game's
distances), and object alpha fades at the 450 m cap. The procedural object hooks are converted but not reached
from the high views: procedural objects are only made near the camera. Not compared against Windows.
