---
title: What the console gets of a particle material, one picture and a line of numbers
kind: format
scope: game
status: host-proven
commits: [SHA]
files: [src/core/particle_look.h, src/core/particle_look.cpp, tools/me_cook_particles.cpp, tools/me_particle_material.h, shaders/particle_look_f.cg, src/vita/particle_render.cpp]
games: [Mirror's Edge]
---
## Problem
No particle of Mirror's Edge was drawn. A material of the PC is a graph of up to 100 operations, too much for a pixel that several
sprites cover.

## Cause
The old cook knew only the materials of Alice.

## Change
`me_cook_particles <plain> <game> <out>` asks each graph for its colour and opacity under many particle colours, and with many lights
behind it. It chooses the simplest look that follows, then measures the rest of the difference in codes of the frame.

| File | Holds |
|---|---|
| `looks.tsv` | first line `looks 3`, then one material for each line: path, picture, blend, how the alpha fades it, factors of the picture and of the light behind, moments, soft distance, fade towards the side, two sides |
| `shapes.tsv` | first line `shapes 2`, then one mesh for each line: path, its own material, corners with place, place in the picture and normal |
| `textures/pNNN.vtex` | BC3. The colour is the square root of the light |
| `left.tsv` | each material that is not drawn, with its reason and one effect that uses it |

- A picture that moves is cooked as 4 x 4 moments. The console mixes two of them.
- A mesh that the PC thins towards its side has `rim`: opacity x (1 - rim x (1 - n.v)^power), for each corner.
- A triangle that faces away is left out unless the material is `TwoSided`.
- `core/particle_look.h` has the reference of the shader, `shade`.

## Why it is safe
Without `particles.flag` the list is not read, no effect has a picture side, and nothing is drawn. A material that the look cannot
follow (12 codes of 255 in the mean) is left out and named. It is never drawn wrongly without a word.

## Proof
RESULTS

## Limits and reuse
- `soft`, the fade in front of a surface, is in the file and not drawn: a sprite cuts a wall with a hard edge.
- Not drawn: materials that are lit, bend the light, show a reflection or depend on the place on the screen. `left.tsv` names them.
- Beams and strips have no picture yet.
