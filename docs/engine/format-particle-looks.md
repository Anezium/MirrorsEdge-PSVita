---
title: What the console gets of a particle material, one picture and a line of numbers
kind: format
scope: game
status: proposed
commits: [ff1ea1b39, fad01c37d, 1fe1f3c7a, e07de8d46, a298df2cb, 2cc01c1c3, c91c65317, c3a259ef8, 66f059db0]
files: [src/core/particle_look.h, src/core/particle_look.cpp, tools/me_cook_particles.cpp, tools/me_particle_material.h, shaders/particle_look_f.cg, src/vita/particle_render.cpp]
games: [Mirror's Edge]
---
## Problem
No particle of Mirror's Edge was drawn. A material of the PC is a graph of dozens of operations, too much for a pixel that
several sprites cover.

## Cause
The old cook knew only the materials of Alice.

## Change
`me_cook_particles <plain> <game> <out>` asks each graph for its colour and opacity under many particle colours, and with many lights
behind it. It chooses the simplest look that follows, then measures the rest of the difference in codes of the frame.

| File | Holds |
|---|---|
| `looks.tsv` | first line `looks 4`, then one material for each line: path, picture, blend, how the alpha fades it, factors of the picture and of the light behind, pictures on a side and seconds for each, soft distance, fade towards the side and its power, two sides, flip-book, choice by colour, fade towards the eye, beam, light towards the edge (least, power, no colour of the particle) |
| `shapes.tsv` | first line `shapes 2`, then one mesh for each line: path, its own material, corners with place, place in the picture and normal |
| `textures/pNNN.vtex` | BC3. The colour is the square root of the light |
| `left.tsv` | each material that is not drawn, with its reason and one effect that uses it |

- A picture that moves is cooked as 4 x 4 moments. The console mixes two of them.
- A mesh that the PC thins towards its side has `rim`: opacity x (1 - rim x (1 - n.v)^power), for each corner.
- A triangle that faces away is left out unless the material is `TwoSided`.
- A flip-book (birds and bats far away) is cooked as its own pictures. One takes the place of the other at once.
- The flame of every gun has four pictures. The red of a particle chooses the column and its green the row, from a half on, and its
  blue is the light. The console gets the four in one sheet and the choice for each particle.
- Smoke that thins on its way to the eye has `close`: x clamp((distance - 10) / close). A sprite has one distance, a mesh one for
  each corner.
- `steps` (2 in the column of the choice by colour): the alpha of the particle does what no rule says. The cook makes 4 x 4 pictures for
  16 steps of the root of the alpha, and each sprite mixes the two that its alpha lies between. The dust of the hands at an edge
  raises its picture to such a power.
- Cloth that shines at its edges has `edge`: light x (least + (1 - least) x (1 - n.v)^power), in the colour of each corner.
- The picture is made from the front and from afar. When another view (n.v of .8, .6, .4, or a distance of 3000, 1000, 400) is nearer to
  most of the others, it is made from there.
- A triangle of a mesh that lies in another copy of a repeated picture is moved into the first.
- A beam of light on crossed planes (the laser of the marksman) has `line`: nearer than that it is narrower, by distance / line.
  The cook measures the light over the whole width at eleven distances. It takes this only for a mesh that lies around its axis x.
- When every emitter gives a material one colour, and that colour changes the opacity, the cook measures with it and the look holds
  it (the laser has a red of 15).
- An opaque piece (paper, metal, shell cases) covers all of its shape. A material that multiplies the frame shows what is behind it
  through its picture. A lit one (leaves, cloth) stands under one light for all, .6: a choice, the PC lights each piece where it is.
  A reflection is the mean of its cube. A pulse of the time stands still.
- Pictures and meshes that the effects take from the packages of the levels are read too.
- A texture that lies on the screen while the particle flies over it (the glint of small glass) lies on the particle.
- In some the colour of a particle mixes the pictures in the channels of one texture and white is an empty one (growing sparks). All
  particles then have the first channel that shows something.
- A change with the side or the distance that no rule describes is ignored when it is at most .45 of what the particle changes at all (a choice: 1 is as
  far from the PC as not drawing it). The red dot of the laser is the worst that passes, .42.
- The batches go between the glass and the light beams, far to near, each by the middle of its emitter.
- `core/particle_look.h` has the reference of the shader, `shade`.

## Why it is safe
Without `particles.flag` the list is not read, no effect has a picture side, and nothing is drawn. A material that the look cannot
follow (12 codes of 255 in the mean, and more than .3 of what would be missing without it) is left out and named. It is never drawn wrongly without a word.

## Proof
COUNTED with all effects of the game, by the cook before the steps of the fade had their last limit (to count again): 253 materials, 218 drawn, 98 meshes, 16.4 MB of pictures. MEASURED on the host against the graph, in
codes of 255: the dust of the hands .08 in the mean half way between two steps, grey cloth .12. `particle_look_steps_of_the_console_match_the_reference`
holds the shader to one or two codes of the reference. `particle_visual` and `particle_look` check each rule of the list with numbers made
by hand.

## Limits and reuse
- `soft`, the fade in front of a surface, is in the file and not drawn: a sprite cuts a wall with a hard edge.
- Not drawn: materials that only bend the light, or that depend on the place on the screen. `left.tsv` names them. One that bends the
  light and has a colour too is drawn without the bending.
- Beam and trail emitters have no picture yet. The laser is a mesh, not one of them.
- The PC sets the clock of a flip-book back to zero at each change, so its picture stands for a whole number of frames. Ours stands
  for the seconds of the material.
