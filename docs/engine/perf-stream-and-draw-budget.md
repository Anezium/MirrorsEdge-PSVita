---
title: Budget mesh reads, ambient sound and secondary views on a running frame
kind: perf
scope: engine-in-game-file
status: proposed
commits: []
files: [src/automation/route.h, src/automation/vita_route.h, src/core/animtree.cpp, src/core/animtree.h, src/core/async_package_loader.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/audio_stream.cpp, src/core/audio_stream.h, src/core/level_collision.cpp, src/core/level_collision.h, src/core/streaming.cpp, src/vita/me_audio_bridge.cpp, src/vita/me_main.cpp, src/vita/me_mesh_level.h, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/render.cpp, src/vita/render.h, src/vita/render_mirror.cpp, src/vita/scene_app.cpp, src/vita/second_view.h, tests/unit/test_animtree.cpp, tests/unit/test_async_package_loader.cpp, tests/unit/test_audio_stream.cpp, tests/unit/test_level_collision.cpp, tests/unit/test_me_mesh_level.cpp, tests/unit/test_me_vita_glue.cpp, tests/unit/test_route.cpp, tests/unit/test_second_view.cpp, tools/me_tutorial_run.cpp]
games: [Mirror's Edge]
---
## Problem

The last pad tick can end a chapter before the route reads its final event. A busy reader can also hold the tick beyond its streaming allowance. Poses, detailed meshes and mirror passes compete for the same frame.

## Cause

The scene loop asks for input before advancing the world. The transition then leaves the loop without another observation. The final script event and the menu order are distinct signals.

In the g20 chapter 2 recording, frame 16562 lasted 282,539 µs. The tick took 280,080 µs, including 260,105 µs in streaming against 9,713 µs allowed. The audio reserve ran out once and spent five more buffers priming. An ambient voice was already 4,800 samples late at frame 16550. The display reader was active during the spike. The recording cannot identify which streaming operation held the tick.

The host chapter 2 replay with the console timing model exposed a second, measurable problem. Without a usable source index the collision binder checked its deadline only after hashing a complete package. Near Waterfall the source check for Stormdrain_StdE_Roof_boss_Bac took 93,834 µs on the game thread. The loader had already prepared the collision image. The arrival still had to verify its sources. A verified installation with a matching sample index normally avoids that read.

A required mesh request could wait on the semaphore of a cancelled read. The frame deadline could expire inside that wait. An ambient cue outside its audible range could also reach its first audible tick without its first chunk on hand.

## Change

- Observe a pending final `event completed` once after the transition tick. Write the last row without another pad sample or picture request.
- On a timed collision walk, check the deadline every 16 KiB of a full source read. Keep the open file and the running digest with the walk across yields. A restore drains an unfinished read. An untimed cold start retains the original pipeline.
- In real time, leave a busy mesh reader to finish and try again on the next visit. The unpaced host and the replay of a reader timing model retain their existing barriers.
- As a listener approaches within 256 units of an ambient sound's outer range, hint the first wave to the audio worker. One pending hint replaces the previous one. One extra head shares the existing cache budget. The worker serves playing streams and explicit requests first. When mixing below the skin workers is enabled, keep normal priority on reserve fills and below half preroll. This includes the emergency wakeups between game ticks.
- With `defer_unseen.flag` or `ME_DEFER_UNSEEN=1`, apply the one-second visibility test from 0x00d24b60 after advancing the graph. Use the wearer's render time for a held weapon. Bots already defer poses with ignored root motion.
- With `distant_levels.flag` or `ME_DISTANT_LEVELS=1`, choose among the prop's authored levels when its entire sphere is beyond depth 1500. A level change takes a fresh skin serial. For eligible distant character poses use the root and mesh sphere for display size. Mirrors and character shadows keep the exact character bounds.
- While submitting the main opaque and masked draws, retain the chosen mirror's surfaces in submission order for the overlay. Stop searching after finding the only known mirror. Optional `mirror_half_rate.flag` skips the picture after a refresh, respecting the original rate and resetting when the mirror changes or leaves view.

## Why it is safe

The route consumes only the terminal event the game actually reported. The source check covers every byte, validates the path and file version on resumption, checks EOF and validates the version again before caching any digest. Cancellation leaves ownership with the reader until completion. The sound hint reads existing cue metadata without playing it, building a plan or consuming random choices. Pose planning still runs for root motion, mode changes, observers, foot placement, first-person equipment and unresolved sequence changes. A pistol node in Training exposed a missing sequence publication during the initial test. Planning can publish an AnimSeq reference even on a stopped node. Clocks, notifies, face timing and on-demand bone queries remain active.

All three rendering and pose switches default to off. Physics and collision never use the approximate display sphere. Detailed meshes remain available when there are no lighter levels. No draw index survives into the next frame.

## Proof

- Unit cases cover the final observation, a delayed cancelled reader, a cold source larger than one slice, a file changing between slices, priority with two audio grains left, an audio worker paused for three ticks, the one-second boundary, depth and level selection, mirror ordering and pacing.
- Compare `me_auto_player` against ff501f602 with `ME_ROUTE_STATE_HASH=1000` and seeds 1–3 for Training and Flight and 1–2 for chapter 2. Training writes the final world hash when requested. The other routes also record actor render stamps every tick and world hashes every thousand ticks. Use the same hash instrumentation on the reference.
- These host routes use unsliced streaming, private collision fixtures and no display. Chapter 2 uses scene bindings without render geometry. The work counters need a separate comparison with `ME_ROUTE_WORK=1` on both builds.

## Gain

Host measurements on the Mac follow. Each number refers only to the operation measured.

| Operation | Baseline | Changed |
| --- | ---: | ---: |
| Longest source check, 13,246,502 bytes, 3 runs | 103,964 µs | 9,832 µs |
| Longest source check, 42,813,829 bytes, 3 runs | 333,700 µs | 12,117 µs |
| Reader check with 260 ms injected delay | 273,021 µs | 6 µs |
| Late samples during a three-tick read pause | 4,800 | 0 |
| Flight seed 1 pose plans | 100,101 | 70,199 |
| Bounds calculation on a standing 17-body rig, median of five runs of 200,000 calls | 1,031 ns | 8.5 ns |
| Entries revisited for a two-surface mirror overlay among 10,000 main draws | 10,000 | 2 |
| Refreshes in 60 eligible frames with half rate enabled | 60 | 30 |

For each source run, start with an empty digest cache and compare an untimed pipelined read with calls to the same reader with 9,713 µs per visit. Require equal sizes and digests. The values above are maxima over all visits in the three runs. The 13 MB file took 9–10 visits, the 43 MB file 30–38. A single card read or a thread preemption can still exceed the budget.

Vita performance after these changes has yet to be measured.

## Limits and reuse

The reader test isolates a blocking path. A new on-device trace is needed to attribute the original spike and measure underruns, visual quality and frame times with all post effects. The first wave of a random cue can differ from the one ultimately chosen. An approximate sphere can change a distant level. Half rate can show a reflection one frame old. The host fixtures do not establish triangle savings for vehicles or the cost of the GPU passes. The deadline and overlay rules can be reused with other games that use these readers and views.
