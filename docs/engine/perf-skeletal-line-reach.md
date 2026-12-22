---
title: Bound animated bodies before sampling the trace pose
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [ab0e8fb3, 964118fb]
files: [src/core/actor_collision.cpp, src/core/actor_collision.h, src/core/animtree.cpp, src/core/animtree.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
Short footstep traces built poses for bots across the room.

## Cause
The PC patrol meshes use physics bodies without a preliminary bounds test.
Their walking cylinders do not enclose animated arms. Sparse matrices still
require a full local pose for every candidate.

## Change
Reject a segment wholly outside any one face of a box around the actor.
Include mesh origin, component offset, pivot, both uniform scales, the longest
bone chain and the largest body offset plus extent. Keep the original order of
bodies, elements and ties inside the box. Clear cached physics asset extents
on unload and world teardown.

## Why it is safe
A trace used to build the pose from which a guard's ragdoll could start.
The [body release rule](rule-body-release-pose.md) in 6c9bc096 preserves
the previous tick's pending pose before an animation step that can release
the body. Keep that rule with the trace change.

A sampled pose uses actual local lengths. For a deferred pose follow the same
animation edges as the sampler. Start with the larger bind length at each
joint across both possible reference skeletons. Add all positive excursions
from the mesh bind lengths across the active clips. Translation interpolation
and positive blends are convex. Counting each excursion in full also covers
masks selecting different clips at successive joints. Allow two root lengths
when locks mix first-frame and current axes. Add one percent and one unit for
float rounding. Ignore the gate on ragdolls, attachments, inherited poses,
unsupported transforms, nonconvex weights, convex hulls and unbound meshes.

## Proof
Host ME_CHECK_SKEL=1 tested each rejected segment against a full independent
hit interval. Zero missed hits on Flight (6,321 rejects), Office with two
deaths (4,356) and patrol disarm, fire and drop (931). Fast, audit and both
slow flags together matched d0f1c149 on 16,488 Flight and 10,362 Office
frames, including exact position bits, heading, movement, checkpoints, death,
input, VM steps, calls and gameplay rows.

The patrol test sampled both disarm takes at 60 Hz and shot through the
widest middle fingertip towards its capsule. Forcing radius zero lost both
hands and the checker caught a skipped hit. All three released-body tests
verified the bypass at 30 and 60 Hz.

## Gain
### Host measurements
The host review measured 51 Office ticks starting at frame 6874, including
15 ticks with footsteps. With the touch audit off and all guards off screen,
instructions fell from 334.16 million to 311.46 million (6.8%). On the 19%
of frames that benefited, mean poses built per frame fell from 6.88 to 1.97.

Drawing a visible guard needs its pose anyway. With every guard drawn, the
combined tick and draw built 6.78 poses per frame before and 6.77 after.
The 6.8% figure describes the best case for the tick. Compare whole frames
on Vita with and without skel_slow.flag and verify skel_slow in boot.log.
Vita timing is pending.

## Limits and reuse
ME_SKEL_SLOW=1 selects the host reference. Only enabled on known bot rigs.
Cooked physics geometry must stay immutable. Future additive translations or
new controllers need their own bounds or must take the full path.
