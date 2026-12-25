---
title: Runner Vision colours skinned bodies too
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [b8fbe627]
files: [src/core/material.cpp, src/core/me_runner_vision.cpp, src/vita/alice_file.h, src/vita/me_sp01_vita.cpp, src/vita/render.cpp, tools/me_cook_characters.cpp]
games: [Mirror's Edge]
---
## Problem
The skids of the news helicopter are red on the PC when she runs at it to jump. In ours they stayed white.

## Cause
The game computed the strength for the helicopter actor, but only level surfaces read it. The material of the skids,
`MI_Outside_NewsChopper_LOI`, sets the static switch `LOIonoff` to its other side: there the graph is
lerp(paint, paint x `LOI_Color`, `LOI_Strength`).

## Change
- `me_loi_tint` reads that switch of the material instance and the colour. The cook of the characters writes both into the flags of the
  material: bit `kMeLoiTint` and the colour, 8 bits per channel.
- Each row of a skinned body takes the strength of its actor (`MeRunnerVision::strength_of`) when a material of its mesh has the flag.
- The renderer multiplies the tint by 1 + (colour - 1) x strength.

## Why it is safe
A material without the flag multiplies by one. No new program, no new texture, no new draw. The strength is looked up only for a visible
body with such a material: in chapters 0 to 2 that is one helicopter.

## Proof
- Cook of the Edge characters: `LOI tint 1,0,0` for `MI_Outside_NewsChopper_LOI` alone, all three levels of detail.
- `me_loi_tint_goes_from_the_paint_to_the_colour`.
- `me_sp01_vita_stair_handoff_to_prologue_completion` plays the end of the prologue with that cook: when she hangs at the helicopter the red
  of its row is 1 and equals the strength of the actor.

## Limits and reuse
The characters of The Edge must be cooked again; an old file keeps white skids. The graph also adds a glow of a tenth of the paint times the
strength, which is not drawn. Not seen on a console yet.
