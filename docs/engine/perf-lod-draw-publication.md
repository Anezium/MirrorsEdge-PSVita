---
title: Publishing the visible LOD groups
kind: perf
scope: engine
status: host-proven
commits: [f5d554f0]
files: [src/vita/scene_lod_stream.cpp, tests/unit/test_scene_lod_stream.cpp]
games: [Mirror's Edge]
---

## Problem

Publishing LOD changes repeatedly inserted empty ranges into the draw list.
The reported 28.4 FPS in Heat and 19.35% late frames in Mall are console
observations. The measurements below are CPU work on an Apple M5. They do
not identify the cause of the 34.3 ms overruns on the console.

The reference was `34b4f1e2ef36067d47141bc3d001bf3b70889d6c`, Release,
FP contraction off. A private host probe used `me_auto_player`, the chapter
seeds (2 and 1), `patient` routes, indexed GC, 8192 stream units and the
respective console read schedules. The two 30 second windows started at
`SP03_Rooftop_before_swats` and `Mall_Ambush`. The collision indices of
the E zones were cooked locally. Some older live-set indices and package
caches fell back to reading the sources. Loading is outside the LOD timer.

Run `ME_ROUTE_COST`, `ME_ROUTE_COST_SNAPSHOT` and `ME_ROUTE_WORK` on
the windows for three alternating pairs. On the reference, the median
script counters were 378,023 and 1,371,364 instructions respectively,
collision 192,531 and 642,685, animation 95,951 and 275,609. These
counters can overlap. Mall had six engaged fighters at the median,
Heat had none.

| Tick instructions | Median | p95 | p99 | Worst |
|---|---:|---:|---:|---:|
| Heat | 1781834 → 1782771 | 3087323 → 3085896 | 4254343 → 4191573 | 37385323 → 37237644 |
| Mall | 4037991 → 4017910 | 7238065 → 7116536 | 10501033 → 10770312 | 52069169 → 51537822 |

No consistent tick improvement. The actor physics hashes and all work
columns except allocations matched on every pass. The host route already
allocates. The median counts per tick were 88 → 88 and 126 → 126,
with variation between runs. Zero allocations across the entire game
loop is not established.

## Cause

After an upload changes a group, `flatten` rebuilds the draw list, centers
and reverse mapping for all groups. In a separate timed run this took a
median 16.875 µs in Heat and 24.375 µs in Mall on the 773 and 465 frames
that published changes. The median fractions of upload time were 25% and
38%. Most groups have no overflow draws.

## Change

The first draw already lives inline. Append its group number, draw and
three coordinates directly, then visit the vectors only when they have more
draws. The separate storage mode can have vector entries without an inline
draw. Group numbers still refer to the original groups, including gaps.
An independent counter on the three range insertions in `flatten`
counted empty ranges, including the initial LOD0 seed. The zero-empty-range
check failed on the reference (2,840,599 calls in Heat, 1,970,361 in Mall)
and passed on both replays after the change.

## Why it is safe

No selection threshold, upload budget, index, visibility rule, render pass,
light, shadow, texture or matrix calculation changes. The same vectors own
the results. No video memory or pool sizes change (CDRAM delta 0 bytes).
The normal host and ARM builds have the same `AMR_COLLISION_REVISION` as
the reference, `b6ccb7521dc31c44a1e5b564dfb0df7f024695b9fc10913ebd7d51d679c15f71`.

## Proof

### Paired replay

Record the camera after each successful pad tick with `player_view`,
`near_clip`, far plane 1e6 and `camera_set_view`. Replay the same 900
poses against the E4 and E6 VSC/VSL files using the stream from
`amr_scene_lod_bench`. Use the source vertex means for centers, U16
indices, width 960, aspect 960/544, bias 1.45, cull 14 px beyond 2500,
camera tolerances 12 and 0.01, and the default upload budget. Reset once
per pass. Include the first frame and camera reuse. Hash results outside
the timer. The receiver is cached host memory.

Three alternating pairs A B A B A B, nearest-rank percentiles over 2,700
samples per build and chapter. CPU time is `CLOCK_THREAD_CPUTIME_ID` in
µs. Cycles are per thread from `thread_selfcounts`. Other jobs ran on the
Mac during the test. The first table measures just select and upload.

| Scene | Median | p95 | p99 | Worst | Median cycles |
|---|---:|---:|---:|---:|---:|
| Heat | 120.000 → 105.041 | 218.417 → 197.375 | 272.292 → 248.500 | 735.000 → 702.125 | 224444 → 195152 |
| Mall | 70.375 → 56.167 | 201.833 → 191.000 | 326.083 → 291.833 | 469.958 → 445.458 | 108808 → 91276 |

The median fell in each pair. The individual p99 values varied more.
In pass three the Heat p99 rose from 235.167 to 252.667 µs. The pooled
median savings were 14.959 and 14.208 µs, each under 0.05% of 34.3 ms
on this host. These are timings of one part of a frame.

A second series of three alternating pairs also classified and sorted
draws with `SceneTables` and `sort_world_draws`. Count one state change
per change of base texture, lightmap slot, two-sided flag and vertex
base, including the first binding in each bucket. This model uses the
cooked materials and centers, with no live mover transforms, dynamic lamp
keys or GPU execution. Counts are identical before and after, per pass.

| Scene | Median | p95 | p99 | Worst | Draws | State changes |
|---|---:|---:|---:|---:|---:|---:|
| Heat | 125.500 → 112.875 | 219.334 → 215.500 | 277.876 → 269.708 | 766.042 → 748.750 | 170498 | 290075 |
| Mall | 81.417 → 68.376 | 254.083 → 220.749 | 358.583 → 364.166 | 553.583 → 515.126 | 457815 | 807093 |

Twelve ABBA pairs confirmed the 5.583 µs Mall p99 rise including sort was measurement noise (upload p99 fell in 12/12 pairs, total p99 in 10/12).

### Parity checks

The complete routes reached SP03_Plaza_04 and LastCP. Heat used loose
zones and Mall used a level pack. The Mall player returned 1 on both
builds because the sequence of zones included 9 and omitted 7. In a
second pair of runs with the hull checks enabled and more character
assets, `tools/chapter_play.py --judge` accepted both Mall plays. It
checks the final checkpoint, completed steps, faults, waits and display
pools. Neither run missed a level or recorded a death. Heat passed the
player, with no pack-based pool check.

* On `tools/routes/tutorial.route`, compare a fresh `WorldStateHash`
  immediately after every `game.tick_pad` in the tutorial player, then
  the final state recorded by the player. All 8,197 hashes matched over
  8,216 frames, including final state `3b15a3d91e9cf548`. Menu frames
  without a tick do not contribute a hash.
* On the original Heat and Mall inputs, the tick, camera, character draw,
  skin and level traces matched byte for byte. All 50,066 render stamp
  rows matched. Full world hashes every
  500 ticks matched at 50 Heat and 51 Mall samples. The final hashes were
  `86a062dd43208456` and `7fc9a5918fd82c37`. These runs used
  `ME_ROUTE_HEAP`, which leaves out the hull checks.
* With the extra assets and hull checks, those traces again matched
  within each pair. The two final hashes were `a96be17a473e4129` and
  `54d989be0fc81b7d`. The draw audit reported zero missing pawns.
  The original asset sets gave 18 and 23 undrawn mesh warnings. The
  second sets gave three and one, the same on both builds. Comparisons
  cover the assets present in each run, without a GPU image comparison.
* Separate runs starting at the two benchmark checkpoints compared
  `WorldStateHash::world` every tick with `ME_ROUTE_STATE_HASH=1`.
  All 900 + 900 rows matched, as did their final hashes,
  `e085d732f5787667` and `b3c853a7885aa4a1`. Full world state between
  samples outside those windows was not checked at every tick.
* Replaying the camera samples by zone gave identical per-frame hashes
  of selection, applied levels, draw records, centers, submitted index
  ranges and view-projection matrices (24,606 and 25,460 samples).
  There were zero calls to scalar `operator new` inside the measured
  select/upload pairs. The changed function performs no file I/O.
* `lod_stream_preserves_group_identity_across_empty_and_split_draws`
  failed on each of three independent mutations before the change and
  again on the changed code. They dropped an inline draw, corrupted its
  center and assigned the wrong group to published draws. Both storage
  modes passed without mutation.

### Build and checks

* The 22 `lod_stream` and 32 `level_resident` cases passed with
  `--no-skip`, using a locally rebuilt Flight pack.
* Running the host registry by name and rerunning cases with the required
  local inputs gave 2,415 passes, 466 skips, two partial W1 cases and
  zero failures across 2,883 cases. The `me_` subset had 1,137 passes
  and three skips (chapter films, Arena screen comparison, rifle poses).
  Other missing inputs include W1 packages and paired sweep recordings.
  This is not a zero-skip suite.
* VitaSDK GCC 15.2.0 built the release executable for Cortex-A9 with
  FP contraction off. Both the changed ARMv7 object and the linked ELF
  had zero fused multiply-add/subtract instructions in the disassembly
  and zero `WaveOut` symbols. No console was contacted.
* `gate.py proofs` reported 0 red and 32 green in each manifest.
  There were 67 grey in the base game and 63 grey each in SP03 and SP05.

## Gain

* Host median select and upload time fell by 14.959 µs in Heat and 14.208 µs in Mall.
* Vita gains remain unmeasured.

## Limits and reuse

The shortcut applies wherever the first draw is stored inline. Matching
on-device routes with frame probes and GPU scene logs are still needed
on Cortex-A9 and SGX543MP4.
