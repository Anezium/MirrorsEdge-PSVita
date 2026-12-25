---
title: A pawn that a scene carries begins and ends its touches
kind: rule
scope: engine
status: proposed
commits: [@@SHA@@]
files: [src/core/movement.cpp, src/core/me_matinee.h, src/core/natives_engine.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
Chapter 6 never ended. In its last scene she hangs under a helicopter, and the level waits until she touches a trigger on the way. Nothing touched it.

## Cause
A scene ties her to a bone. `me_place_attached` wrote her place and looked for no touch, and her own physics is off while she hangs there.
On the PC 0x00d1dad7 moves what hangs on a bone with `MoveActor` (0x00c12050). It begins the touches in the order of time (0x00c12edb), then ends
those that are over (0x00c12ee8), for every actor that collides.

## Change
After the bone has put a pawn somewhere else, the engine records that move and looks for the touches of the pawn, as after a step of its own.
Every touch of this engine is one of a pawn, so the props that hang on a bone need nothing.
`ME_CARRIED_OLD=1` gives the behaviour before on the host. `ME_CARRIED_LOG=1` writes each touch that begins or ends that way.

## Why it is safe
- Only a pawn whose bone moved it in this tick is looked at.
- The scenes that carry her stand in chapters 0 to 9, the list is in the report of the blockers. Ten chapter ends were read back to their events: only
  the one of chapter 6 needs such a touch.

## Proof
@@PROOF@@

## Gain
None in speed. One more search for touches in each tick in which a scene carries a pawn.

## Limits and reuse
- A trigger that is thinner than the way of one tick can be jumped, because the pairs are found at the end of the way. Volumes are swept.
- She does not stop at a wall on the way of the bone. The PC does.
- No action of the maps ties a pawn with `bHardAttach`, so that way of the PC was not compared.
