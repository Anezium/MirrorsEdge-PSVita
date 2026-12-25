---
title: A level without its hulls and its BSP tree does not start
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [COMMIT]
files: [src/core/collision.cpp, src/core/level_collision.cpp, src/core/me_world.cpp, src/core/me_sp01.cpp, src/core/me_parkour.cpp, src/core/me_player.cpp, tests/unit/test_collision.cpp, tools/pc_function_bench/host_moves.cpp]
games: [Mirror's Edge]
---
## Problem
Two traces of a move had a second way for a level that has triangles only: `movement_trace` pushed the start of the box away from a
wall, and `me_movement_trace_for_blocking` asked a box of .70710678 of her radius on the way up. The PC does neither. A plain
line, a trace with a box of size 0, took that second way in every level.

## Cause
0x011f9760 and 0x011f97e0 both call 0x011f3f40 with the box that they are given, once. Our two rules made up for triangles that
held a box where the hull of the PC lets it go. Since version 6 of the collision each level carries the hulls and the tree, and
an older file is refused.

## Change
- Both functions ask once, for a box and for a line.
- `CollisionGeometry::require_solids`: a level of Mirror's Edge without that section does not start. The error names the level. Before,
  `LevelCollisionWorld::add` built the triangles from the package and went on.
- The switches that led to the second way are gone: `ME_HULL_TRIANGLES`, `ME_BSP_TRIANGLES`, `ME_FIRST_CONTACT_SLOW` and their three
  flag files on the console. `ME_RAY_TRIANGLES` and `ME_CHECK_PARTS_SLOW` stay.

## Why it is safe
Other games have no such section and are as before.

## Proof
PROOF

## Limits and reuse
- The part of `me_parkour_sp00_falling_ledge` that needed triangles (a box caught on a scaffold, then a second try) is gone. The
  box of the PC goes free there.
- The switches also served to compare. The numbers of the older sheets with "with the switch" stay as they were measured.
