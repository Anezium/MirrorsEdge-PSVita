---
title: The map behind a menu is cooked as a scene without a player
kind: format
scope: engine
status: host-proven
commits: [c4b883db]
files: [tools/me_sp01_cook.cpp, tools/me_lightmaps.h]
games: [Mirror's Edge]
---
## Problem
The main menu of the PC stands in front of a city. The cook only knew chapters: a table of zones, and a checkpoint for the view.

## Cause
`TdMainMenu` is an ordinary map with cameras and Kismet, but nobody is spawned in it.

## Change
`me_sp01_cook DATA OUT --backdrop TdMainMenu --light 512 --max-diffuse 256 --only scene`: one map, one zone, its first `CameraActor` in the
place of the checkpoint. `--light` takes the level of the light planes that is not larger. The planes of a chapter give small charts that fill a
page of 1024. Here a chart is a whole plane, 514 texels with its border, so only one went in a page: with `--light` a page is two planes wide.

## Why it is safe
Without `--light` and `--backdrop` nothing changes: the same level of the planes, the same pages of 1024.

## Proof
MEASURED on the host: 93,152 triangles, 45 draws, 19 materials, 22 placed meshes. The twelve cameras of the map drawn from the cooked scene
show the city, its light and the water.

| | pages of light | file | video memory |
| --- | --- | --- | --- |
| pages of 1024 | 5, 21.0 MB | 25.9 MB | 26.2 MB |
| pages of 1040 | 2, 8.7 MB | 13.6 MB | 13.9 MB |

## Gain
COMPUTED: 12.3 MB of video memory less than with the pages of the chapters. The title has no other scene, so the memory of a chapter is free there.

## Limits and reuse
- Three materials are not finished: the reflections (a cube texture), the waves (they need the clock) and one with a blend that is not compiled.
- The camera of each page and the red building of the chosen chapter come from the Kismet of the map, which the game side has to run.
- Not compared with a capture of the PC yet, and nothing was seen on the console.
- Any game of the engine whose menu has a map: only the name of the map changes.
