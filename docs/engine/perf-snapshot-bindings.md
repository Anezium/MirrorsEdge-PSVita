---
title: Overlap bound mover checks with character capture
kind: perf
scope: engine
status: host-proven
commits: [7ad09431, d2267eb9]
files: [src/core/scene_binding.cpp, src/core/scene_binding.h, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/scene_app.cpp, src/vita/scene_app.h, tools/me_pad_bench.cpp]
games: [Mirror's Edge]
---
## Problem

After the render join, character capture waited for all mover checks to finish.

## Cause

Full resolution can touch the name and property caches owned by the game thread. The render owner was idle during capture.

## Change

Submit the bound pass directly to the joined render owner. Keep player, guard, prop and weapon capture on the game thread. Join before publishing visibility. Construct changed transforms with the bound fields and collision_rot_axes. A new layout or stale binding sends the full sync back to the game thread.

## Why it is safe

The game cannot tick or stream during this call. The worker reads existing offsets, object identities, actor slots and immutable streaming records. Capture writes LastRenderTime in separate fields. It owns property lookup. Both normal and exceptional exits join the worker. The delayed first draw stays separate.

## Proof

Run ME_CHECK_BINDINGS=1 me_pad_bench with the five wave5-props tapes and proof prefix. Reset the plan halfway through each tape and require the bound pass to report a miss. All resolved and visible bits and matrices matched the serial reference after recovery. The unit test `me_sp01_vita_snapshot_lane_failure_and_recovery` throws from a submitted job, checks propagation and then reuses both lanes. Every frame hash, draw, prop and audio file matched d53929b7. All five routes also matched without a race report using GCC ThreadSanitizer, -fsanitize=thread -fno-pie -no-pie and setarch x86_64 -R on WSL. In a separate build, count each non-null return from sync_bound. It completed on 3,925 of 3,930 frames. Only the first frame of each tape used full resolution. The discarded version also fell back on every pose change, leaving zero complete worker frames. Vita cross-build passed.

## Gain

| Scene | Host binding plus capture (us) | Vita |
| --- | --- | --- |
| Rooftop | 37.8 → 54.5 | not measured |
| E3 | 95.1 → 109.5 | not measured |
| Plaza | 53.7 → 76.6 | not measured |
| Paper | 37.8 → 55.7 | not measured |
| move30 | 41.2 → 62.4 | not measured |

## Limits and reuse

For the measurement build, compare no flag against `snapshot_serial.flag` while keeping the render owner threaded. Keep overlap as the shipping default only if the Vita `snapshot` column falls by at least 0.3 ms on both E3 and Rooftop. Without both measurements ship it off. Scheduling cost can exceed the overlap on host. Host times combine bind and capture columns using the median of three per-run frame medians. The frame probe now charges only exposed time to bindings. Re-cook data after changing core.
