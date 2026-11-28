# Game corona distances

Group `game-corona-distances` (byte_patches at 0x49dcf3 and 0x6fc051, mid_hook at 0x6fcfba).

**What it does.** The game's own traffic light coronas reach 550 m instead of 50 m and lamppost coronas
300 m, so the distant coronas take over where the game's fade out. The sun reflection test in
`CEntity::ProcessLightsForEntity` compares against 0x7080 × 10.

**Port.** `push 550.0` in `CTrafficLights::DisplayActualLight`; `cmp ebx, 0x46500`; and, as
`LamppostsCoronaFarclpHook`, a mid_hook that does `and eax, 1` and sets the light's corona far clip to
300 m, resuming after the replaced `and`.

**Reproduction.** The M10 route: the lamp coronas' handover uses these ranges.

**Result.** Converted and loaded. These patches don't log, so the M10 route covers them only through the
handover of the distant coronas; neither range is compared against a reference yet.
