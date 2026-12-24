---
title: Every effect of the HUD moves in one tick, as on the PC
kind: rule
scope: game
status: host-proven
commits: [61e2657b]
files: [src/core/me_hud_effects.cpp, src/core/me_player.cpp, src/core/me_fade.cpp, src/core/me_fade.h]
games: [Mirror's Edge]
---
## Problem
Only the impact, the saturation and the charge of the slowed time moved. The colours that she loses with her health, the
focus that a hit takes away and the picture of the slowed time stood still.

## Cause
The tick of the effect manager (0x01265490) was written in part.

## Change
`me_step_hud_effects` is the whole tick: the death (0x01262080), the blur of a hit (0x01261e00), the impacts
(0x01262030), the health (0x01261be0) and the slowed time (0x01264300, 0x01262ca0). The death now follows
`bEnableDeathEffect`, the switch that the PC reads, in place of `bFadeInDeathEffect`.

This changes the values of the game, and it was not played yet.

## Why it is safe
It writes the numbers of the effects and of their materials. The renderer draws what it drew before.

## Proof
0x01265490 with all that it calls, against ours (`hud_effects` in `tools/pc_function_bench`): 7,305 inputs, same, bit for
bit, 102 of 134 branches.

## Limits and reuse
The sparks of a hit in front of the camera (0x01262260) are left out: ours makes none. Bench only, no picture was
compared, and several of these effects have no drawing yet. Cost: some reads of fields each tick, not measured.
