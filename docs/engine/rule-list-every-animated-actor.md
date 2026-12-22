---
title: Draw every placed animated actor, and report the ones that cannot be drawn
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [6bda9ed0, b301045a, 194bab37]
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
- `tools/presence_check` compares the list of meshes drawn by the PC game in a scene with our cooked files.
- Four flags name a clip that is in none of their sets. On PC they keep the bind pose, and so here.

## Why it is safe
A skip must always leave a line that a test can find. `tools/perf_check.py` also fails on that line.

## Proof
List of drawn meshes from the running PC game: with the old cook, the paper and nine flags are missing; with
`cast.list`, nothing. Unit tests fail if the undrawn list is not empty.

## Limits and reuse
The rule is for every port: never filter by a list of names without a log. Limits of the present code: 40 props of
1,200 vertices. The check compares names, not positions or counts.
