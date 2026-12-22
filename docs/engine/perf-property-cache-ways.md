---
title: Give hot property names two ways per set
kind: perf
scope: engine
status: host-proven
commits: [aaf30ed8]
files: [src/core/world.cpp, src/core/world.h, tests/unit/test_player.cpp]
games: [Mirror's Edge]
---
## Problem

Competing spellings evicted names before the next property lookup. The baseline had 256 direct-mapped slots.

## Cause

World::prop_of hashes the address of the name. A collision used to reset all four class bindings.

## Change

Use 512 sets with two ways each. On a hit or insertion, nominate the other way for eviction.

## Why it is safe

Keep the spelling comparison for mutable buffers, the exact class test, cached misses and the generation and binding revision checks. Clear both ways on invalidation.

## Proof

Run amr_unit_tests world_property_cache_rechecks_both_colliding_spellings. It passed. Count non-null prop_of queries after refresh_property_cache and class hits at the early return in separate host builds before and after the cache change. Replay me_pad_bench with the five wave5-props tapes, including startup. All frame hashes matched. Vita cross-build passed.

## Gain

| Scene | Host hit rate and tick (us) | Vita |
| --- | --- | --- |
| Rooftop | 79.72% → 96.42%, 1292.1 → 1342.1 | not measured |
| E3 | 79.61% → 97.04%, 1048.4 → 895.0 | not measured |
| Plaza | 83.40% → 96.43%, 1053.9 → 764.0 | not measured |
| Paper | 88.78% → 96.61%, 437.0 → 431.4 | not measured |
| move30 | 77.78% → 97.55%, 1514.0 → 1396.5 | not measured |

## Limits and reuse

Rooftop tick time rose by 50 us despite the hit-rate improvement. The apparent 27% Plaza reduction is likely affected by host noise. Neither timing establishes a device gain. Pointer layout affects conflicts. Timings are medians of three per-run frame medians on a shared WSL host with concurrent builds. Additional storage is 768 entries plus 512 victim indices per world. Re-cook data after changing core.
