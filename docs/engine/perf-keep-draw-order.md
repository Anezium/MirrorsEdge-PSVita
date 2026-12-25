---
title: Keep the draw list and its order while the scene shows the same things
kind: perf
scope: engine
status: host-proven
commits: [55f0b0a0, 5f95ad26]
files: [src/vita/scene_order.h, src/vita/scene_materials.h, src/vita/level_resident.h, src/vita/level_resident.cpp, src/vita/render.cpp, src/vita/me_main.cpp, src/vita/scene_app.cpp, tests/unit/test_scene_tables.cpp, tests/unit/test_level_resident.cpp]
games: [Mirror's Edge]
---
## Problem
Each frame of a streamed chapter writes the whole list of scenery draws again, reads the material of each draw and sorts them by
state of the GPU. On the console that sort takes .52 to .70 ms (trial 13).

## Cause
Nothing said whether the list was still the one of the frame before. And the key of a draw comes from its material, a large
record with names, so a frame reads hundreds of far places in memory.

## Change
`Resident::upload_changes` writes only the levels whose draws changed. It says whether each place of the list still shows the same
material, light map, mover and flags: a level of detail changes the triangles of a draw, not its place in the order.
`SceneTables::revision` grows when a look, an image, a flag, the red of a thing or the visibility of a mover changes.
`SceneOrder::keep` keeps the opaque and masked order when neither changed. Things that blend are sorted again in each frame, as
the eye moves. When the order must be made again, the key of a material comes from a short table, 8 bytes for each one, made
again only when a material changes.

`keep_order.flag` turns all this on. It is off by default. The report of a run then says how many frames kept their order.

## Why it is safe
`SceneOrder::build` is the former code of `draw_frame`, moved to a file that the host can test. A change of level, a menu that looks at one part of the light or a scene
of the qualification mode makes the order again. All writers of the tables go through `SceneTables`.

## Proof
`5f95ad26` writes the comparison of two looks out field by field, because the console compiler builds C++17. It asks the same five fields.

Compared with the list and the order made from nothing, bit for bit:
- the way of a whole Flight on the console (four parts, 8,100 frames, twice), real levels, with 709 changes of movers, looks, red and Runner
  Vision by chance in the second pass: no difference. The place of the eye is recorded, its direction is taken from the way;
- `scene_order_kept_is_the_order_made_again`: 4,000 made-up frames with every kind of change, 2,091 kept; an order kept by
  mistake would have been wrong in 1,153;
- `level_resident_list_written_where_it_changed`: the nine zones, 1,800 frames.

The console files pass the syntax check of the console compiler. Never run on a console.

## Gain
- Host: 34 to 99 % of the frames keep their order, by part of the way. The order takes 10 to 70 % less time. The copy of the
  list was only 2 to 4 of about 45 microseconds; the rest is the indices of new clusters, which are needed.
- Vita: not measured. Computed: a part of the .52 to .70 ms of the sort, at most .5 ms on a frame that keeps its order.

## Limits and reuse
An outside review hoped for 1.3 to 2 ms from this, also from the list. The list itself is cheap, so that part is not there.
Any game with streamed levels uses it as it is; a zone drawn as one file does not keep its order.
