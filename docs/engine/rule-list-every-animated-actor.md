---
title: Draw every animated actor and pawn, and report the ones that cannot be drawn
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [6bda9ed0, b301045a, 194bab37, 06f364f1, 20c2dc0a, 71bf7e80, 2a0f66120, 5726f236]
files: [src/core/animtree.cpp, src/vita/render.cpp, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, tools/me_cook_characters.cpp, tools/me_cast_clip.h, tests/unit/test_me_cast_clip.cpp, tests/unit/test_me_sp01_vita.cpp, tools/presence_check/presence_check.py]
games: [Mirror's Edge]
---
## Problem
Flags, hanging sheets, strip curtains and a sheet of paper were missing on the console, and nothing said so.

## Cause
The cook had a fixed list of cinematic meshes. An actor out of this list was skipped in silence. A second group,
`SkeletalMeshActor` objects that no Matinee moves, was never listed: they play a loop by themselves.

## Change
- The cook writes `cast.list` with **every** skeletal actor of the zone: moved by Matinee, or only placed. For a placed
  one, it stores the looping clip and its rate.
- At run time, an actor with a mesh that is not drawn goes to `note_undrawn` with the reason, and the log shows
  `SP01 cast not drawn: ...`. A listed file that is missing is an error, not a warning.
- A pawn in play follows the same rule, whatever its template. `bot_rig` maps its body to a cooked mesh. With no
  mesh, or a mesh with another skeleton, the log names the body and the pawn class. Before, such a pawn kept its
  collision and vanished without a line.
- `tools/presence_check` compares the list of meshes drawn by the PC game in a scene with our cooked files.
- An actor whose sets do not hold its clip keeps the bind pose, as on the PC. The cook report names it.
- A clip whose name ends in a number, like `Windy_90`, is found (`tools/me_cast_clip.h`). A cooked name keeps the number
  apart ("Windy", 91), and the cook compared it with the whole text. 46 flags stood still for it: 22 in chapter 1, 13
  in Flight, 11 in the training level. They had been taken for flags without a clip.

- A person of a scene can have a rig of his own in some packs, like Kate in the Office. The code sent every Kate to that
  rig, also in a pack without it, and she was left out although `cast.list` named her file. A pack without the rig now
  takes the file of the list.
- Three file names that no cook makes are gone from the program: `faith-cinematic.vsk`, `cop-assault.vsk`,
  `cop-gunner.vsk`. No package holds a mesh of the first two names. Faith seen from outside is
  `CH_TKY_Crim_Fixer.SK_TKY_Crim_Fixer`, in chapters 7 and 9, and comes from the list.
- An actor that stands in the level and is too large for a prop row gets a light form of its own; a scene that moves
  the same body keeps the full one. A body that cannot be made light enough is left out while it is hidden, and the
  cook report names it (a helicopter in chapter 3, a car and two police cars in chapter 8). It stopped the cook of two
  chapters. A visible one still stops it.
- Two zones can name one mesh after different actors: the list takes the first name. An actor without a mesh has a
  whole row in the table. Both stopped `--cast-list` in chapters 7 and 3.

The [pursuit helicopter](rule-pursuit-helicopter.md) also comes from a factory. Cook the E4 aircraft and E7
crew with `me_cook_characters --bots`. Choose the aircraft by the mesh on the component. Flight needs
`helicopter-swat.vsk` and the prologue uses `helicopter.vsk`. Read the import origin and rotation even
when Matinee supplies no pose. Between skin updates, apply the change in the actor transform since the
last skin to the world-space vertices of the aircraft and its attached crew.

## Why it is safe
A skip must always leave a line that a test can find. `tools/perf_check.py` also fails on that line.

## Proof
List of drawn meshes from the running PC game: with the old cook, the paper and nine flags are missing; with
`cast.list`, nothing. Unit tests fail if the undrawn list is not empty.

`me_flight_bot_without_a_cooked_mesh_is_reported` gives one policeman a body out of the pack and expects its line.
`me_flight_shotgun_officer_is_drawn_with_his_own_bones` draws the officer, then swaps two bones and expects the line.

`me_cast_clip_with_a_number_at_its_end_is_found` is red with the comparison of before. Cast lists cooked again and compared
with those of the release of before: 22 rows of chapter 1, 13 of Flight (zones E0 and E7) and 11 of the training level have
got a clip; no other row has changed for it. A clip file has 13,455 bytes, five files in all. Each flag in view is now
posed in every frame, like the flags that already moved: not measured on the console.

PC reference of 2026-12-22: 14 drawn poses of the officers and 10 of the gunners, 88 matrices each. With these
matrices the cooked meshes differ from the package meshes by 0.00006 units at most. With the bone order of the other
patrol body, 85 vertices of the officer move, by up to 2.7 units.
`me_story_the_people_of_a_scene_are_drawn` starts every scene of a level and asks for a file for each person in it.
In the last level of chapter 9 it finds Kate, Faith, Jacknife, the officers and the helicopter; with the rule of before it
is red on Kate. The cut scenes of 28 zones of chapters 3, 7, 8 and 9 cook to the end (host, 2026-12-25).
`me_flight_factory_bots_have_a_cooked_body` reads every AI factory of Flight E3 to E8 from the packages, met on the
route or not, and asks for a cooked mesh with the same bones.

In `me_flight_helicopter_is_drawn_where_it_flies`, three points on each body follow the current transform.
Disabling the correction produced errors of 68.32 units on the aircraft and 70.00 on the gunners.
With the correction, both rounded to 0.00 across 878 aircraft captures and 1,756 gunner captures.
Only 426 aircraft poses were needed.

Measure the prologue factory mesh along the chassis up axis in both vertex layouts. After 240 ticks
on 0cb26aa7 pitch and roll were zero and height was 0 to 380.7432. With the pilot flying, pitch
and roll were 70 and 38 rotator units. The world vertical interval became -1.2813 to 375.6992
but the same vertices measured -0.0004 to 380.7437 along the chassis. The original one-unit
tolerance and radius check apply in both cases.

## Limits and reuse
The rule is for every port: never filter by a list of names without a log. Limits of the present code: 40 props of
1,200 vertices. The check compares names, not positions or counts.
The bodies of the enemies are not named in the code any more: see
[the bodies of the enemies](rule-enemy-bodies-from-templates.md). A pack of before keeps its `cop-support.vsk` and
`cop-patrol-riot.vsk`, which are still read. The officer with a shotgun (`SK_TKY_Cop_Patrol_PK`, one action in E7) has
the 88 bones of the other patrol body, six of them in another order, so one mesh cannot stand for the other.

His template also names a separate head. The PC game does not draw it: the recorded component list of the two officers
holds the body and the shotgun only. Do not add an asset because a template names it; look at what the PC draws.
The weapons are cooked with them: see [the weapon of one zone](rule-weapon-of-one-zone.md).
