---
title: Give a moving mesh the lights of its channels at cook time
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [3a3f2750]
files: [tools/me_mover_light.h, tools/me_sp01_cook.cpp, tools/me_lightmaps.h]
games: [Mirror's Edge]
---
## Problem
Doors, lifts, cars and cameras were drawn at full brightness: a white door shone in a dark corridor.

## Cause
A mesh that moves has no light map. The PC lights it while it runs, and we had no such light.

## Change
The cook adds the lights the level places and writes the sum on the vertices, through the existing vertex light path. No
new shader and no work for the console.

| Question | Answer of the original engine |
|---|---|
| Which light meets which mesh? | a common lighting channel; the art gives a door a channel and two lights of its own |
| With a light environment (`bEnabled`) | `CompositeDynamic` stands for `Dynamic`; strength and direction are taken once, at the middle of the actor, and a wall in between hides the light |
| Without one | plain channels, and each point is lit by itself |
| Strength | `(1 - d^2 / r^2) ^ falloff`, cone squared for a spot, times colour (sRGB) and brightness |
| Sky light | upper and lower colour, mixed by the height of the normal |

`movers.tsv` and `lights.tsv` beside the scene list each mesh, its light and the lights.

## Why it is safe
Only meshes that move, have no light map and use an opaque or masked material change. Shapes, textures and draws stay.

## Proof
Unit test `me_transfer_moving_door_is_lit_by_its_own_channel`. Captures of the PC game, see the numbers in
[tools/image_check](../../tools/image_check/README.md).

## Limits and reuse
- The light is the one of the place where the level puts the mesh. A car that drives from shade to sun keeps its shade.
- Lights switched by a script are read as the level stores them.
- The lift doors of Flight (`M_ElevatorFrame_01`) come out brighter than on the PC. The cause is not known.
- The 10% of bounced light of the PC light environment is left out.
