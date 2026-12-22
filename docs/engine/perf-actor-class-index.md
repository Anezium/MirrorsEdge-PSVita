---
title: Index the actor list by class for foreach iterators
kind: perf
scope: engine
status: host-proven
commits: [793ca19c, 48d0e0bc]
files: [src/core/world.cpp, src/core/world.h]
games: [Alice]
---
## Problem
`foreach AllActors` and `DynamicActors` read every actor of the level to return none or two. On the Alice
console profile of ee0dbed they cost 0.198 and 0.243 ms per call, 0.84 ms of a 3.91 ms player tick
(`docs/TICK_COST.md`).

## Cause
Each of the 550 actors was loaded from memory only to test its class.

## Change
- `World::actor_classes()` is a compact array of classes, parallel to `actors()`.
- `class_is_a(class, base)` remembers its answer in a 512-entry table.
- `World::next_actor_of_class(base, &cursor)` builds, on first use, the ordered list of slots whose class
  matches, then finds the next slot from the cursor by binary search. The cursor stays a position in the
  full actor list.

## Why it is safe
A class test has no side effect, so it can move before the liveness and `bStatic` tests without changing the
result or the order. The slot lists are dropped on adoption, removal and unload; a spawn appends to the
lists it matches. Keeping the full-list cursor preserves what happens when the loop body spawns or destroys.
Live flags are never cached. The ancestry table is dropped when `linker_generation()` changes.

## Proof
793ca19c: 900 raw bit rows and both `amr_run` CSVs identical. Property blocks read by the four scans:
1,980,588 -> 1,920 over 900 ticks. `tests/unit` compares the index with a manual scan across spawns,
destructions and property changes.

## Gain
| Scene | Host (Apple M5) | Vita |
|---|---|---|
| Alice L1, `DynamicActors` | 2.2 -> 1.4 us per call (793ca19c) | before: 0.198 ms per call; after: not measured |

## Limits and reuse
No game assumption. Any native that scans actors by class should use `next_actor_of_class`.
Detail: [TICK_COST.md](../TICK_COST.md), [DE_TICK.md](../DE_TICK.md).
