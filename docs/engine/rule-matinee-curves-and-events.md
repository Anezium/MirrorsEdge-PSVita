---
title: How Matinee reads curves, fires events and gives back actors
kind: rule
scope: engine
status: host-proven
commits: [197a87b8, c2f9cb7c, 9e6a7469]
files: [src/core/matinee.cpp, src/core/matinee.h]
games: [Alice, Mirror's Edge]
---
## Problem
Event keys at time zero fired twice or never, and camera moves drifted from the original.

## Cause
The meaning of key modes and the limits of time intervals are only in native code.

## Change
- Curve modes: 0 linear, 2 constant (takes the first key), 1, 3, 4 and 5 cubic Hermite with the **stored** tangents
  multiplied by the length of the segment. The cook has already computed automatic tangents.
- `EulerTrack` holds roll, pitch, yaw in degrees.
- Moves relative to the start turn the offset by the first rotation of the actor.
- An event key fires an output of the Matinee action itself, chosen by name. It does not look for a remote event.
- Going forward, keys in (previous, current] fire; going back, [current, previous). The first key is included once, at
  the first advance and at each loop.
- A looping Matinee never fires `Completed`.
- An actor moved by a track is in `PHYS_Interpolating` and gets its physics mode back at the end.
- Actors based on a moved actor move with it.

## Why it is safe
Exact limits replaced a small tolerance that fired a key early and then again.

## Proof
Curve evaluator in the recompiled Xbox code of Alice (sub_82300E08). Unit tests in `tests/unit/test_matinee.cpp`.

## Limits and reuse
Engine rules. Broken-tangent evaluation (`IMT_UseBrokenTangentEval`) and several actors for one group are not complete;
see [MATINEE.md](../MATINEE.md).
