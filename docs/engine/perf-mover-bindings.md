---
title: Reuse mover transforms and level indices
kind: perf
scope: engine
status: host-proven
commits: [af815b32]
files: [src/core/scene_binding.cpp, src/core/scene_binding.h]
games: [Mirror's Edge]
---
## Problem

E3 synchronizes 221 bindings every snapshot. Host sync took 193 us.

## Cause

SceneBindingPlan::sync repeated reflection, transform math and two level lookups on unchanged rows.

## Change

Bind the mesh and transform offsets and flag masks per target. Reuse the delta when all 40 bytes of location, rotation and scales match. Validate the cached level index against the current name.

## Why it is safe

A world or binding revision change forces lookup. Class IDs, path parts and component ownership still guard slot reuse and runtime renames. Check liveness, hidden bits and loaded/visible every frame. Unsupported layouts use binding_state.

## Proof

Run the host target `me_pad_bench ROOT STAGE CHAPTER PAD FRAMES` with the
FRA banks and the wave5-props tapes. Use SP01a for roof30 (970 frames) and
SP01b for e3 (240), cp_plaza (900) and paper (900). Each time below is the
median of three per-run frame medians in microseconds on a shared WSL host.
Concurrent builds affect these numbers. Compare the final state hashes in
that order against 9f443fd0 with the harness from 051519f1. They matched
`ac85417f274ff370`, `fb37e2f1cb751d89`, `ada9366d14050a79` and `c1983a8e599a7ae6`.

Set `ME_CHECK_BINDINGS=1` for the separate correctness run. All 3,010 frames matched
the uncached sync for both flags and every matrix byte. Omit the variable for timing.

## Gain

| Scene | Host bind_us | Vita |
| --- | --- | --- |
| Rooftop | 69.80 → 24.49 | not measured |
| E3 | 192.58 → 20.79 | not measured |
| Plaza | 74.70 → 16.19 | not measured |
| Paper | 172.90 → 18.49 | not measured |

## Limits and reuse

Applies to ME InterpActor layouts. Revisit the raw key when collision_actor_transform changes. A core edit requires a data recook.
