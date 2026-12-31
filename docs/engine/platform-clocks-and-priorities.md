---
title: Set the clocks and thread priorities that the Vita accepts
kind: platform
scope: engine
status: host-proven
commits: [fca60485]
files: [src/vita/me_main.cpp, src/vita/scene_clocks.h, tests/unit/test_scene_clocks.cpp, src/vita/main.cpp, src/vita/frame_pipeline.cpp, src/vita/skin_workers.cpp, src/core/async_level_loader.cpp, src/core/audio_runtime.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
The console starts below its maximum clocks, and it refuses some values without stopping the program.

A clock that reads 222 MHz may not run at it. A title that sets the GPU to 222 and does not put it back makes the
next program read 222 before it asks for anything. Mirror's Edge then never called the setter ("already there"):
12.9 ms of vertex work instead of 9.3 in the same views of chapter 4.

## Cause
Clocks and priorities have valid ranges that the SDK headers do not explain well.

## Change
- Clocks in MHz: CPU 444, bus 222, GPU 222, GPU crossbar **166**. A crossbar of 222 is refused
  (rc -2144665600) and stays at 111. The code logs each result and restores the old clocks at exit.
- The CPU, GPU and crossbar first request 333, 111 and 111 MHz respectively. The bus goes straight to 222 MHz.
  At 222 MHz the GPU and bus can acknowledge 166 MHz and still read 222. On a direct SP00 boot the GPU
  first reported 111 MHz at 17 ms on one boot and 47.687 ms on another (still 222 at 38.307 ms).
  After a successful GPU request with stale readback, wait 1 ms between reads. Allow up to 100 waits for
  the inherited step and 33 otherwise. Never reissue the request. A refusal or a persistent different
  reading produces an `ERROR clock` line.
- At exit a clock found at its highest step goes to the value of a normal start (333, 222, 111, 111), so that the
  fault is not handed to the next title. One found between the two comes back as it was.
- Render and skinning threads: priority 0x10000100, the same as the game thread.
- Loaders, texture reads and save files: 0x10000110, lower. The range for applications is 64 to 191, and
  0x10000100 means 160, so an offset of 0x20 is refused (fca60485).
- Audio mixing 0x58 and Vorbis decoding 0x60, higher than the game. Mirror's Edge decodes its music on the mixing thread. [An experiment](perf-audio-mix-below-skin.md) mixes at 0x10000108.
- Three cores are available. Loaders use the third one (`SCE_KERNEL_CPU_MASK_USER_2`).

## Why it is safe
Return codes are logged. With the frame pipeline, skinning uses two threads by default, because the render thread, the
game thread and the loaders share the same three cores.

## Proof
Console logs: `clock ... rc ... actual ...` lines, and the failed loader start that fca60485 fixes.
`tests/unit/test_scene_clocks.cpp` simulates inherited clocks and a successful setter with unchanged readback.
It checks each lower step independently, the direct bus request and the clocks left for the next title.

## Gain
Not measured separately. Three skinning threads were not better than two with the pipeline (18.04 and 17.98 ms, att19).

## Limits and reuse
Copy as is. `src/vita/main.cpp` (Alice) still asks for a crossbar of 222; by the log above it is refused.
