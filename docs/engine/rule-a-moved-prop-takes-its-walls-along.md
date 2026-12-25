---
title: A loose prop takes its solid shape along when it moves
kind: rule
scope: engine
status: host-proven
commits: [2ae368ffb, d9a7d6edd, 0735fd798, 5fad68270]
files: [src/core/collision.cpp, src/core/me_rigid_body.cpp, src/core/me_rigid_body.h, src/core/me_factories.cpp, src/core/me_factories.h, src/core/kismet.cpp, src/core/world.cpp, src/core/world.h, src/core/natives_engine.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_loose_bodies.cpp]
games: [Mirror's Edge]
---
## Problem
Three faults of [the loose props](rule-loose-props-of-a-level.md), found by a reading of the code:
1. A prop that moved left its solid shape at its old place. With the office door 600 units higher she still stopped in the empty doorway, at
   x 5465 instead of 5856, and no line met the door where it was. In play the level takes the collision of this door away at its first blow against
   something solid, so there the wall stayed for a few ticks. A prop that keeps its collision left it for good.
2. `KActor.Reset`, which every checkpoint calls, gave a body to each prop of the level, also to those that nobody had touched. A prop that was put back in
   its flight kept its speed for the scripts.
3. A thing of a factory with `bSpawnInSameLevel` went into the persistent level. It stayed when its level left, and a restart made a second one.

## Cause
1. The cooked shapes that follow their actor were those of `InterpActor` alone. `KActor` is its sister under `DynamicSMActor`.
2. Each native of the body made the body before it looked whether there was something to do.
3. The flag was not read.

## Change
1. The shape of every `DynamicSMActor` follows its actor: place, turn and scale are read at the time of the question, whether a script, Kismet or the body
   moved it. In the octree such a thing lies in one cell, as everything that is not static does on the PC.
2. `SetRBLinearVelocity` and `SetRBAngularVelocity` with zero, `SetRBPosition`, `SetRBRotation` and a blast out of reach leave a sleeping prop without a
   body. `PutRigidBodyToSleep` asks for no body, and sets the speed of the actor to zero.
3. A factory with the flag makes its thing in the level of its action (0x00ee1a67). Without the flag it stays the persistent level (0x00ee1adf).

## Why it is safe
- A prop at rest gives the same shape as before: the cooked box is used until a field of the pose differs.
- Six factories of the 641 packages set the flag: `Boat_Deck_Spt` 140 to 142, `Factory_Roof-Lbay_Spt` 1 and 2, `Subway_MoPu_Spt` 2.

## Proof
Measured on the host, on me/gameplay-g20 7eb1b573 with this change merged.

| Unit case | Without that repair | With it |
|---|---|---|
| `me_flight_the_loose_door_of_the_office_leaves_no_wall_behind` | red, 3 checks: the empty doorway stops a line and her, the door 600 units higher stops nothing | green |
| `me_loose_prop_put_back_leaves_no_body_and_no_speed` | red, 2 checks: the prop keeps a body it did not need | green |
| `me_loose_prop_of_a_factory_belongs_to_the_level_that_asks` | red, 6 checks: all three things of `Boat_Deck_Spt` stand in the persistent level | green |

168 cases that touch loose props, doors, movers, factories and templates: 143 pass, 19 are skipped because their packages are not on this machine,
2 names belong to another test program. Three fail on 7eb1b573 as well, because the cook of the trial lacks one character (`undrawn`). One was the
first form of the door case, which is corrected. 107 cases of the collision pass. Two of them made up an `InterpActor` without a parent and failed at
first; in `Engine.u` both `InterpActor` and `KActor` stand under `DynamicSMActor`, and the cases say so now.

Plays of the same route and seed, the head before against the repaired program:

| Chapter | Ticks | State, skin and aircraft | Checks of the movers |
|---|---|---|---|
| Flight | 16,965 | the same in every tick | 451,609 casts, 4,886,052 poses, 0 differences; 13,409,636 pose probes, 0 differences |
| Edge, up to `Rooftop_Action` | 8,876 | the same in every tick | 363,899 casts, 717,759 poses, 0 differences; 1,912,140 pose probes, 0 differences |

Both programs die at the same ticks, once on the Flight and three times on the Edge, where the play ends. No prop moves near her in these two plays,
so they prove that nothing else changed. The unit cases prove the repair.

## Gain
None in speed. The number of shapes that are asked for their place grows by the loose props of the level. Its cost on the console is not measured.

## Limits and reuse
- The rat that the storm drain makes has no flag. The PC too makes it in the persistent level, so it stays there when the level is loaded again.
- A prop pushes nobody: she and other bodies stop at it, it does not stop at them.
- `KAsset` has no cooked shape, so nothing changes for it.
