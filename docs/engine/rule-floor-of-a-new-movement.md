---
title: A movement that starts looks for its floor as the walk does
kind: rule
scope: engine
status: host-proven
commits: [f4702921]
files: [src/core/movement.cpp, src/core/natives_engine.cpp, src/core/natives_engine.h, tools/pc_function_bench/cases_td.py]
games: [Mirror's Edge]
---
## Problem
At the end of a climb the player stood up to 2.15 units too low for one tick, seen by the lane that replays recordings
of the PC in the Office.

## Cause
`SetPhysics` without a floor calls `AActor::FindBase` (0x00efa860). Ours asked the world alone, with no pawn: it saw no
lift and no crate, and it took surfaces that let the pawn pass. The base could then name another actor than the trace of
the walk, and the walk lifts the pawn only from a floor that is her base.

## Change
`pawn_find_base` makes the trace of the PC: eight units down, with the pawn, the things that move and the rule of who
stops whom. A movement that stands on nothing (falling, flying, a ladder) leaves its base, whatever floor was given.

## Why it is safe
- One trace takes the place of another, only when a movement starts.
- The base changes and calls `BaseChange` only when the actor is another one.

## Proof
Bench cases `find_base` (`SetPhysics` and `FindBase` run for real, above a floor and a crate), `set_physics`, `landing` and
`falling`: the same bit for bit.

Recording of the PC (Office, ledges) played again on the host at 60 Hz: the ten climbs of `c013059_left_1_up` are within
0.01 unit of the PC, they were 2.15 away.

## Limits and reuse
A second landing of the same recording (`c1313235_right_2_up`) comes one tick late. It has another cause, not found yet.
