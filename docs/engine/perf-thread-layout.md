---
title: One table for all threads, and the game alone on its core
kind: perf
scope: engine
status: host-proven
commits: [db5a7706]
files: [src/core/thread_layout.h, src/core/thread_layout.cpp, src/vita/me_main.cpp, src/vita/render.cpp, src/vita/scene_app.cpp, src/vita/frame_pipeline.cpp, src/vita/skin_workers.cpp, src/vita/audio_out.cpp, src/vita/gpu_timing.cpp, src/vita/level_resident.cpp, src/vita/scene_texture_stream.cpp, src/vita/main.cpp, src/core/audio_runtime.cpp, src/core/audio_prefetch.cpp, src/core/async_level_loader.cpp, src/core/async_package_loader.cpp, src/core/checkpoint_store.cpp, src/core/ui_staging.cpp, tests/unit/test_thread_layout.cpp]
games: [Mirror's Edge, Alice]
---
## Problem

The slow frames wait for the game tick. The game thread is not tied to a core, and most helpers may land on the one it runs on.

## Cause

Deduced, not measured. The render, skin, GPU time, decoder and loader threads accept all three cores. Some have the priority of the game or a higher one, so they can move it to another core or stop it in the middle of a tick.

## Change

`src/core/thread_layout.cpp` lists every thread with its core and its priority, and holds the only call to `sceKernelCreateThread`. With `cores.flag` at the data root, the second column applies:

| Core | Threads, first to run on top |
| --- | --- |
| 0 | game, alone |
| 1 | render |
| 2 | sound port 0x40, skin 0x10000100, mixer 0x10000108, decoder 0x1000010A, GPU times 0x1000010C, every loader 0x10000110, the display queue of GXM |

The mixer keeps the rule of [the lower mix](perf-audio-mix-below-skin.md): 0x58 while it holds the lock it shares with the game, below the skin only while it mixes. Without the flag the places are the old ones.

The game thread is the main thread, which already runs. `pin_threads` changes its mask before the first thread starts, then reads it back. If the kernel refuses, the old layout stays and the boot log gives the code. The display thread is created by GXM: it moves itself at its first callback.

    ME threads: pinned rc=0 core=0
    ME thread place: amr_skin       cores=4 priority=10000100

At each checkpoint and at the end of a scene, one line per living thread gives its real mask and priority, its last core, how often it moved and was stopped, and its running time.

## Why it is safe

Only places change, no order between jobs. A place that is refused falls back to the old layout as a whole.

## Proof

Three `thread_layout` tests: core 0 belongs to the game alone, the layout without the flag is the old one, and no other file creates a thread or sets a mask. The calls exist in the thread library of the SDK and the Vita build links. Whether the kernel accepts them for the main thread shows only on the console. The actor hashes of Flight, seeds 1 to 3, equal those of 974c8d35.

## Gain

| Scene | Host | Vita |
| --- | --- | --- |
| Office fight | not measurable | not measured |

The host has neither these cores nor these priorities: its times say nothing here.

## Limits and reuse

Look at these on the console before keeping it:

- all loaders share core 2 with the skin, below it. A level may arrive later: compare the waits;
- a loader that holds a lock can now be stopped by the skin while the game waits for that lock;
- the GPU times may be read late, below the skin. Do not compare them between the two layouts.
