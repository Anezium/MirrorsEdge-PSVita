---
title: The clip of a missed disarm carries her
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [3546ab16]
files: [src/core/me_parkour.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
She grabbed at nothing and stayed on the spot. On the PC the move takes her forward.

## Cause
`TdMOVE_Disarm.StartMiss` turns on root motion and plays `SnatchFail`. The slot that plays the clip drops its root, and the code that
gives the root back (`take_root_motion`) did not know this move.

## Change
The root of `SnatchFail` is kept, and move 18 takes it while that clip plays. A disarm that succeeds does not use root motion.

## Why it is safe
Only move 18 is concerned, and only while `SnatchFail` plays. **It moves the game, as on the PC**: she goes forward when she misses.

## Proof
`me_flight_a_missed_disarm_carries_her_forward`: 45.54 units forward, 0 sideways, 0 up, in 24 ticks, then she walks. Before: 0 units.

Cases of the player, against the old core with the tests of `me/pickup-touch`: 322 in common, none newly red, 13 red with both.

## Limits and reuse
- The distance is that of the clip. No recording of the PC has a missed disarm, so the place was not compared.
- Any clip that carries a pawn has to be named here. A clip played in root motion mode 3 by another move stays on the spot.
