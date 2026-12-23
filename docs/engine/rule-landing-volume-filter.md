---
title: Use the moving pawn's volume filter when fitting a landing
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [0f5c5bae, f54d5b17]
files: [src/core/natives_engine.cpp, src/core/collision.cpp, src/core/level_collision.cpp, src/core/movement.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_collision.cpp]
games: [Mirror's Edge]
---
## Problem
At the edge of the Office roof in Flight, a player who tucked her legs
during the jump moved sideways on contact and fell into the vent.

## Cause
The small support probe missed the edge. The expanded landing check then
saw an AI-only volume that movement had ignored. It treated the middle
slice of the cylinder as blocked and moved the player diagonally.
The PC volume tests at 0x0122d1b0 and 0x01233460 already inform the
movement filter introduced in 0f5c5bae.

There was a second problem on the next tick. The landing callback
restored the cylinder from half-height 61 to 90 and raised its centre.
The walking part of the same tick still measured floor distance with 61,
pulling the player back down to z 13216.15.

## Change
Pass the same actor filter to the overlap and sweep parts of FindSpot.
Re-read the pawn shape after Landed before using the remaining tick time.

## Why it is safe
Only the Mirror's Edge placement path requests this filter. A rejected
triangle does not end the overlap search. Other callers keep their previous
point checks. Walking reads the live cylinder even if the script changes
it during the transition.

## Proof
The PC recording 2026-12-22_202832_Start supplies the starting position,
velocity and time step at the end of tick 8776. The test
`me_flight_roof_edge_landing` measures the result of tick 8777.

| Centre | PC | 0cb26aa7 placement | Corrected physics |
| --- | ---: | ---: | ---: |
| x | 4118.477 | 4094.293 | 4118.477 |
| y | 1533.182 | 1557.247 | 1533.182 |
| z | 13222.100 | 13213.748 | 13222.100 |

All three placement checks failed before the change.
`collision_point_filter_keeps_searching_for_a_blocking_surface` checks
a rejected volume and an accepted floor at the same point.

## Limits and reuse
The test supplies the recorded horizontal velocity after the random recovery
impulses. It does not compare the random sequence. In the 30 Hz replay the
approach from y 1560.6 reaches z 13242.78 on foot and z 13244.93 one tick
later. The PC already has its walking clearance on tick 8778. A different
takeoff from y 2104.6 still misses the roof. No console run.
