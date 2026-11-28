# Light pools

Group `light-pools` (mid_hook at 0x53dfe2; `p2_process_lights_for_entity` from batch 1 feeds the handover).
Setting `project2dfx.distant_light_shadows` (on). The D3D9 device hooks upstream needs for this (`Clear`,
`SetDepthStencilSurface`, `GetDepthStencilSurface`, `Reset`) are `replace`: the D3D9 layer owns the device.

**What it does.** The game draws a lamp's pool of light on the ground only near the lamp. Project2DFX adds
the pools of distant lamps on the scene's depth, so streets stay lit out to the far clip, and hands over to
the game's own pools near them.

**Port.** As `CLODLights::RegisterLODLights` and `LightVolumes::RenderDepth`:
- `SALodLights.dat`'s 19-field rows give a lamp its pool size, intensity and colour; the pool sits at the
  bottom of the model's collision box. Each lamp gets an axis along its row of lamps (the nearest same-model
  lamp 20–80 m away with the same heading).
- `CMovingThings::Update` picks the pools for the frame: lamps on (the day/night balance), within the far
  clip, faded over the last quarter, and faded near lamps the game draws itself (from 3/4 of its pool range,
  40 m × `project2dfx.shadow_distance`). The colour follows the sprite brightness and grows with distance.
- After `CRenderer::RenderRoads`, each pool's box is projected with the device's view and projection; the
  screen rects go to the D3D9 layer's new light pool pass (`d3d9::draw_light_pools`), only while the backbuffer
  and its auto depth surface are bound. The Metal renderer ends its render encoder, draws the rects additively
  into colour (RGB only) with a Metal port of `LightVolumes.ps` that reads the depth texture, and the next draw
  reopens the encoder with depth.

Differences:
- The shader reads the depth texture by pixel instead of sampling it by uv.
- Upstream estimates the surface normal from the 1-pixel neighbours in depth. From 140 m up, horizontally
  neighbouring ground pixels 150–300 m away differ by about one depth ulp, and the 1-pixel horizontal tangent
  turned the pools into column noise. The horizontal neighbours are 2 pixels away; the vertical ones stay at 1.
  A 4-pixel baseline looked the same as 2.
- Pools are drawn when the dat row names a texture; upstream also looks the texture up in `particle.txd`, but
  its shader never samples it.

**Reproduction.** The M10 route at 23:00 over downtown, with the pools on and with
`project2dfx.distant_light_shadows=false` (and searchlights off).

**Result.** Passed. 8,683 of the 21,004 lamps have pools. `[P2] light pools: distant light pools drawn on the
scene depth` is logged with the setting on, not with it off. Pools and searchlights together make the capture
2.68% brighter: soft pools along the streets around the distant lamps. Not compared against Windows.
