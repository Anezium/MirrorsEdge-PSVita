---
title: The haze toward the sun is drawn, behind a key
kind: rule
scope: engine
status: host-proven
commits: [45e46a7d, fcfaee2e]
files: [src/vita/added_light.h, src/vita/render_light.cpp, src/vita/render.cpp, src/vita/post_lut.h, shaders/sun_haze_f.cg, shaders/grade_light_f.cg]
games: [Mirror's Edge]
---
## Problem
Toward the sun the PC fills the air with light. Our picture stayed clear.

## Cause
[The values](rule-haze-and-speed-blur-values.md) were there, no pass drew them.

## Change
`sun_haze.flag` turns it on; it is off by default. The haze (pixel shader of 0x012cd960) goes into a picture of 240x136 that
holds the square root of the light to add. The colour table gets a second side for that light, so the last pass adds it in
linear light with one more read. The exposure measures the scene with this light, as the PC measures after its haze.

A camera that sees no haze runs the old pass. The depth is kept only in the frames that need it.

## Why it is safe
Off, no memory is taken, and the programs, the table and the exposure are the ones of before. If the console refuses the
memory or a program, the game goes on without the haze and the log says so.

## Proof
Against pictures of the PC, where the haze falls, of 255 (host): 21.7 to 4.2, 24.7 to 12.3, 34.4 to 15.9, 23.5 to 16.1.
The small picture and the table against the exact formula, 38 pictures: 0.51 of 255. `me_transfer_added_light_*` hold the
formula, the table without light and the exposure. The four programs compile with the compiler of the console.

## Limits and reuse
Not run on a console. Cost, COMPUTED from 43 instructions on 1/16 of the screen, 2 more instructions and a read in the last pass: 0.75 ms, without
the write of the depth. Memory: 256 KB. The scene must be a multiple of 32 pixels both ways.
