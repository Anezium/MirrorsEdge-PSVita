---
title: Spread script level restarts and departure checks across display frames
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [c3cd49950]
files: [src/core/linker.cpp, src/core/linker.h, src/core/streaming.cpp, src/core/streaming.h, src/core/me_sp01.cpp, src/core/me_sp01.h, tests/unit/test_streaming.cpp, tests/unit/test_me_respawn_reload.cpp, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem
A death can keep the Vita game thread busy for seconds. A single level leaving during play can also cost half a second.

## Cause
The live restart used the same frame-zero drain as a cold checkpoint. This bypassed the streaming budget for the
entire group of visible script levels. A detached package also restored all missing instances in one transfer.
On departure, the check for foreign packages required by retained metadata could walk the entire transitive graph
after the [local preflight](perf-departure-code-check.md). The g28 Chapter 3 trace attributes 488,940 and
474,091 microseconds to detach at frames 11794 and 17885. Both departures recorded zero card reads.

## Change
The live timed stream keeps the same selected levels and native data until the restart finishes. It requests their
departure, waits for collision and volumes to leave, forgets spent touches, and requests their return. The display
and audio keep ticking at the barrier. A cold checkpoint still drains immediately.

The linker keeps a cursor over the missing instances and returns the original tables to readers between batches.
Each member transfers separately. As in the synchronous loader, new providers receive slots before the missing
instances of retained packages. Callbacks use descriptor order. The complete group creates inherited meshes before any
BeginPlay callback can create another component. The level flags change together before the first notification.
The outgoing dependency walk keeps its visited slots, work list and layouts until the final clear. It tests the
clock every 16 visits. Each display frame can resume the same walk while the world clock stays still.

## Why it is safe
The source and table checks, provider revision, retained fields, alias order and VM safe point still apply.
Private instances receive IDs only at transfer. The world, VM and linker release references in a single clear.
Later frames reclaim the unreachable memory. The checkpoint callback requires every selected level and collision.

## Proof
`me_departure_dependency_budget_and_repeated_reclaim` follows a cyclic graph to a foreign provider with changing
budgets, then reclaims and reloads the package eight times and checks slot reuse.
`me_campaign_cranes_departure_keeps_the_level_until_the_last_check` uses the retail chapter table and both SP03 maps.
It compares the order of returned slots and the retained provider list with the synchronous clear.
`me_respawn_reload_peak_and_checkpoint` compares the same Flight death through both paths, including the checkpoint,
the world state, the peak number of transfers per tick, the single publication and the elapsed peak. Starting each
level separately changed 375 rows in Office. Grouped startup matched all 163,527 objects and 9,035,496 property
values. Chase and Avenue also matched after restoring provider order. Each held tick advances the mixer by
1,600 stereo frames at 48 kHz while the world keeps the same frame.

## Gain
Host (Linux Release, one paired run) reduced the peak from three or four transfers to one.

| Case | Immediate peak (µs) | Sliced peak (µs) |
|---|---:|---:|
| Office_AfterCS | 142,114 | 27,308 |
| Chase_SoftLanding | 125,911 | 22,415 |
| Avenue | 140,042 | 40,381 |
| Cranes_Off_Spt departure | 23,265 | 1,169 |
| Cranes_Roof_Spt departure | 36,998 | 721 |

Flight used 8,192 records and a 4 ms target. The comparison also passed with the package worker and
`ME_GC=check`. The two Cranes tests limited each step to 256 visits and a 1 ms target. Their walks visited
65,364 and 65,312 objects respectively. The timing varies with host load and file caching.
Vita measurements after this change are pending.

## Limits and reuse
An individual property, alias resolution, the logical clear and the two startup passes are indivisible. A deadline
is a yield target. Total time behind the fade and audio underruns require a console trace. The lines
`stream dependencies` and `script levels reloaded` record slice counts and peak work in microseconds.
