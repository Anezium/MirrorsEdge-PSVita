---
title: Bind navigation fields per search and group walking sweeps
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [81e6fa7c, HEAD]
files: [src/core/me_navigation.h, src/core/me_navigation.cpp, src/core/me_trace.h, src/core/me_path.cpp, src/core/me_path_fields.h, tests/unit/test_me_sp01_kismet_ai.cpp, src/vita/me_main.cpp, tools/me_pad_bench.cpp]
games: [Mirror's Edge]
---
## Problem

One controller can retry a blocked route and walk probe every tick.

## Cause

The search resolves the same property names across the whole navigation list. Each walk sweep rechecks every mover pose.

## Change

Bind one layout per node or reach-spec class per search, with a smaller layout for nearby anchors. Reuse the row for every field on that object. The inlined cost calculation reads live values, including the old path, limits and traffic. Each walk groups mover sweeps. path_slow.flag selects named access, separate sweeps and the original 64-row table.

## Why it is safe

Keep every search and every sweep. No script runs between the walk sweeps. Binding never interns optional names. Missing fields take the same named access on first use. Direct stores cover scalar navigation links, ints and search flags. Changed bits call World::note_bool_store. References into the class table survive growth. The route and users are always read live.

## Proof

ME_CHECK_PATH=1 saves the original node bytes, runs the named search, restores and compares the selected node and every written node block after the bound search. The retail directed route test passed including transient cost consumption. The randomized test also compares 1,500 routes and 4,500 reachability probes, including moved doors. Both modes matched all 3,930 frames against aeb0ff5f with ME_CHECK_BINDINGS=1 and byte comparisons of draws, trace and props. Vita cross-build passed.

## Gain

Host Plaza 796–899, medians of three alternating runs of me_pad_bench with ME_TIMERS=1. The first implementation reduced search from 143 to 106 µs and walk from 152 to 135.5 µs. Independent review measured 137 to 101 and 147 to 132 respectively. That left most of the tail cost. Vita not measured.

## Limits and reuse

No result survives the call. If the walk ever dispatches script, split the batch there. Re-cook after core changes.
