# Searchlights

Group `lod-lights` (drawn from the `CMovingThings::Render` mid_hook at 0x53e184). Setting
`project2dfx.searchlights` (on).

**What it does.** Lights flagged in `SALodLights.dat` cast a faint cone of light from the lamp to the ground at
night, from 45 m to 300 m away (`RenderAllSearchLights`, `SearchLightCone`).

**Port.** As upstream: a 64-segment cone from the lamp down to its model's height, widening to 8 × the height
(at most 90 m), brightest at the top and gone halfway down, scaled by how much the camera looks along it, with
a 0.4 visibility factor. The vertices and indices are built in guest memory and drawn with `RwIm3DTransform`,
`RwIm3DRenderIndexedPrimitive` and `RwIm3DEnd` under additive blending, after the distant coronas. A cone is
skipped when neither end is on screen (`CSprite::CalcScreenCoors`).

**Reproduction.** The M10 route at 23:00 over downtown.

**Result.** Passed: 7,392 lamps carry a searchlight; `[P2] searchlights: cones drawn` is logged with the setting
on and not with it off. The cones are faint, as upstream's constants make them (at most 6.4% of the lamp's
colour at the top). In a street-level view at 23:00 with 123 cones, the capture with them has 28,385 brighter pixels and 9,466
darker ones (run-to-run noise) than without, and 783 pixels brighter by 6 or more levels summed over the three
channels. Not compared
against Windows.
