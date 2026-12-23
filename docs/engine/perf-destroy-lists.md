---
title: Look for a destroyed actor at the end of the lists it joined
kind: perf
scope: engine
status: host-proven
commits: []
files: [src/core/world.cpp, src/core/world.h, src/vita/me_main.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The same tick as in `perf-destroy-events`. About 14 ms of it (computed from the shares on the host) took the 103 actors out
of the lists of actors.

## Cause
Each destroyed actor was searched in the actor lists of all levels, from end to end, and three times in the list of the
world.

## Change
- An actor made by script joins its lists at the end, once. The search starts there and stops at the actor.
- The first list is that of the persistent level: `Kismet::own_streamed_actor` can move an actor to another level after
  its spawn, but its slot stays. Then comes the list of its present level, and at last all of them.
- An actor of a package is searched in the whole list of its level.
- The slot found in the list of the world is used for both arrays and for the removal.

## Why it is safe
The same slots are emptied and the order of the others does not change.

## Proof
- `me_flight_policemen_leave_with_the_team_of_their_level`: 24 actors, 1,140 slots read. With `ME_LEAVE_SLOW=1` 175,783,
  and the case fails.
- `ME_CHECK_DESTROY=1` reads all lists after each removal and stops when the actor is still in one. It ran on
  seeds 1 to 3 of Flight, seeds 1 to 3 of a route with deaths and the three `level_resident_flight` cases.
- Flight with fixed arrivals: the same state on seeds 1 to 3, with and without the switch.

## Gain
Same binary, new and old arm at the same time on the host, two rounds:

| End of the policemen | Lists of actors, host | Whole end with `perf-destroy-events`, host |
| --- | --- | --- |
| `Escape_Off_Spt`, 103 actors | 448 to 542 -> 27 to 28 us | 1609 to 1766 -> 778 to 924 us |
| `Escape_St1_Spt`, 69 actors | 253 to 270 -> 17 us | 1328 to 1331 -> 565 to 697 us |

About 13 of the 46.7 ms on the Vita, computed from these shares. Not measured there yet.

## Limits and reuse
`leave_slow.flag` on the Vita and `ME_LEAVE_SLOW` on the host read the lists from end to end again.
