---
title: Let a box out of a hull by the nearer side
kind: rule
scope: engine
status: host-proven
commits: [763b3345]
files: [src/core/collision.cpp, tests/unit/hull_reference.h, tests/unit/test_collision.cpp]
games: [Mirror's Edge]
---
## Problem
In the tunnels before the Plaza a steel shutter comes down behind the player. When it closed through her while she
crouched under it, she stood still for up to three seconds, until the shutter had passed below her feet.

## Cause
A mover may end up inside the player. A start that is deep in a hull could only leave through its nearest plane, here
the underside of the shutter. It leans by .0008, so a horizontal step counted as a step into it, on every tick.

`FKConvexElem::LineCheck` (0x00dd2c84..0x00dd2f3c) has a branch for a start inside: when the way behind the box is longer
than the way out in front, and the move goes to that side within 26 degrees (cosine .9), the sweep passes.

## Change
`blocking_sweep` uses the same condition for a hull or a brush of Mirror's Edge, for a start deeper than two contact skins.

## Why it is safe
It only opens sweeps that start inside a hull. We measure the two ways on one triangle at a time, not on the hull, so the
moment can be a tick off. No recorded sweep that the PC closes was opened.

## Proof
`collision_box_leaves_a_closing_door_by_the_nearer_side` moves a box in and out of a made-up shutter and compares with
the reference of the PC function. Of 240 ways out 56 were closed, now 2, where the diagonal of a side passes the box.

Flight Start to Plaza, 18 seeds: the crouch under the shutter took 62 to 77 ticks, 72 to 150 before, and nobody stops
any more. In the recorded sweeps of seeds 1, 2 and 15, 148 more agree with the PC and none is lost.

## Limits and reuse
- A start inside that does not leave by the nearer side stops at once on the PC. Ours lets her out through the nearest
  plane too (.2 percent of the sweeps of Flight).
- For another UE3 game: a player held by a closing door or a lift is this rule.
