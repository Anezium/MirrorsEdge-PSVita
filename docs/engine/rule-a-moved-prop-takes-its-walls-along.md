---
title: A loose prop takes its solid shape along when it moves
kind: rule
scope: engine
status: host-proven
commits: [@@SHA@@]
files: [src/core/collision.cpp, src/core/me_rigid_body.cpp, src/core/me_rigid_body.h, src/core/me_factories.cpp, src/core/me_factories.h, src/core/kismet.cpp, src/core/world.cpp, src/core/world.h, src/core/natives_engine.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_loose_bodies.cpp]
games: [Mirror's Edge]
---
## Problem
Three faults of [the loose props](rule-loose-props-of-a-level.md), found by a reading of the code:
1. A prop that moved left its solid shape at its old place. The office door that lies on the floor still stopped her in the empty doorway, and she
   walked through it where it lies.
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
@@PROOF@@

## Limits and reuse
- The rat that the storm drain makes has no flag. The PC too makes it in the persistent level, so it stays there when the level is loaded again.
- A prop pushes nobody: she and other bodies stop at it, it does not stop at them.
- `KAsset` has no cooked shape, so nothing changes for it.
