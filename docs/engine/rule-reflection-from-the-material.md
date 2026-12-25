---
title: A surface shows a real reflection, from a picture that its own material makes
kind: rule
scope: engine
status: proposed
commits: [4494c76b6]
files: [tools/me_mirror_cook.h, tools/me_mirror_pack.cpp, tools/me_sp01_cook.cpp, tools/me_mirror_rows.h, tools/me_stream_pack.cpp, src/vita/mirror_file.h, src/vita/scene_batch.cpp, src/vita/render_mirror.cpp, shaders/tex_mirror_f.cg]
games: [Mirror's Edge]
---
## Problem
Glass, metal and gold facades showed one flat colour. On the PC they show the sky and trees, and change when the player moves.

## Cause
The cook put the mean of the cube picture into the picture of the surface. The part that depends on the view was not drawn.

## Change
- The PC reads the cube in the frame of the surface, not of the world (READ). A flat surface therefore sees only the half of the cube in
  front of it, and this half fits one square picture (`mirror_place`).
- That picture does not hold the light of the cube. It holds what the material makes of it: the cook runs the program of the material at
  64 places for each direction and takes their mean. Any power, tint, desaturation or Fresnel term of the graph is then in the picture, and
  the pixel program does not know of them.
- One line per channel says how much of it a place shows: `colour + (at + by * colour) * (light - mean)`. The picture of the surface
  already holds the mean, so with the switch off nothing changes.
- `levels.mirror` stands beside the level pack: pictures and looks. `reflections.flag` turns it on.
- The frame of a vertex (normal, tangent, side) is one turn in 4 bytes. The tangent is needed even without a normal map: the PC reads the
  cube in this frame, so without it the picture would be turned at random.
- The frame takes no memory. A vertex held its place in the light map as two floats. Two numbers of 16 bits do the same (`small_light_place`),
  and the frame stands in the 4 bytes that this sets free. Such a pack is version 4 and is only made of scenes cooked with `--mirrors`;
  versions 1 to 3 are drawn as before. Each level so brings its frames when it is loaded.
- The cook writes the frames into the scenes, where the normal of a surface with a light map was always 0.

A first form kept the cube in the picture and one share for the Fresnel term, power 5. The gold tower of Flight showed why that is not
enough: its material squares the light, makes it 60 % grey and the result 25 % grey (READ), so the tower was too red. Of 44 materials with
a Fresnel term in one zone, two have the power 5 (MEASURED).

## Why it is safe
- Off by default. Without `--mirrors` the scenes and the level pack do not change.
- In 11 scenes of Flight and The Edge all 6,185,154 places in a light map lie between .0014 and .9986. The error of 16 bits is .016 of a
  texel on a page of 2048 (MEASURED).
- `levels.mirror` is refused when it is of other scenes, and no number in it can lead the GPU out of its block.

## Proof
Not finished: unit tests `me_mirror_` green (6), no picture of this form yet, no console figure.

## Limits and reuse
- The normal map does not bend the reflection.
- A pane keeps its opacity from every angle.
- The opacity of a pane is the one of the picture. The PC mixes light, the console the encoded frame; that is another change, with a switch
  of its own (`ME_PANES` in the host view measures it).
- A material with two cubes gets the light of the first in both.
- Movers, decals, cut-out, vertex-lit and lamp-lit surfaces keep the mean.
- Any engine whose materials add a cube picture can use it: the cook only needs to run the material for a given light and angle.
