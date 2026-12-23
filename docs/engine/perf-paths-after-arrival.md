---
title: Enter the paths of an arriving level in the ticks after it
kind: perf
scope: engine
status: host-proven
commits: [8551acf7]
files: [src/core/linker.cpp, src/core/linker.h, src/core/streaming.cpp, src/core/streaming.h, src/vita/me_main.cpp, tests/unit/test_streaming.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The tick that takes over a prepared level cannot be cut, and it grows with the level: 14,094 objects for `Escape_R1_Spt`.

## Cause
88 % of that tick copied the paths of the level, one by one, from its private path index to the index of the game.

## Change
- The index of the game takes the private index as a whole and enters its paths later. Each tick enters some of them.
- With a clock, a tick gives them 1 ms, or half of its free room when that is more. Without a clock it enters 512.
- A question about a path enters that path first.
- An object whose path changed on arrival (129 of 227,031 on Flight) enters at once. If such a path is also in the
  private index, the whole level enters at once, in the old order.

## Why it is safe
Objects with the same path keep their order: those of the game first, then those of the level. Every lookup, addition
and removal gives the answer that it gave before. The next level, and any departure, first enters what is left.

## Proof
- `streaming_path_index_absorbs_a_level_and_enters_it_later` runs 40 rounds of random steps on this index and on one that
  enters each path at once, and compares every answer.
- `me_flight_arriving_level_enters_its_paths_later` checks that paths are left for later ticks and that all are in soon
  after. It fails with `ME_PATHS_AT_ONCE=1`.
- Flight with fixed arrivals: the same state on seeds 1 to 3, with and without the switch.

## Gain
| Part | Host | Vita |
| --- | --- | --- |
| Paths and object numbers, 43 levels of a Flight run | 54.2 ms before, 5.8 ms after | not measured |
| The same for `Escape_R1_Spt` | 3.05 ms before, 0.39 ms after | not measured |

The later ticks spend 55.2 ms in total, over 467 ticks, at most 0.45 ms in one.

## Limits and reuse
The private index stays in memory until its last path is entered. `paths_at_once.flag` on the Vita and
`ME_PATHS_AT_ONCE` on the host bring back the single tick.
