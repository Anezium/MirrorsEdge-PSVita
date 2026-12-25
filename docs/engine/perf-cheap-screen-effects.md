---
title: Glare, sun haze, hits, taser and speed blur have a cheap way
kind: perf
scope: engine
status: host-proven
commits: [d859a245, 6d5ac4a8, e24df15e, ddbf570a]
files: [src/vita/render_cheap.cpp, src/vita/render_cheap_grade.cpp, src/vita/added_light.h, src/vita/speed_mesh.h, tools/me_path_view.cpp]
games: [Mirror's Edge]
---
## Problem
These effects follow the PC, but each one costs too much of the frame to stay on, so they are off.

## Cause
They do their work once per pixel of the display or of a picture of 240x136, and the last pass scales the colour again.

## Change
`effects_cheap.flag` draws each effect that is on in a cheaper way. The flags of the effects stay as they are.

- **Haze:** a mesh over the screen carries the slow terms; the pixel only reads the depth and mixes.
- **Glare:** gathered into a picture of 120x68, and blurred both ways at once with five reads.
- **Hit, taser:** the last pass reads the table of 256 levels. The blur of a hit is one small picture. The clouds that tear the
  picture for a taser are put in a small picture first.
- **Speed blur:** a ring of the mesh takes as many reads as its line is long, one in the middle of the screen.

## Why it is safe
Without the flag none of the programs is loaded and no memory is taken. If one part fails, the full way stays. A fade, the
picture of a death and a scene of another size than the display keep the full way.

## Proof
Host, 5 real views of chapter 1 (packages E0, E2, E6, E8), cheap against full, in steps of 255:

| Effect | Mean, worst view | 1 value in 1000 is over | Largest |
|---|---|---|---|
| Haze and glare | .22 | 13 | 29 |
| Hit: grey, red, melee, fall | .013 | 1 | 1 |
| Blur of a hit | 2.2 | 40 | 66 |
| Taser | .86 | 70 | 194 |
| Speed blur, full | .16 | 13 | 117 |
| Speed blur, weak (.2) | .35 | 33 | 83 |

The large values are thin edges that land a pixel aside; there the effect itself changes the picture by up to 250. Against the
way of the PC the cheap way is at most .4 further away in the mean than the full one.
All 20 programs come from the compiler of the console. The renderer passes the syntax check of the console compiler.

## Gain
- Host: not a matter of the host; computed from the programs, .13 ms for one instruction or read on 960x544. Glare and haze
  together about .5 ms, against about 1.4 ms. A hit at most .4 ms, .9 ms with its blur. A taser about 1.8 ms while it lasts.
- Vita: not measured. The store of the depth (`keep_depth.flag`) comes on top.

## Limits and reuse
Not seen on a console yet. The near focus of the lens has no cheap way and stays off. Any UE3 game with these effects can use it.
