---
title: Load particle pictures after the level pools
kind: perf
scope: game
status: proposed
commits: []
files: [src/vita/particle_residency.h, src/vita/particle_render.cpp, src/vita/scene_app.cpp, src/core/particle_half.h, tests/unit/test_particle_residency.cpp, tests/tool/test_particle_residency.py]
games: [Mirror's Edge]
---
## Problem
With particles enabled the Mall could fail to open its stream pools. Admission of missing textures during drawing also read the card.

## Cause
The old path reserved 4 MiB of CDRAM for any non-empty list, plus 1 MiB for half-size smoke, before opening the level.
An LRU sorted the batches and could read one missing picture each frame.

## Change
Open and publish the level first. Read the distinct files of the decoded templates at load time, including every LOD.
Sum the scanned chain sizes, round up to 256 KiB and cap at 4 MiB. Try CDRAM then uncached contiguous memory at each
size before dropping one page. A failed transfer leaves its slot available to later files. Log the count, request,
reservation, placement and degraded loads. Only then try the optional smoke surface. The draw path only searches the table.
Reserve the smoke planner at load, sorting equal depths by their original quad index.

## Why it is safe
No texture is evicted while the GPU might read it. Missing textures skip their own batches. If the arena cannot be
allocated the scene keeps its level pools. A missing half-size surface leaves full-size smoke. The separate W1 cache is unchanged.

## Proof
Run the unit cases matching `particle_residency` and `particle_half_size_smoke` with `--no-skip`, then
`python tests/tool/test_particle_residency.py`. The latter fails on the fixed arena, load order and frame admission of c37ae8e18.

## Gain
Host arithmetic for the supplied Mall and Avenue requests gives 1 and 2.25 MiB respectively, saving 3 and 1.75 MiB
before counting smoke. Host chapter 4 startup requests 1,414,352 bytes in 22 chains, rounded to 1.5 MiB.
Vita frame times and actual placement after the change have not been measured.

## Limits and reuse
Particles remain **OFF by default** in `me_main.cpp`. Use `particles.flag` for controlled runs. The input list covers
templates decoded by the time the scene loads. Later templates can request other pictures. Check the wall explosion,
streamed arrivals and checkpoint restores on hardware before enabling this by default.
