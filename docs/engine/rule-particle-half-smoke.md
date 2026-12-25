---
title: Broad smoke is drawn at half its size, one quad for the sprites that lie over each other
kind: rule
scope: engine
status: proposed
commits: []
files: [src/core/particle_half.h, src/vita/particle_render.cpp, src/vita/render.cpp, shaders/particle_smoke_f.cg, shaders/particle_smoke2_f.cg, shaders/particle_join_v.cg, shaders/particle_join_f.cg, shaders/particle_clear_f.cg]
games: [Mirror's Edge]
---
## Problem
The sprites of a smoke lie over each other, and each reads and writes the frame again. COUNTED on the host in chapter 1: 5.15
covered screens at the 95th percent of the pictures in Chase.

## Cause
The cost follows the pixels, not the sprites. Smoke has no fine detail, so a quarter of the pixels shows the same.

## Change
- A batch that covers at least an eighth of the screen is sorted from far to near and cut into parts. A part reaches at most 50
  units, or a tenth of its distance, in depth.
- Before the world, each part is drawn into a rectangle of a picture of 512 x 512, at half the size. Its colour is the light that the
  smoke adds, its alpha what the smoke takes from the frame. The sums are those of `particle_look_f`.
- In the world, one quad at the middle depth of the part puts it into the frame, at the turn that the batch has among the glass.
- A batch stays at full size when it follows the light behind it, has a cut edge, finds no room, or when the two steps together
  cost more than 0.7 of the pixels of before.

## Why it is safe
Without broad smoke in view there is no additional scene. When the picture or a program is not there, all is drawn as before.
`particles.flag` with 3 draws all at full size, to compare.

## Proof
`particle_half_size_smoke_covers_its_sprites`: each sprite is inside its rectangle, rectangles do not touch, all sprites are kept.
Not compared on the console yet.

## Gain
RESULTS

## Limits and reuse
- A wall that stands inside a part cuts it at one depth, not sprite by sprite.
- The sprites of a part are drawn from far to near, those of the PC in the order that the emitter keeps.
- The eighth, the 50 units, the tenth and the 0.7 are choices. The memory is 1 MiB of video memory, only when particles are on.
