---
title: Ask only the events that hear the end of an actor
kind: perf
scope: engine
status: host-proven
commits: []
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/world.cpp, src/core/world.h, src/vita/me_main.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
On the Vita the tick that ends the policemen of `Escape_Off_Spt` spends 46.7 ms on it. Nine policemen are 103 destroyed
actors: each has a controller, a weapon and more. About 12 ms of it (computed from the shares on the host) looked for
Kismet events.

## Cause
For each destroyed actor, the list of all events was copied and read, for a dead one twice, to find its
`SeqEvent_Death` and `SeqEvent_Destroyed`. Most levels have none.

## Change
`Kismet` keeps the events of these two classes in a second list. `register_event` adds to both lists, the departure of a
level takes out of both.

## Why it is safe
- The second list has the order of the first, so the events fire in the same order.
- The class of an event never changes. Its `Originator` can, so it is not in the list: it is read at each question.
- The handlers are read from a copy, as before, because an event can add or remove others.

## Proof
- `me_flight_policemen_leave_with_the_team_of_their_level`: 24 actors end and no event is read. With `ME_EVENTS_SLOW=1`
  14,208 are read and the case fails.
- `me_flight_story_streams_each_zone_from_the_one_before` compares the list with the full one in every tick.
- `ME_CHECK_DESTROY=1` does the same at each destroyed actor, on seeds 1 to 3 of Flight, seeds 1 to 3 of a
  route with deaths and the three `level_resident_flight` cases.
- Flight with fixed arrivals: the same state on seeds 1 to 3, with and without the switch.

## Gain
Same binary, new and old arm at the same time on the host, two rounds:

| End of the policemen | Kismet events, host |
| --- | --- |
| `Escape_Off_Spt`, 103 actors | 434 to 452 -> 16 to 18 us |
| `Escape_St1_Spt`, 69 actors | 375 to 381 -> 8 to 9 us |

About 12 of the 46.7 ms on the Vita, computed from these shares. Not measured there yet.

## Limits and reuse
`events_slow.flag` on the Vita and `ME_EVENTS_SLOW` on the host read all the events again.
