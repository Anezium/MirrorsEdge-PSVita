---
title: A body that stands in a level is cooked to fit the row that draws it
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [de1492d3, b368acb0, 141b4cdb]
files: [tools/me_cook_characters.cpp, tools/deploy/recipes/complete.py, tools/me_auto_player.cpp, tests/tool/test_release_complete.py]
games: [Mirror's Edge]
---
## Problem
The three hidden bags of chapter 2 were not drawn, and neither were the two torn cloths of a crane. The files were cooked and the package held
them. Only the log said "too large for a prop row".

## Cause
An actor of cast.list that is only placed is drawn from a row of kPropVertices, 1,200 vertices. The bag of the game has 3,235 and the cloth
1,681. No placed body of chapter 1 is larger than its row. Its hidden bags are static meshes and come with the scene.

## Change
- `me_cook_characters --cast` simplifies a placed body until it fits. Vertices with one place, one texture coordinate and normals within 60
  degrees become one first. Then meshopt_simplify takes triangles, each section in proportion.
- `complete.py` reads each cast.list and stops a package that holds a placed body larger than its row, or that lacks its file.
- `me_auto_player` says `not drawn` with the frame, the actor and the reason when it draws the characters.

## Why it is safe
A body that fits is not touched. The program does not change, so a release that is already built can take the new cook. A row of 3,235 vertices
would cost memory in each of the prop rows, for one mesh.

## Proof
| Body | Vertices | Triangles |
|---|---|---|
| Bag.SK_Bag | 3,235 to 1,169 | 3,473 to 865 |
| P_Cloth.Meshes.Crane_Square_Tearing_high | 1,681 to 1,193 | 3,200 to 2,284 |

Play of chapter 2 on the host from Canals_checkpoint_2, seed 1, 5,182 ticks. With the cook of 22 December the player names 8 things: the three
bags, the two cloths, the SWAT helicopter, its gunner and the marksman. With the cook of today it names none.
A play from Container_cp1 to Boss_checkpoint1, 21,240 ticks, names none either. The machine gun of the gunner, which the cook leaves out on
purpose, is the only line in the other parts of the chapter.

The check of complete.py names both bodies in the old folder and nothing in the new one or in chapter 1.
Flight cooked with the reduction and without it: every file is equal.

## Limits and reuse
How the lighter bag looks close up is not compared with the PC. The number 1,200 stands in the cook, in complete.py and in
vita/me_sp01_vita.h: change the three together.
