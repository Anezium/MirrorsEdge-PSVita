---
title: How Matinee reads curves, fires events and gives back actors
kind: rule
scope: engine
status: host-proven
commits: [197a87b8, c2f9cb7c, 9e6a7469, 1b3a3e3a]
files: [src/core/matinee.cpp, src/core/matinee.h, src/core/movement.cpp, src/core/movement.h, src/core/actor_collision.cpp, src/core/actor_collision.h]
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
- When an action that has completed plays again, a relative move starts from the key at its current position, and the
  actor from where it stands. This holds for `Reverse` as for `Play`: a door that opened and completed closes from its
  open place. Before, it jumped by the length of the opening.
- An event key fires an output of the Matinee action itself, chosen by name. It does not look for a remote event.
- Going forward, keys in (previous, current] fire; going back, [current, previous). The first key is included once, at
  the first advance and at each loop.
- A looping Matinee never fires `Completed`.
- An actor moved by a track is in `PHYS_Interpolating` and gets its physics mode back at the end.
- Actors based on a moved actor move with it.

**Walking on a moving platform**

The retail movement path used to update only hard attachments and interpolating
children. A walking pawn lost its floor when a track lowered the platform by
more than the next ground probe could reach.

In Mirror's Edge, visit a walking pawn once when its current Base moves.
Apply the translation of the base. Unless bIgnoreBaseRotation is set, also
transform the saved world offset into the old frame and back through the
new frame and add the difference. Sweep the pawn by this displacement,
ignoring its own bases for this sweep. Ordinary walking still hits the floor.
The existing movement code refreshes RelativeLocation after the sweep.

This covers position for a walking pawn. View rotation, script callbacks
for base rotation and rollback after encroachment still need separate checks.

## Why it is safe
Exact limits replaced a small tolerance that fired a key early and then again.

## Proof
The PC executable contains the two movement branches at 0x00C127D1 through
0x00C12A54 and refreshes the offset at 0x00C12BF8 through 0x00C12C86.
The host test `matinee_me_carries_walking_pawns_with_a_rotating_and_descending_base`
uses a quarter turn from a nonzero starting yaw and a 44-unit descent.
It checks both rotation policies, the saved offset and an unbased pawn.
The two displacements and the saved offset failed before the change.
All three pass with the change. The actor sweep test checks that the same
obstacle blocks ordinary movement and stops being ignored after detachment.
In a 30 Hz host replay the pawn stayed on its base as it descended 43.6
units in one frame, then remained based for the next 25 frames. Previously
it fell behind immediately. PC gameplay measurements are pending.

Curve evaluator in the recompiled Xbox code of Alice (sub_82300E08). Unit tests in `tests/unit/test_matinee.cpp`.
Reverse after completion: the lift door of Flight closes on the PC at x 8397.5, 8422.5, 8445.4
(`tools/pc_oracle/tapes/sp01b_lift_death.tape`); ours went to 8296 and 8220 before, and now gives the PC values. Unit
test `me_flight_lift_button_works_after_a_death_and_leads_to_the_plaza`.

## Limits and reuse
Engine rules. Broken-tangent evaluation (`IMT_UseBrokenTangentEval`) and several actors for one group are not complete;
see [MATINEE.md](../MATINEE.md).
