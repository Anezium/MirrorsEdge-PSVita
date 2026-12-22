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
`committed_render_zone`, for every chapter after SP01b. Nothing changes while a load is pending.
Then: a zone is a candidate when all its levels are in memory. The drawn zone stays while all of it
is in memory, unless a candidate contains it, or the last checkpoint belongs to a later candidate.
When a level of the drawn zone is gone, the largest candidate replaces it.
SP01a and SP01b keep their rules, which were checked on the console.

## Why it is safe
The scene never changes to one with levels that are not in memory. Waiting for the first unload keeps
the old rooms in the picture while the player can still see them.

## Proof
Unit test `me_sp01_vita_chapter_paths`, on the 11 zones of Stormdrain_p from each other zone. A script that applies
the load and unload actions of each chapter, zone after zone, finds the cases where levels stay.

## Gain
Not a speed change.

## Limits and reuse
Not played on the Vita. Levels that stay in memory but are not part of the drawn zone are not drawn.
In Mall_p, the second half of the shop appears at its checkpoint, not when it is loaded.
