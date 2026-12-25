---
title: The city behind the menu shows the chosen chapter in red, and its water has light and waves
kind: rule
scope: engine
status: host-proven
commits: [cb2ae73e, d15310f4, 593e1566, 5a108e57, af27909e]
files: [tools/me_material_states.h, tools/me_diffuse_material.h, tools/me_waves_material.h, tools/me_sp01_cook.cpp, src/core/me_waves.h, src/vita/me_title_city.cpp, src/vita/render.cpp, shaders/tex_waves_f.cg, tests/unit/test_me_waves.cpp]
games: [Mirror's Edge]
---
## Problem
In the city behind the menu the building of the chosen chapter stayed white, the water was black and nothing moved on it.

## Cause
- The map gives the material and the value of a building to one shared action through variables. The cook only followed a material
  that the action names itself, so it baked no red look.
- The water shows a picture that the PC draws from below while the game runs. We have no such picture.
- The waves are two copies of one picture that slide and are multiplied. No shader of ours did that.

## Change
- The cook follows the material and the value through the variables, also from outside the sequence. The title picks the look of each
  material as a level does ([looks](rule-material-looks.md)).
- In a map behind a menu, one colour stands for the picture from below: the mean light of the sky of that map. The water fades into it
  as its graph says.
- `waves::match` reads the graph of a material. If its opacity is the product of two reads of one picture, each with its own tiles and speed, the
  cook stores the picture once and writes the numbers behind the name, `<path>@pan:<first>;<second>`. The shader
  `tex_waves_f` reads the picture twice.

## Why it is safe
- `match` tries the formula against the whole graph on 64 random places and times, and refuses what differs. Then the material
  cooks as before.
- The colour of the sky is only used with `--backdrop`. The materials of the chapters do not change.
- The place of a copy stays under one picture, so it keeps its precision after hours.

## Proof
- `me_waves_match_and_survive_the_name`, `me_waves_refuse_another_graph`, `me_waves_keep_their_place_after_hours`.
- MEASURED on the host: 45 draws as before, 107 materials with the looks, 1 additive one, 13.2 MB for the city.
- MEASURED on the host, a walk through the chapters of the title with a save (26510c15): the parameter `Selected` is 1 for
  `MI_SP00_01` alone when the page opens, and for `MI_SP01a_01` alone after one step to the right. The picture was not looked at.

## Gain
A look costs video memory only. The waves are one more read of a texture on the water. Nothing was measured on the console.

## Limits and reuse
- The water shows no buildings upside down: the colour is the same everywhere. The real picture costs a second drawing of the city, to be decided after a
  measure on the console.
- The menus need a new cook of `menus/city`. An older one keeps the old city.
