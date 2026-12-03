---
title: Rendering
section: Reverse engineering
order: 7
description: How Forza Horizon draws a frame on the Xbox 360: its passes and draw counts, EDRAM surfaces and predicated tiling, resolves, shadows, sky and time of day, post effects, render scenarios, car lamps, and the D3D code inside the executable.
---

# Rendering

The game renders through the Xbox 360's Direct3D 9 runtime, which is linked into `default.xex`, so the D3D code is part of the guest and shows up in these records with addresses. Most of what the game draws comes from command buffers (display lists) that the engine builds ahead of time, rewrites while the game runs, and chains into the ring once per EDRAM tile. Everything on this page was measured on the recompiled game, whose GPU stream is the one the console would have received.

A race frame is 2,900 to 7,400 draws. In order, the GPU fills shadow atlases and camera depth for a screen-space shadow mask, a few 2x MSAA targets, then the 4x MSAA main scene in three horizontal tiles, then a post chain of about 43 small renderings, and finally the HUD and the swap:

{{diagram:game-race-frame|Order of work in a race frame. Draw counts move with the scene; an earlier race sample assigned about 61 % to the main scene, 18 % to camera depth and 11 % to shadow atlases.}}

The renderer this project replaced the Xenos emulator with is described under [Internals](renderer.md); this page is about what the game itself asks for.

## Frame structure and views

Average draws per frame range from about 50 at boot and 841 in the menus to 3,225 in free roam and 4,508 in a race. The same command buffers are replayed every frame, and the game's per-frame state goes into the segment that calls them.

{{findings:rendering/Frame structure and views}}

## Render targets and EDRAM

The 10 MB of EDRAM never holds a full 1280x720 4x MSAA frame, so the main scene is drawn in three predicated tiles of up to 256 rows, each replaying the same command buffers with a different bin select. Surfaces never use more than one colour target.

The depth at base tile 0, pitch 16, has both a 1280x720 single-sample view and a 640x360 four-sample view. The four samples of one pixel in the smaller view occupy four pixels in the larger view: both address the same 720 tiles. Reinterpreting those words does not establish that drawing at a different pixel rate is equivalent. The color-writing draw using this depth reads an interpolator, and the four alias draws in the current race trace do not use an ordered depth comparison. The [depth-alias research](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/DEPTH_ALIAS_RESEARCH.md) separates those observed states from the earlier transparency hypothesis.

The main-scene sky already follows depth-writing geometry in each tile. It
tests the populated scene depth, writes stencil, and is followed immediately
by blended stars, then sun and cloud layers. Moving it later therefore does
not have the simple image-preservation argument of an opaque sky drawn over
empty depth. The [sky-order study](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/native-renderer/SKY_DRAW_ORDER.md)
records the shader identities and measured ordering.

The tiling comes from a small static table of scenarios (4x in three bands, 2x in two, one tile at 1x, a reduced one-tile `Small2xMSAA`, split screen), picked by name from the render settings. The full-screen textures the frame renders into are another static table, mostly sized as a divisor of the 1280x720 screen. Changing both at launch renders the frame at a smaller size. A one-tile scenario at any size loses the road and terrain, because the static world's command lists are recorded for the 720p three-band tiling: each replay sets its band's 720p window offset and scissor itself. Keeping the three bands, scaling their rows and rewriting those window values in the GPU decoder (`pinyon_shift_fh1_scene_size`, the **SCENE RESOLUTION** setting) draws the whole world at 960x540; on the UHD 620 the frame takes 15.6 % less GPU time than tiled 720p. Its exposure and sun glare still differ from 720p, because a small luminance pass keeps the 720p size. The measurements are on the [Lessons](lessons.md#what-didnt-pay-off-here) page.

{{findings:rendering/Render targets and EDRAM}}

## Resolves

A resolve copies EDRAM to a texture in main memory. The game does about 60 to 92 a frame, of 20 kinds. One of them, a 32x32 float resolve of the scene's luminance, drives auto exposure: when the memory under it was stale, the whole screen was overexposed ([#444](https://github.com/arcanite24/pinyon-shift/issues/444)).

{{findings:rendering/Resolves}}

## Shadows

The 1040-pitch depth target supplies the shadow atlases, refreshed only in
part each frame. The 1280-wide float-depth pass supplies camera depth for
the screen-space shadow mask. Skipping it removes shadows too, which led
to its older "sun shadow map" label. Ordered texture/resolve traces and
depth-output comparisons distinguish their roles: the mask samples both
depth inputs before main-scene shading reads the mask. Same-frame main
depth therefore arrives too late to replace the prepass directly. See the
[dependency study](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/MODERN_RENDERING_RESEARCH.md#depth-before-the-shadow-mask).

{{findings:rendering/Shadows}}

### Alpha-tested shadow casters

Enabled alpha-test or alpha-to-coverage register bits do not, by themselves,
identify foliage in FH1's shadow targets. Some flagged draws execute without
a pixel shader. A target-filtered experiment that removed all of them also
removed the player car's self-shadowing, restored when the filter was switched
off again. Count raw flags separately from draws whose effective pixel shader
uses alpha coverage. The [R03 experiment](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/PERFORMANCE_BACKLOG.md#r03-alpha-tested-shadow-casters)
records the selectors, measurements and image checks.

## Sky, time of day and fog

Colorado's 24-hour clock advances `tod_sec` in `[0, 86400)` through a non-uniform `TimeSpeed` schedule in `TimeOfDayA.xml` (110 curves) and `TimeOfDayB.xml` (88 curves, 30 % roll on crossing `20:00`): night runs at `220` game seconds per real second (`3.0` real minutes total), sunrise at `40`, midday at `28`, and sunset at `24`, giving a `30.46`-minute full day. A single directional light and sky disc swaps between Moon (`00:00`–`06:28`, `20:03`–`23:59`) and Sun (`06:29`–`20:02`) via `SunObjectMoon`.

The procedural sky (`media/realtimesky.zip`) renders into the `sqrt(|linear|)` HDR scene buffer in six ordered sub-passes with depth writes disabled: atmosphere gradient dome plus elliptical sun haze and `SkyDither.xds`, a headerless 9,096-star `Stars.bin` starfield, the Sun/`Moon0..4.xds` billboard disc, two scrolling far cloud layers, two rotating close lit dome cloud layers (DXN/BC5 maps), and a sky horizon fog skirt. World shaders evaluate exponential distance fog, smoothstep altitude attenuation (`200 m`–`4000 m`), and Mie-like sun in-scattering per vertex (`WORLD_FOG_VS`) and apply it in linear HDR before `sqrt`. After dusk (`SwitchOnLights`, `18:50`–`19:34` ramp up and `07:40`–`08:02` ramp down), baked sRGB DXT1 `Light_Map` atlases add warm spill directly in linear HDR, building windows switch on per instance against `ModelData.x`, and street-light billboards draw via `GLOW_SPRITE_VS`/`PS`. The full specification is in [SKY_AND_TOD.md](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/specs/SKY_AND_TOD.md).

{{findings:rendering/Sky, time of day and fog}}

## Post effects

Scene, sky, car and particle shaders store `sqrt(|linear|)` into the `7e3` EDRAM buffer; post passes square sampled RGB to work in linear HDR. Auto-exposure reduces luminance over a radially centre-weighted `16 x 16` grid with Rec. 709 weights, adapts temporally (`ToneMapeDelay = 0.075`), and evaluates a 4-key piecewise-linear EV curve with separate exterior and cockpit tables (the cockpit table holds `-0.40 EV` across `9..50` so the dark dash does not blow out the windshield). Bloom runs a bright-pass with temporal persistence and builds a 5-level separable Gaussian pyramid summed with per-zone weights (`Weight0..Weight4`), while `<lightrays>` in `TimeOfDay.xml` adds a two-pass (`8 x 8` = `64` effective taps) screen-space radial sun shaft pass before tone mapping.

The final composite runs in a fixed six-step order: linear scene plus bloom, `exp2(ev_total)` exposure and Uncharted 2 / Hable filmic tone mapping (day `W = 1.0` to night `W = 11.0`), trilinear `16 x 16 x 16` 3D colour-grading LUT lookup at `clamp(c, 0, 1) * (15/16) + (1/32)` blended from `dynamicpost.zip` day/night LUTs by `DayColorGradeAmount`/`NightColorGradeAmount` (fading to identity during golden hour) across `PostProcessingZones_Safe.xml`'s 16 regions (`LerpTime` `15..30 s`), a rotated elliptical vignette in gamma-2 space, a 3x4 `colorTransform` desaturation/brightness/contrast matrix, and final `sqrt` display gamma encode ([SKY_AND_TOD.md](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/specs/SKY_AND_TOD.md#5-hdr-encoding-and-post-processing-pipeline-closes-q42)). Every post group changes the frame, so none of it is dead work.

{{findings:rendering/Post effects}}

## Render scenarios

How much the game draws is data: `media/renderscenarios.zip` holds one XML file per situation (free roam, race, photo mode, menus), each a list of `DynamicRenderSettings` controls such as `FrameRate`, `TilingScenario`, car LOD distances, crowds and particles. The game parses every file at boot into its own object and pushes the active one to the render thread. The level-of-detail keys are covered on [World and tracks](game-world.md#render-scenarios-and-car-level-of-detail), where most turned out not to change what is drawn.

{{findings:rendering/Render scenarios}}

## D3D inside the game

The D3D runtime's own functions (command buffer execution, the ring writer, resolves, gamma, the swap and the fences) are linked into the executable and run as guest code. The present path waits for the previous frame's fence, so the game runs at most one frame ahead of the GPU ([Threads and frame loop](game-threads.md#present-and-fences)).

{{findings:rendering/D3D inside the game}}

## Shaders, textures and models

The game's shaders are compiled Xenos microcode, in `media/shaders/**/*.fxobj` and inside `default.xex`; a few are generated at run time. No resolve writes a block-compressed format, and texture assets are mostly DXT.

{{findings:rendering/Shaders, textures and models}}

## Light glows

Vehicle lighting drives ten logical channels uploaded per car in `dynamicLightsAmount`, `dynamicLights2`, and `dynamicLights3`. Brake lamps light when both processed brake and driver service-brake input exceed `0.0` (handbrake is separate and does not light brake lamps), with a `15`-tick anti-flicker hold latch for AI vehicles; reverse lights only in gear `0`; indicators blink on a `0.36 s` on / `0.33 s` off cadence while mode-active flags suppress shared brake filaments; automatic headlamps engage before `08:10` or after `18:50` with a `5 %`-per-tick staggered switch and pop-up pod suppression while `lightsdown_to_lightsup` progress is `< 1.0`; DRLs stay on unless a `drlwhiteswitch` technique attenuates by `1 - HeadLightAmount`. Only inner reflector/bulb techniques read these vectors; outer covers (`detail_glass_*`, `reflector`, `head_light`) remain passive. Exterior `.carbin` headers also carry 32-byte lamp points (`3,299` across `240` cars) that feed additive glow sprites (`headlight_glow_1..7.xds`) and up to `24` deferred road headlight projections (`headlight_beam_dip.xds`), while cockpit `steering_wheel`, five piecewise-calibrated analog gauges, `HeadLightAmount`-gated dial backlighting, and sliced rear-view mirror bands animate from the same car-presentation bridge ([CAR_LAMPS.md](https://github.com/arcanite24/pinyon-shift/blob/dev/docs/specs/CAR_LAMPS.md)).

Lamp, outpost and headlight glows are additive sprites that only the depth test hides behind geometry. Right after the player's car the game stamps the nearest depth over the car's stencil, so glows and smoke drawn later cannot cover it. Some lamp and headlight glows ask for an `ALWAYS` depth test and showed through the car and the terrain in the port; the host depth-tests them like the others ([#531](https://github.com/arcanite24/pinyon-shift/issues/531)).

{{findings:rendering/Light glows}}
