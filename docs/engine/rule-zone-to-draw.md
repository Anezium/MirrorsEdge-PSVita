---
title: Which cooked scene to draw when levels stay in memory
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [7bc60a33]
files: [src/vita/me_sp01_vita.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
Each zone of a chapter has its own cooked scene. The program chose the scene whose level list was
exactly the one in memory, with two exceptions written by hand for Escape_p. In the other chapters
the list never matches again after some zone changes, so the picture would stay on the old zone.

## Cause
A checkpoint restores the exact list of a zone. A story that is played does not: Kismet loads the
next levels first, unloads the old ones later, and never unloads some of them.

## Change
From Flight onwards, committed_render_zone waits for pending changes to finish.
A zone becomes a candidate when all its levels are in memory. The drawn zone stays while all of it
is in memory, unless a candidate contains it, or the last checkpoint belongs to a later candidate.
When a level of the drawn zone is gone, the largest candidate replaces it.
SP01a keeps its two-part arrival check.

## Why it is safe
The scene never changes to one with levels that are not in memory. Waiting for the first unload keeps
the old rooms in the picture while the player can still see them.

## Proof
Unit test `me_sp01_vita_chapter_paths`, on the 11 zones of Stormdrain_p from each other zone. A script that applies
the load and unload actions of each chapter, zone after zone, finds the cases where levels stay.

The ordinary Flight path at 4c50ff62 kept E4 at the lift and E7 at the plaza because
the avenue music remained loaded. Skipping trigger 2284 also retained the connector and
left E4 active even at the plaza. The game had loaded the new levels while the renderer
still used the previous scene. The live story test checks both sequences through E6,
E7 and E8. The Office test keeps E0 only while the whole previous zone remains loaded.
One leftover intro package cannot hold back a complete Office scene.
The route presses the first lift button and drives the later script events. Both runs
require exactly six swaps from E0 through E2, E3, E4, E6, E7 and E8, in that order.
The idle checkpoint test also checks the initial scene on each staged restore.

## Gain
Not a speed change.

## Limits and reuse
Not played on the Vita. Levels that stay in memory but are not part of the drawn zone are not drawn.
In Mall_p, the second half of the shop appears at its checkpoint, not when it is loaded.
