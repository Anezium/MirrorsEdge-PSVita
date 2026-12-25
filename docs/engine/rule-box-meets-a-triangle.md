---
title: A box meets a triangle of a mesh like on the PC
kind: rule
scope: engine
status: host-proven
commits: [a2efd55f]
files: [src/core/hull_check.cpp, src/core/hull_check.h, src/core/collision.cpp, tests/unit/test_hull_check.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
In the storm drain her box met the rings, lips and door frames of the pipes at other times and with other normals than on the PC.
A box that began inside such a mesh often met nothing. On the route of the chapter she is within reach of these meshes for about
1,000 of 32,000 ticks.

## Cause
A mesh without simple collision answers with its triangles. We tested them with a sweep of our own in the world. The PC has one
function for it (0x0102ece0), in the space of the mesh, and we had not taken it over.

## Change
`box_triangle_check` works like the PC:
- 13 axes in its order: the three of the box, the normal of the triangle, then each axis of the box with each side.
- A start less than .0001 away that creeps is a contact at once. The normal leans back by .05 of the move.
- A start inside is a contact at time -1, before all others, with the normal against the move. It is none when the nearer side
  lies in front.

The walk through the mesh keeps the earliest answer, and of equal ones the first triangle. A box now names the element of the
triangle it meets (0x00dba97f), as a line did before.

## Why it is safe
Only meshes that answer with their triangles go this way: 80 of 12,918 placed ones in the levels of chapter 2, 16 in chapters 1
and 3 to 9. The three routes of Flight give the same ticks as before, byte for byte (24,568 lines).
Off switch on the host: `ME_BOX_FACES_OLD=1`.

## Proof
MEASURED with `sweep.py --only "mesh by its triangles"` in Stormdrain_All, 1,500 rows for each line, PC function in an emulator.

| Rows | Different before | Different now |
|---|---|---|
| move, seed 1 | 739 | 0 |
| move, seed 2 | 714 | 0 |
| box trace, seed 1 | 764 | 0 |
| box trace that asks for triangles, seed 5 | not measured | 0 |

The same with 800 moves each in Stormdrain_Std, Std_Art, StdP_Art and StdE_Art: 0 different. 96 of 100 answers have the same bits,
the others are within .001. Of 19,500 further rows (seeds 22 and 31 to 36) 4 differ, each at the last bit of a limit. The element was missing in 249 of the box traces and wrong or missing in none now.
Unit cases: `hull_check_a_box_meets_one_triangle_like_the_pc` with nine answers of the PC function, `alc3_contact_names_its_material`.

## Which meshes of the other chapters it touches

Beyond chapter 2, 16 actors have an element that a body now meets by its triangles. A build with this change plays these places:

| Map | Actor and mesh | Place |
| --- | --- | --- |
| Boat_Deck | StaticMeshActor_19, BoatDeckLips_02 | -4674 22306 2880 |
| Boat_Deck_Art | StaticMeshActor_240, Lips_04 | -3736 20355 2944 |
| Boat_Deck_Art | StaticMeshActor_245, Lips_03 | -3799 22465 2864 |
| Boat_Deck_Art | StaticMeshActor_248, Lips_03 | -7104 19011 2943 |
| Edge_Pt2 | SceneCaptureReflectActor_0, TexPropPlane | blocks nothing |
| Factory_Arena | SceneCaptureReflectActor_3, TexPropPlane | blocks nothing |
| Factory_Arena | StaticMeshActor_680, TrainingFacilityInteriorMetalBeams_01 | -3584 6904 -1408 |
| Factory_Pursu | StaticMeshActor_124, SP06_FakePursuitFacades_01_Bottom | -13660 11328 4192 |
| Factory_Pursu | StaticMeshActor_242, SP06_FakePursuitFacades_01 | -13660 11328 4192 |
| Scraper_Heli | StaticMeshActor_137, S_Tower_01_r | -2808 -1928 0 |
| Scraper_Lobby | StaticMeshActor_5, LobbyGlassWall_02 | -6144 8320 448 |
| Scraper_Lobby | StaticMeshActor_53, LobbyGlassWall_01 | -3712 2304 448 |
| Scraper_Mill | StaticMeshActor_161, SupportPillarDoorFrame_01 | -7556 -1792 72588 |
| Scraper_Mill | StaticMeshActor_418, SupportPillarDoorFrame_01 | -7556 -208 72588 |
| Scraper_Mill | StaticMeshActor_459, SupportPillarDoorFrame_01 | -10944 6744 72584 |
| Scraper_Mill | StaticMeshActor_470, SupportPillarDoorFrame_01 | -3186 6182 72584 |

Escape, Convoy, Cranes, Mall and Subway have none.

## Limits and reuse
- Two triangles that are met at the same time: the PC keeps the first of its walk through the tree, which begins with the nearer
  child. We take the first triangle of the package. In 1,500 traces against all things 3 normals differed.
- A box that stands still still uses `triangle_box_overlap`.
- It needs a collision cook with solids, and the revision of the core changes, so every collision file is cooked again.
