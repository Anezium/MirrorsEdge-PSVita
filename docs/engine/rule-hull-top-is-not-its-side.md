---
title: The nearly flat top of a hull does not answer for its side
kind: rule
scope: engine
status: host-proven
commits: [8005ab93]
files: [src/core/collision.cpp, tests/unit/test_me_celeste.cpp]
games: [Mirror's Edge]
---
## Problem
A wall run stopped by itself after a third of a second, at the height where the player should have run on. In the wall
run of the training level 13 take-off points out of 14 ended in the reset, for a jump that is easy on the PC.

## Cause
The wall is a convex hull and its top leans by .015. We sweep the body against each triangle of the hull. The side and
the top share an edge, so a body that presses on the side meets both at the same time.

`blocking_sweep` then asks whether the body is at the face of the triangle. For a wall it also measures the face laid
flat, because a leaning wall is further in fact than on paper. It did so for every face that was not exactly level. The
top, 153 units above the feet, passed that test through its slope of .015. The answer was a floor instead of a wall, and
`physWallRunning` let her fall.

On the PC `FKConvexElem::LineCheck` (0x00dd26be) clips the sweep against the whole hull. A body under the top is already
behind that plane, so only the side can answer.

## Change
For a hull or a brush of Mirror's Edge the flat measure counts only for faces steeper than 45 degrees.

## Why it is safe
The exact measure of the face stays as it was, for floors and for walls. Only the second measure is left out, and only
where it has no meaning. The meshes with their own triangles and the other game keep the previous rule: not compared yet.

## Proof
`me_sp00_wall_run_presses_on_the_side_of_the_wall` presses the body on the real wall every 25 units. Without the change
the normal is a floor (z = 1.000). With it every contact is the side.
`me_celeste_sp00_drop_and_camera_from_checkpoint` jumped at the only point that worked. Take-off points that pass, out of
14 between 40 and -251: 3 before the box axes rule, 1 with that rule, 13 with this one.

Full suite: only the six cases that failed before still fail. The 159 cold starts of chapters 2 to 9 play as before.
Flight Start to Plaza passes on seeds 1 to 5 without a death.

## Limits and reuse
- The box axes rule ([two-sided box traces](rule-two-sided-box-trace-axes.md)) starts the wall run up to 5 ticks earlier,
  because the normal of the wall is exactly vertical. Take both together.
- For another UE3 game: a wall run or a climb that lets go under the top of a wall is this rule.
