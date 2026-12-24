---
title: Scenery is left out beyond its own draw distance
kind: rule
scope: engine
status: proposed
commits: []
files: [src/vita/draw_reach.h, src/vita/scene_lod_stream.cpp, src/vita/level_resident.cpp, src/core/player.cpp, src/core/mesh.cpp, tools/me_sp01_cook.cpp, tools/me_decal_cook.h, tools/me_stream_cook.cpp]
games: [Mirror's Edge]
---
## Problem
The makers gave many placed meshes a distance beyond which they are not drawn. We drew them at any distance: more work
than the PC does, and far away things that the PC does not show.

## Cause
The cook joins objects into scene draws and did not keep the distance.

## Change
The PC tests each object once per view, before anything else (0x00CE3070 to 0x00CE30F5). It is left out when the squared
distance from the eye to the centre of its bounds, times the square of F, is above the square of its CachedCullDistance;
0 is no limit. F is the field of view over the DefaultFOV of the camera (0x00B40245), so a closer look shows more.

The cook writes the centre and the distance of each such object to `reach.tsv`, by draw. `me_stream_cook` turns that into
`levels.reach`, beside the level pack. The stream then gives every cluster of a draw that is too far the state "not drawn",
once for each new camera.

- A fence joined from several panels, or a decal on several surfaces, goes only when all of its objects are gone.
- A decal has no distance test of its own on the PC (0x00DB4A70, 0x00DB6D80). It goes with the surface it lies on.
- Level geometry, plastic strip doors and moving objects have no row: they are always drawn.

## Why it is safe
`levels.reach` holds the digests of the scenes that the pack was made from. A missing file, or one of another cook, means
no limit at all, and the log says so. `draw_distance_off.flag` does the same by hand. No draw is split, so the number of
draws can only fall.

## Proof
Not built and not run yet. Written: `lod_stream_leaves_out_what_is_beyond_its_draw_distance` and
`draw_reaches_file_round_trip`.

COMPUTED before the code, from the distances in the packages: at 214 places of the route of chapter 1 the PC rule hides
115 of the 613 meshes in front of the eye. Replay of 530 frames of a console run, with the measured cost of a draw and of a
triangle: about .6 ms at the start of the chase, .3 ms on the avenue, under .05 ms in the office. About one draw in five
was matched to a wrong object in that count, so these are estimates.

Cost, COMPUTED: 57 to 94 KB of memory for each package.

## Limits and reuse
Only the streamed levels have it. The scenes that load whole (the tutorial, the first zones) keep drawing at any distance.
A distance set by script while the game runs is not followed; none was looked for. The game has none on its moving meshes,
people or particles, in the 9 packages that were read.
