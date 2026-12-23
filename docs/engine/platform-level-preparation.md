---
title: Prepare the next levels in the free time of a frame and keep them across departures
kind: platform
scope: engine
status: host-proven
commits: [71ee733a, 586fb982, 21fe0a79, 658351ad, 04368c66]
files: [src/core/streaming.h, src/core/streaming.cpp, src/core/linker.cpp, src/core/linker.h, src/core/async_package_loader.cpp, src/core/async_package_loader.h, src/core/me_sp01.cpp, src/vita/me_sp01_vita.cpp, src/vita/scene_app.cpp, tools/console_stream_model.py, tools/me_console_stream.h, tools/flight_stream_route.py, tools/routes/flight.stream-ahead.txt, tools/routes/flight.console-stream.txt, tests/tool/test_flight_departures.py, tests/unit/test_me_campaign.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
On the console the story of Flight [waited for its levels](rule-block-while-loading.md) three times in the middle of the
map: 1.3 to 2.3 s at the vent and after the second lift, 14 s on the stairs to the plaza. The host never showed it.

## Cause
- A hint started `Escape_R1` and `Escape_Plaza` early, but another level left before they were finished and the work was
  thrown away: `Escape_R1` after 1,352 frames, `Escape_Plaza` after 1,924.
- The package reader could only use core 2. During play it got about a tenth of it: 14.3 s for `Escape_Plaza` ahead
  against 3.4 s on demand, for the same bytes.
- A hint had 128 records per tick and nothing after a tick above 40 ms, whatever the frame had left. The levels that the
  game had already asked for were read one after the other, each after the arrival of the one before.
- The host counts records and reads from a fast disk, so every level was in time there.

## Change
The optional `E0/stream-ahead.txt` lists one visible level and one target per line. For Flight, copy
`tools/routes/flight.stream-ahead.txt`: 13 lines, for `Escape_R1`, the connector to the second lift, the four levels
behind that lift and the seven of the plaza. Remove the file to have no hints.

`Streaming::prepare_ahead` runs in each tick in which no level is between two of its visits. It gives the rest of the
slice time to the levels that the game asked for, in plan order, then to those of the hints. One level is read at a time
and at most 32 MiB wait. A second reader fetches the meshes of a prepared level, so that the body of the next one does not
hold it back. The slice time is what the frame has left, 1 to 18 ms. The reader runs on any core, below the game.

The order of the visits, and the ticks between them, are those of the [PC](rule-stream-visits.md).

A preparation survives a departure. It binds only objects that outlive every level: an import or a template that can
leave stops it. When its turn comes the owner checks its package object, looks up its imports again if the linker
changed, and compares the templates that it copied. After a miss it builds the level again from the package in memory.

A level with code is prepared to the end as well. Its scripts name objects by slot, and a departure changes the free
slots. `Linker::plan_object_ids` gives each object the slot that it will get and writes it into the scripts. A planned
slot is free in the live linker, so no operand for a live object can have the same number.

Without a slice time the host counts records. `paced` in the hint file charges what was prepared against the
allowance after the request, so a level arrives in the tick of a cold read. A held world ignores that debt.

Names can be interned early. Objects, collision, actor lists and script registrations stay outside the world. A
checkpoint restore drops the preparations, and their triggers start them again.

## Why it is safe
A hint creates no request, no ticket and no loaded level. The visits and their order come from the game alone. A failed
preparation costs time, never the route.

## Proof
`tools/console_stream_model.py` turns the logs of a console run into the cost of each record, the frames of each read
and the time left per tick. With `ME_STREAM_CONSOLE` the route player streams at that speed, the same each time.

| Flight route with the console's delays | Before | After |
|---|---|---|
| Discarded preparations | `Escape_R1` f9254, `Escape_Plaza` f17902 | none |
| Held at the vent | 523 ticks | 0, last level 329 ticks before |
| Held after the second lift | 54 ticks | 0, last level 99 ticks before |
| Held on the stairs to the plaza | 380 ticks | 0, last level 395 ticks before |
| Arrivals of the first lift | 769 ticks | 361 ticks |

The console had discarded the same two levels, at f9316 and f18927. With a reader 1.5 times slower the vent holds for 2
ticks, twice slower for 49. These runs were made on e0d0872e and the change on top of it.

Without delays the route gives the same values in every row and the same 43 publications in the same ticks as
before, with 8192 and with 512 records.

- `test_console_delays_hold_no_level`: the whole route at the console's speed and 30 % below it, no wait and no discard.
- `test_prepared_level_survives_eight_clears`: rows equal with one hint and with all of them.
- `me_campaign_prepared_code_gets_its_final_slots`: every script operand of `Escape_Plaza_Spt` names the same object
  after a cold read and after a preparation that another level's departure moved to other slots.
- `me_flight_death_before_the_preparation_is_ready` and its three neighbours.

## Gain
No wait in the middle of the map on the host with the console's delays. The free cores are not in that figure. The
console has not played it yet.

## Limits and reuse
The figures of the model come from two plays of one route. The hints are for the way through Flight without a detour: a
player who runs a shorter way can still meet a wait. For another chapter, write hints whose trigger is visible at least
as long before the request as the model needs, and run the same test.
