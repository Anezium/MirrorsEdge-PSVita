---
title: Draw every animated actor and pawn, and report the ones that cannot be drawn
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [6bda9ed0, b301045a, 194bab37, 06f364f1]
files: [src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, tools/me_cook_characters.cpp, tools/presence_check/presence_check.py]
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
- Four flags name a clip that is in none of their sets. On PC they keep the bind pose, and so here.

## Why it is safe
A skip must always leave a line that a test can find. `tools/perf_check.py` also fails on that line.

## Proof
List of drawn meshes from the running PC game: with the old cook, the paper and nine flags are missing; with
`cast.list`, nothing. Unit tests fail if the undrawn list is not empty.

`me_flight_bot_without_a_cooked_mesh_is_reported` gives one policeman a body out of the pack and expects its line.
`me_flight_bot_with_another_skeleton_is_reported` does the same with the wrong bones.
`me_flight_factory_bots_have_a_cooked_body` reads every AI factory of Flight E3 to E8 from the packages, met on the
route or not, and asks for a cooked mesh with the same bones.

## Limits and reuse
The rule is for every port: never filter by a list of names without a log. Limits of the present code: 40 props of
1,200 vertices. The check compares names, not positions or counts.
Two bodies of Flight are not cooked, and `me_flight_gunner_and_shotgun_bots_have_a_cooked_body` fails until they are:
- the helicopter gunner (`SK_TKY_Cop_Support_LowPoly`, eleven actions in E4 to E8) has no mesh at all;
- the officer with a shotgun (`SK_TKY_Cop_Patrol_PK`, one action in E7) maps to `cop-patrol.vsk`, which has the same
  88 bones with the eye bones in another order. The renderer refuses it.
