---
title: A lamp that a scene switches, moves or fades lights the walls around it
kind: rule
scope: engine
status: host-proven
commits: [408b3907, b5831ace, 113fe35a, f14a0888, 1bcd225d, 2c21c2af]
files: [src/core/me_scene_lamps.cpp, src/core/me_light.h, src/vita/lamp_light.h, src/vita/render.cpp, src/vita/scene_lod_stream.cpp, src/vita/scene_file.h, tools/me_sp01_cook.cpp, tools/scene_lod_cook.h, shaders/tex_lit_lamp_f.cg, shaders/tex_lit_lamp_srgb_f.cg, shaders/tex_vc_lamp_f.cg, shaders/tex_lit_lamp_v.cg, shaders/tex_vc_lamp_v.cg, tools/me_diffuse_material.h, src/vita/surface_effect.h, shaders/tex_emission_v.cg, shaders/tex_emission_f.cg]
games: [Mirror's Edge]
---
## Problem
102 placed lamps of the campaign are switched, moved or faded by a scene or a script: flashes of explosions, torches of
policemen, sparks, the lamps and the windows of a train, a turning warning light. 45 of them light walls. In ours the walls
kept their baked light. Four more never change, and were missing too.

## Cause
The PC never bakes a `PointLightMovable` or a `SpotLightMovable`: it draws each surface in reach once more for each lamp. The
core has held the live values since `rule-scene-component-material-tracks`; nothing read them.

## Change
- `MeSceneLamps`: the movable lamps of the loaded levels. Once for each picture it gives the ones that shine, as values:
  place, direction, colour times brightness, reach, fall, cone, lighting channels.
- Each opaque draw that stands still gets the strongest lamp in reach. The box of its group is asked first, then the box of
  each cluster that shows, because a group can hold one material all over a level. A lamp that adds less than 2/1023 is left out.
- Such a draw has its own programs. The lamp is added to the baked light before the curve of the picture, so the sum is made
  in linear light. The normal is the slope of the surface from one pixel to the next: the vertices do not change.
- The cook writes the lighting channels of a mesh in the flags of its draws when they are not those of a common wall
  (`kSceneOwnChannels`). Two meshes of one material with other channels do not share a group. In the 20 zones
  of Flight and chapter 2 that makes 0 or 1 more group for a zone. Levels cooked before have no such bit: common walls only.
- `scene_lamps.flag` turns on the programs for stationary walls.
- An opaque moving mesh whose material fades its own emission with clip Z uses the live list by default.
  This path keeps the two UV sets and evaluates both sides of the lighting equation in linear light.
  The material compiler follows the pins of the lerp to zero and reads the instance's slope.
  The cook stores that slope, the product mode, image indices and gains in `@emit1`. The last eight
  vertex bytes carry RGB light (U8N), one byte of padding and a second half2 UV. A level remaps the
  additional image indices with the base image. The vertex program applies the live mover matrix
  before the fragment program measures the direction and distance to each matching lamp.
  A new cook and the matching renderer must be deployed together.
- `scene_lamps_turned.flag` turns the lines of the screen over. The slope from one line to the next has a sign that no test on
  a computer can tell: if the lamps light the back of things in the first picture of a console, this flag is the answer.

## Why it is safe
A picture where no lamp shines has the draws, the order and the programs of before. A surface without baked light (a screen, a
sky) gets no lamp.

### Cost
Instructions for one pixel, from the compiler of the console:

| Surface | Usual program | With a lamp |
|---|---:|---:|
| light map | 33 (13 with `scene_half.flag`) | 39 |
| light map, sRGB image | 33 (21) | 45 |
| vertex light | 6 | 44 |

The new programs count in half, the usual one does not; this is why the first two rows are close. Not measured on a console.

## Proof
- `me_material_emission_fades_with_clip_z` checks the graph that lost EmissiveColor at cook time.
  `me_material_emission_survives_scene_slots_and_switches_off_on_unload` checks the UV layer indices,
  three product modes and invalid records. `me_path_view_moving_lamps_add_to_a_fading_surface_only_on_their_channels`
  compares two lamps at different positions with a direct calculation.
- `me_scene_lamps_follow_their_scenes`: five maps of the PC (train, fan, boss, flash of a barrel, helicopter), each scene
  played for 60 steps; place, reach, colour, strength and cone of the list against the actors: 0 wrong. A program that keeps
  the strength of the load is red with 7,228. So a scene that writes `Brightness`, `LightColor` or `Radius` needs no call of
  `UpdateColorAndBrightness` (PC 0x00ed97c0): the list reads the values once for each picture.
- `me_lamp_program_gives_the_light_of_the_pc`: worst difference 0.000008 of 10 over 40,000 points.
- The text of the three programs, run on a computer in the half precision of the console against the formula of the PC:
  1.8 million values, mean difference 0.04 of 255, 1,902 values more than one step. With the two slopes exchanged: 793,000.
- `me_lighting_channels_of_a_mesh_reach_its_group`: red when the group forgets the channels.
- No picture of a console, no time of a console.

## Limits and reuse
- The moving emission program has space for nine live lamps per channel intersection. The window
  projection material and shadows are outside this calculation. Its GXP has 132 primary instructions
  including the lamp loop. Hardware timing and the sign of the derivatives still need a console check.
- For stationary walls, one lamp for a draw. Where two lamps overlap, the weaker one is missing, and the change shows at the border of two draws.
- No shadow: a flash can shine through a thin wall onto the front of the next one.
- Masked and blended surfaces and other moving materials get no lamp here. People and moving things: the grid of `me/character-light`.
- Rejected, a second baked layer: the reach of these lamps changes, torches move.
- Rejected, a bake of the four steady lamps: zones share the bytes of a level, and the lamps are missing in some zones of the
  walls they light. Only 795 of 1,892 and 2 of 106 meshes could take it.
- Fall and cone at the vertices would save 10 instructions, on meshes finer than about a quarter of the reach.
