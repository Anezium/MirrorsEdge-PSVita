---
title: The fade of the camera is a part of the colour table, and costs the GPU nothing
kind: rule
scope: engine
status: host-proven
commits: [c0ad98fc]
files: [src/vita/post_lut.h, src/vita/render.h, src/core/me_world.cpp]
games: [Mirror's Edge]
---
## Problem
The world gives the fade of the camera (`rule-scene-camera-fade`), and no code drew it. The end of the canals and the end
of the convoy chase showed the scene where the PC shows a black picture.

## Cause
A black sheet over the finished picture is not what the PC does. The PC mixes the fade in its tone mapping (0x012d64e0,
colour from 0x00b40670): `saturate(L (1 - amount) + FadeColor / 255 amount)` on the linear light, after the levels, before
the display gamma and the colour curves. A sheet would darken the middle tones too fast.

## Change
- `PostLut::rebuild_me` mixes the fade at that place in the colour table that each pixel already reads.
- The PC cuts at white after the mix, so a light at twice white is still white in a half fade to black. The table now
  holds more light during a fade: the scene is stored lower by `1 / (1 - amount)`, 16 times at most. The table then
  multiplies by `1 - amount`, so no step is lost in the dark.
- A fade makes a new table in each frame. Above entry 256 it computes every eighth entry and fills the others by lines, but where
  a channel gets cut at black or at white.

## Why it is safe
At amount 0 the table is the same, bit for bit, and no code of the frame changes. The table is replaced after
`sceGxmFinish`, as for each change of the exposure or of the volume.

## Proof
`me_transfer_camera_fade_is_in_the_colour_table`: three colours, seven amounts and 2001 lights up to the most that the
table holds, against the formula of the PC: 0.46 of 255 at most up to 90 %, as
without a fade, and 1.05 at 97 % black. Without a fade: the same bytes.

## Cost
GPU: none. CPU: none without a fade. During a fade, one table in each frame: about 740 entries of 4096. The time on the console
is not measured.

## Limits and reuse
Any game whose PC program fades in the tone mapping can use it. The wound, the taser and the flash are drawn on the
display colours after the table, as on the PC. The picture is not compared with a capture of the PC, and not played.
