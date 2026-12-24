---
title: The nodes and bone controls of the animation trees, compared with the PC program
kind: rule
scope: game
status: host-proven
commits: [cfeff2c6, 3cb072e9, c988345e, 336b28d1, 3d9ca5bb, 6b96d071, 9d9e6074, 9ac3716e]
files: [src/core/animtree.cpp, src/core/animtree.h, src/core/me_parkour.cpp]
games: [Mirror's Edge]
---
## Problem
Each body runs the native code of its animation tree in every tick. Ours was written from a reading of the PC code, and
nobody had run the two side by side. [The bench](../../tools/pc_function_bench/README.md) does: it gives the same inputs
to the PC function and to ours, and compares the results bit by bit. Some nodes were wrong.

## Cause
The first version followed a reading of the PC code. Where the reading missed a table, a default or a field that a script
writes, nothing compared the numbers.

## Change

| What a player could see | PC | Ours before |
|---|---|---|
| Faith walks off in the middle of a turning step on the spot. After that she never steps again, and her legs keep the lag of the turn | the script of the node clears `PlayingTurnAnimation` when the node loses its weight | a private copy of the flag, which the script could not reach |
| The change between the hang with the feet on the wall and the free hang, when the script asks for it | a blend of 0.2 s, 01210020 | a jump |
| The hands leave a wall when a wall climb or a vault starts | 0.1 s, 0120e400 | 0.35 to 0.55 s |
| A change of aim whose own time is 0 | the 0.2 s of the node, 01211190 | a jump |
| A policeman aims from his cover | from the direction of the cover, 01211e50 and 01212040 | from the direction of his body |
| The clip for running backward, on a pawn that stands | the flag of the pawn at each tick, 01212e00 | read only while the pawn moved, so an old direction could stay |

### The end of a clip, changes the game, not played yet
When a clip of a move has lost its weight, its script tells the pawn, and the pawn tells the move:
`OnCeaseRelevantRootMotion`. The PC asks for this on every clip that `PlayCustomAnim` starts, 012baa50 and 0121f600. Ours
asked for it only while climbing and balancing (states 21 and 29), and called the move itself in states 25 and 60.

Ours now asks for it on every clip, in `me_set_custom_anim_options`. The four calls at the end of a clip stay, and they
go through the same flag, so a move hears of it once. 18 moves listen. Most of them also end with `OnCustomAnimEnd`.
StepUp (37) and the 180 degree turn in the air have only this event, so they are the first to play. The moves of the
policemen that listen are the start, the stop, the two turns, the stumble, the vault, the pull up and the way out of
cover.

### The time of a blend
The `force` argument of `SetActiveMove` means "even for the child that is active already". It has no effect on the time,
which is the longer of `BlendWeight` of the new child and `BlendOutWeight` of the old one. A child outside these arrays
takes 0.2 s.

Four more differences are too small to notice, or need an unusual state:

- A lazy spring and its strength stand still while the pawn has no controller, 01223210.
- The place of the hand on a wall was up to 0.07 units wrong far from the middle of the level. The axes are now turned as
  directions, and the error is 0.003.
- `LegRotation` keeps 16 bits, 01214b80.
- The lean and the smoothed aim stop within 0.01 of the target, as `FInterpTo` does, 01171a70.

## Why it is safe
The rules hold for any tree with these classes. There is no name of a map, an actor or a node. The nodes do the same
amount of work as before.

## Proof
`python bench.py` with the cases of `cases_anim.py`, 4,000 inputs each. Without the change, the end of the step was red
on 2,032 inputs and the forced change of the hang on 1,988. The case `clip_options` had 976 red inputs with the event kept to clips with
root motion. All 52 cases are now accepted. 42 are the same bit for bit.
The other ten have a limit in their case, and the bench always prints the difference:

| Case | Largest difference | Reason |
|---|---|---|
| `limb`, `limb_keeps_roll` | 0.004 units | the PC goes through matrices |
| `wall_hand` | 0.003 units | the same |
| `pose_offset` | 0.00024 | the PC rounds to its table of angles |
| `eye`, `one_bone` | 0.00005 | the PC goes through matrices |
| `clip_pose` | 0.0000002 | the last rounding of a rotation |
| `directional`, `land` | 0.0000003 | the order of the operations |
| `aim_angles` | one unit of angle in the direction of a cover | the rounding of `vector_to_rot` |

## Limits and reuse
The bench proves a function for the inputs that it draws. No route of the game has been compared since these changes, and
nobody has seen them on a screen.

Not run on the bench, only read: the `InitAnim` functions, `TdAnimNodeIgnoreTransforms`, the choice of the idle clip of
Celeste, and three short functions that pass a value or a pose on. Reading is not proof. `bLoopingWithNotify` stays off
in `clip_pose`.

`clip_options` proves the flag, not the moment when a clip has lost its weight. In states 21, 25, 29 and 60 ours calls the
move when the clip stops, and the PC when its weight is gone.

A new node gets its case in `cases_anim.py` and its maker in `host_anim.cpp`. A field that a script can write stays in
the node, never in a copy beside it.
