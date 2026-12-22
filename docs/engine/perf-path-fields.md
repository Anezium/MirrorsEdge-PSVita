---
title: Bind navigation fields per search and group walking sweeps
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [81e6fa7c]
files: [src/core/me_navigation.h, src/core/me_navigation.cpp, src/core/me_trace.h, src/core/me_path.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, src/vita/me_main.cpp, tools/me_pad_bench.cpp]
games: [Mirror's Edge]
---
## Problem

One controller can retry a blocked route and walk probe every tick.

## Cause

The search resolves the same property names across the whole navigation list. Each walk sweep rechecks every mover pose.

## Change

Resolve node and reach-spec properties lazily per class inside the search. Use one fresh sweep batch for each walk. path_slow.flag selects named access and separate sweeps.

## Why it is safe

Keep every search and every sweep. No script runs between the walk sweeps. Only scalar navigation links and ints use direct stores. All booleans still go through World::set_bool. The route and users are always read live.

## Proof

ME_CHECK_PATH=1 saves the original node bytes, runs the named search, restores and compares the selected node and every written node block after the bound search. The retail directed route test passed including transient cost consumption. Both modes matched all 3,930 frames against aeb0ff5f with ME_CHECK_BINDINGS=1 and byte comparisons of draws, trace and props. Vita cross-build passed.

## Gain

Host Plaza 796–899, medians of three alternating runs of me_pad_bench with ME_TIMERS=1. Search fell from 143 to 106 µs and walk from 152 to 135.5 µs. Vita not measured.

## Limits and reuse

No result survives the call. If the walk ever dispatches script, split the batch there. Re-cook after core changes.
