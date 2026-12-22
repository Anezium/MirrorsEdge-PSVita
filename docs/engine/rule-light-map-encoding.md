---
title: How the two games store directional light maps
kind: rule
scope: engine
status: host-proven
commits: [aa7660c1, 1b0d4e95, 96620cff, dac2f28e]
files: [tools/me_lightmaps.h, src/host/irradiance_bake.cpp, src/vita/lightmap_math.h]
games: [Alice, Mirror's Edge]
---
## Problem
Walls in shade received three to six times too much light, while bright walls looked right.

## Cause
A UE3 light map is not one colour picture. It is several planes with a scale each, and the encoding changes with the
game. The shader code alone is not enough: the texture sampler may decode sRGB by itself.

## Change
| | Alice (Xbox 360) | Mirror's Edge (PC) |
|---|---|---|
| Planes | average colour, and three intensities, one per direction | three colours, one per direction |
| Encoding | linear (`SRGB` false) | sRGB, decoded by the sampler |
| Light on vertices | not covered here | packed colours, power 2.2 in the vertex shader |

For a flat normal, each of the three directions has a weight of 1/3. For Alice the light is colour x (sum of the three
intensities x scale / 3); for Mirror's Edge it is the sum of the three planes / 3. The cook computes this and stores one
light map in `RGB9E5` (high range, 4 bytes per texel), so the console reads one texture instead of three.

## Why it is safe
Scales are kept as exact floats for each chart. Sums are done after decoding, in linear light.

## Proof
Alice: shaders captured from the recompiled game. Mirror's Edge: state of the samplers in the running PC game, sRGB on
in all 2,844 light map bindings of five frames (96620cff).

## Limits and reuse
Normal maps are lost: the picture is exact only for a flat normal. For a new game, read the sampler state in the running
game first. Detail: [LIGHTING.md](../LIGHTING.md).
A mesh can tile its light channel and read far outside its own chart: `S_SP09_ElevatorTower_02`
covers 8 by 35 charts. The cook keeps all of it with fewer texels (`ChartAxis`, unit test
`me_transfer_light_chart_axis_keeps_every_sampled_texel`). It wraps there, the default texture
address; the result was not compared with the PC game.
