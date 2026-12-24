---
title: The effects of a hit on the screen, their strength tick by tick
kind: rule
scope: mirrors-edge
status: values only, not drawn, and no hit starts them yet
commits: []
files: [src/core/me_hud_effects.cpp, src/core/me_fade.h, src/core/me_player.cpp]
games: [Mirror's Edge]
---

## Problem
When she is hit, the PC game shows a material over the picture: blood, a taser, a fall, a blow, a flash grenade, a
loss of colour. The classes `TdHudEffect` and its children start such an effect and move its strength each tick. Ours
did nothing: `DisplayHit` only noted the time.

## Cause
The slots 0x114 (start) and 0x118 (tick) of these classes are native code of the executable, without a script to run.

## Change
`me_hud_effects.cpp` holds one envelope (up, hold, down, on a cubic with zero tangents) and what each class adds to it:
the taser and the fall have a second envelope, the grenade a heavy one that is added to the first, the reaction time one
that starts from zero, the saturation one that goes down from its last value. `me_tick_hud` moves the effects in the
same places as the PC manager (0x01262030, 0x01264300, 0x01265490).

## Why it is safe
An effect runs only when `bEnablePPEffect` is set, and the script clears it when the post process chain does not hold
the effect. Our chain holds the death and the fade only, so in the game nothing changes. The reaction time does not ask
for that flag: after a charge its timers now count down and `bIsActive` is cleared at the end, as on the PC.

## Proof
Function bench against MirrorsEdge.exe, 4000 inputs for each of eleven functions, same bit for bit, every branch of
the PC functions taken: 0x01262a60, 0x01262ab0, 0x01262f80, 0x01263020, 0x01263220, 0x012632e0, 0x012634b0,
0x01263530, 0x012648b0, 0x01262db0, 0x01263760. The writes into the material (which parameter, which value, how many)
are compared too. Not measured on the console.

## Limits and reuse
Three things are missing before the player sees them: `DisplayHit` (0x01264410), which chooses and starts an effect;
the effects in our post process chain; and their materials in the colour pass. Each drawn effect costs GPU time that
has to be measured. The envelope is generic: a game with the same fade, hold and fade rule can take it.
