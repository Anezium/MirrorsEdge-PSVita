---
title: Bake each look that a material can take in the game
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [3b9ecbc4]
files: [src/core/me_material_params.h, src/core/natives_engine.cpp, src/vita/me_scene_material.h, src/vita/render.cpp, tools/me_material_states.h, tools/me_diffuse_material.h, tools/me_sp01_cook.cpp]
games: [Mirror's Edge]
---
## Problem
Flight, the first lift. The button that calls the lift was a very dark red. Neither button lit up when
the player pressed it.

## Cause
The cook evaluates the graph of a material once and stores one image. Two inputs of the graph change
in the game:
- `LOI_Strength`, the paint of Runner Vision. The button glows in
  `lerp(DiffuseColor, LOI_Color, LOI_Strength)`. The image had the green of `DiffuseColor`, and the
  renderer multiplied it by the red of `LOI_Color`. Green times red is almost black.
- `LightSingle` and `LightUp`, that `SeqAct_SetMatInstScalarParam` sets when the button is pressed. The
  runtime wrote the value in the instance and nothing read it.

## Change
The cook bakes the other looks of such a material next to the authored one: one for each value that the
Kismet of the loaded maps can set, and one with the paint when the surface glows. They are materials
that no draw uses, named `<path>@<slot>:LOI,<parameter>=<value>/<authored>`. The runtime keeps the
scalars that Kismet and script set (`MeMaterialParams`). Each frame `MeMaterialStates` picks the
nearest look, and the renderer draws with it.

## Why it is safe
All looks of a surface share the light map and the vertices, so they are baked with one emission (the
largest one) and must repeat in the same way. A look that does not fit is dropped with a diagnostic,
and the material stays as it was. A plain surface keeps the paint as a tint. A material without such an
input cooks to the same bytes. Older cooks have no such names and draw as before.

## Proof
- PC pictures of the first lift: the call button is bright red (248, 13, 11) before the press, just
  after and 2.9 s after. The arrow of the inside panel is blue and gets brighter after the press. It does
  not turn red.
- `me_material_states_retail_lift_buttons`: glow of the retail graphs for each look.
- `me_material_states_follow_the_parameters_and_the_paint`, `me_flight_lift_buttons_light_up`.
- Cook of the zone of the first lift, with the tone curve of the PC: the call button goes from (44, 0, 0)
  to (228, 1, 0).

## Limits and reuse
Needs a new cook. The paint of a glowing surface changes in one step at half strength instead of a
fade. A material with more than eight looks keeps the authored one. Vector parameters are not covered. When
`LightSingle` returns to 0, two seconds after the press, our call button gets darker (158 of 255); the PC
picture 2.9 s after the press does not show that. The reason is not known.
