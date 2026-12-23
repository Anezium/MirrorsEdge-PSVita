---
title: One function replaces the materials, for a whole zone and for streamed levels
kind: rule
scope: engine
status: host-proven
commits: [bf0bd670, 6a7cc723]
files: [tools/scene_chunk_cook.h, src/vita/scene_materials.h, src/vita/render.cpp, src/vita/render.h, src/vita/scene_app.cpp, src/vita/level_resident.cpp, src/vita/me_scene_material.h]
games: [Mirror's Edge]
---
## Problem
Flight, streamed build 462a0b34 on the Vita. The scenery had no base texture: sky, doors, windows and walls
were flat grey or white, only the light maps showed. Characters were right. The route passed, and so did
every host test, because none of them runs the Vita renderer.

## Cause
Two functions put a scene on screen: `upload_scene` for a whole zone, `bind_levels` for streamed levels. The
table of looks (3b9ecbc4) was filled in the first one only. With streaming it stayed empty, so no draw found
its material. The textures were in memory all along.

These things depended on the materials and were set for a whole zone only:

| What | Effect with streaming |
|---|---|
| Table of looks | no material for any draw of the scenery |
| Shaders of light beams and added light | never made |
| Check that the vertex light program exists | not done |
| `MeMaterialStates` in `scene_app.cpp` | built from the empty first scene: lift buttons never change |

A fifth fault is hidden behind the first. A look names the slot of its material, `<path>@<slot>:...`, in the
scene of its own level. `Resident::assemble` puts the levels one after the other and moved every index except
that one, so a look could belong to the wrong material.

A sixth one is in the cook. `Extract::append` copies the materials that a draw names, and no draw names a look, so
the level pack had none: the buttons of the lifts could not turn red or light up.

## Change
- `Extract::append` takes the looks along with their material, under its new slot. This needs a new level pack.
- `SceneMaterials` owns the materials and their looks. `reset()` is the only way to replace them.
- `Renderer::use_materials` calls it, checks the vertex light program and makes the shaders. Both paths call it.
- `begin_levels` makes the haze and beam shaders while the game loads, so a level never reads them in play.
- The states of the materials are rebuilt with each publication, beside the Runner Vision ones.
- `assemble` moves the slot in the name of a look, and `MeMaterialStates` drops a look whose slot holds another path.

## Why it is safe
A whole zone runs the same steps in the same order. Only names change in `assemble`, not the cooked data.

## Proof
Unit tests `me_scene_materials_replaced_by_a_level_are_all_shown`,
`me_material_states_refuse_a_look_of_another_material`, `scene_chunk_keeps_the_looks_of_a_material`, and `level_resident_flight_three_runs_and_continue`
on the real pack: each look names its own material at every publication, and the lift buttons are there.

The renderer counts the visible draws without a material, and those whose material names an image that is not
in memory. The boot log gets one `scene_materials zone=` line per publication and one `LACK` line for the first
fault. `tools/scene_materials_check.py` refuses a log with a count above zero, or without these lines.

## Gain
Not a gain: the picture. The render time of the grey picture cannot be compared with anything.

## Limits and reuse
A material cooked without an image is not counted: that is the work of `me_image_check`. The count does not see
an image with wrong contents. Compare the film with a good one for that.
