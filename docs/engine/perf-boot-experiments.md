---
title: Select performance comparisons at boot
kind: perf
scope: engine
status: host-proven
commits: [77cb079d]
files: [src/vita/me_main.cpp, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/scene_app.cpp, src/vita/scene_app.h, tools/me_pad_bench.cpp]
games: [Mirror's Edge]
---
## Problem

Separate Vita builds make it difficult to isolate individual changes on the same route.

## Cause

The tick list, upload policy, prop envelope and render worker all affect costs in different phases.

## Change

Read flag presence once next to quality30.flag at the data root. With no flags, use the filtered list, per-row streams, verified prop bounds and parallel render owner. tick_all.flag scans all actors, skin_copy.flag uploads every visible row, prop_full.flag uses the complete prop test and serial_lanes.flag runs the render owner inline.

## Why it is safe

Flags never change during a scene. The copy path alternates the whole frame bank. The serial owner keeps the delayed first draw and the skin workers. There are no frame-time file reads.

## Proof

Run me_pad_bench with ME_CHECK_BINDINGS=1 and a proof prefix, first with default settings, then with ME_TICK_ALL=1 ME_SKIN_COPY=1 ME_PROP_FULL=1 ME_SERIAL_LANES=1. All five tapes matched every state hash, mover, drawn vertex, prop, LastRenderTime and audio event. Vita cross-build passed.

## Gain

| Scene | Host | Vita |
| --- | --- | --- |
| Rooftop | not measured | not measured |
| E3 | not measured | not measured |
| Plaza | not measured | not measured |
| Paper | not measured | not measured |
| move30 | not measured | not measured |

## Limits and reuse

Restart after changing flags. The host checks the modes, not the Vita file system. For attribution change one switch at a time.
