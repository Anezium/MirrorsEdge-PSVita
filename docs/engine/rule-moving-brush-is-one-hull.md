---
title: A blocking volume that moves is met as one hull, so it holds a body that leaves it at a slant
kind: rule
scope: engine
status: proposed
commits: []
files: [src/core/collision.cpp, tests/unit/test_me_kismet_graphs.cpp]
games: [Mirror's Edge]
---
## Problem
Not seen in a play. Two gates of `Stormdrain_p` are blocking volumes that a trigger switches on (`SeqAct_ChangeCollision`,
no delay). At the second one, y -9569 to -9497, a part of her body still stands in the gate then. The sweep lane MEASURED on
747a3985, seed 1: 21 units of her are inside, she leaves at 33 degrees from straight ahead and loses no speed.

## Cause
A volume that moves answers a box triangle by triangle ([the rule for fixed hulls](rule-box-leaves-hull-by-nearer-side.md)
does not reach it). One triangle does not know how thick the gate is. READ, two callers get two answers:
- her own move (`GeometryCollisionWorld::sweep_cylinder`) leaves out each face that looks along the move. So the face she runs
  to never counts, and she leaves at any angle. Ours is too generous there. That is the play above.
- a box traced by a script counts that face. With the centre before it the nearer side of that triangle is behind, so the way
  out is shut.

READ in the PC program:
1. The switch does not move her. `SetCollisionType` (0x00ba8e70, 0x00ba6e60) writes the flags and attaches the components
   again. The attach call 0x00c17e10 was not read.
2. A sweep that starts inside a hull (0x00dd2c84) passes when the way out in front is shorter than the way behind and the
   cosine between the move and the normal of that side is above .9 (0x01acd264), about 26 degrees. If not, it stops at time
   0 with the normal against the move, marked as begun inside.
3. A player whose move has that mark is put one unit up and against the move, if she fits there (0x00c12494).

## Change
`MovingBrush` keeps the hulls of its `BrushAggGeom` and where they stand by the numbers of the PC. A box move asks
`box_hull_check` and a box that stands still asks `box_hull_point`, the functions of a fixed brush, with the same limit. The
answer says when the move began inside, so point 3 follows without new code. Lines, the clearance sweeps and the packages of
the other games stay with the triangles.

## Why it is safe
Not known yet. By point 2 the route of chapter 2, which leaves this gate at 33 degrees, would be held at about (1800, -9488).
Then the route is wrong, or the reading is not complete. For her own move the repair can only stop her more often than today.

## Proof
`me_gate_that_shuts_around_her_lets_her_out_like_the_pc` compares both gates with the PC's rule at every depth and in 26
directions, once as her own move and once as a trace.

MEASURED on 747a3985 as a trace, gates at y -34495 and y -9569: 460 of 3,272 and 427 of 3,202 ways out are shut, 2,838 of
5,542 and 2,853 of 5,612 stops are missing or come at another time, and a box with its centre 12 to 35 units inside the
face it runs to is held in 24 of 24 starts, straight ahead.

Corrected on 25 December: this sheet gave those numbers as hers. The test asked with all faces, her move does not. The
pose-worker lane found it. Her own numbers are not measured. Expected: none of 24 held straight ahead, and the stops that are
missing stay. The changed test has not been compiled. The repair is compiled for syntax only, not linked, tested or played.

Wanted before this goes on: a PC record of the second gate, crossed straight along y and at 33 degrees, one row per tick, with the
place and the speed of the pawn, `bCollideActors` of `DynamicBlockingVolume_0`, and the tick of the switch.

A slow start is good for that record: at x 1888 the trigger is touched from y -9515 on, so at 100 units a second her centre is still 11
to 15 before the exit face when the gate shuts, at 60 it is 14 to 16 (COMPUTED by the pose-worker lane).

## Limits and reuse
A player who is held by point 2 and does not fit one unit off stands still until she turns within 26 degrees of the way out.
What back and jump do there is not measured.
- For the test of the repair in a play (MEASURED by the pose-worker lane on 747a3985): after a jump on the spot inside the shut gate she lands crouched
  and stays so until she is out, because what asks for room to stand says no there. With the gate open she stands. What the PC does is not known.
