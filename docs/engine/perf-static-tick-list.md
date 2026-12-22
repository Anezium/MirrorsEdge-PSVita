---
title: Keep the non-static tick order between actor changes
kind: perf
scope: engine
status: host-proven
commits: [8ff05f80]
files: [src/core/world.cpp, src/core/world.h, src/core/vm.cpp, src/core/actor_collision.cpp, tests/unit/test_player.cpp]
games: [Mirror's Edge]
---
## Problem

Thousands of static actors enter the snapshot each frame and fail the tick eligibility check.

## Cause

The full actor array was copied and scanned even while membership was stable.

## Change

Keep the full snapshot and ordered indices of non-static actors. Rebuild on actor list revision or a bStatic store. Remove the actor prefetches and keep the early teleport collider check.

## Why it is safe

World::set_bool and VM bool assignment flag stores to Actor.bStatic. If a callback changes the flag, resume the unfiltered snapshot at the next slot. Spawns enter the next snapshot. Recheck liveness, static and level flags at dispatch.

## Proof

Run amr_unit_tests world_static_tick_snapshot_handles_callback_edits in both modes. It passed. Compare every me_pad_bench frame against d53929b7 for roof30 (970), e3 (240), cp_plaza (900), paper (900) and move30 (920). State hashes matched. Vita cross-build passed. Times are medians of three per-run frame medians on a shared WSL host during concurrent builds.

## Gain

| Scene | Host tick (us) | Vita |
| --- | --- | --- |
| Rooftop | 2321.6 → 2106.8 | not measured |
| E3 | 2428.1 → 2440.5 | not measured |
| Plaza | 1938.0 → 1559.7 | not measured |
| Paper | 650.2 → 626.5 | not measured |
| move30 | 2109.8 → 1933.0 | not measured |

## Limits and reuse

Mirror’s Edge only. New native writes to bStatic must use the setter or notify the world. Re-cook data after changing core.
