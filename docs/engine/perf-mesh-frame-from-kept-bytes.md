---
title: Read the frame and the bones of a mesh without decoding it
kind: perf
scope: engine
status: host-proven
commits: [0b9fa631]
files: [src/core/package.cpp, src/core/package.h, src/core/anim.cpp, src/core/anim.h, src/core/skelmesh.cpp, src/core/skelmesh.h, src/core/animtree.cpp, src/core/animtree.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem

On two frames of Flight, ticks 10,077 and 17,210, the picture capture cost 16.7 M host instructions instead of 0.7 M. Both are the first frame on which a helicopter of a new level is drawn.

## Cause

To place an aircraft the renderer needs two fields of its mesh, the import origin and rotation (`animtree_mesh_import`). The same table serves the sockets. It reads the bones from the first 16 KB of the mesh, but only while the package is open. Once it is closed the engine has only [the bytes that it kept](perf-retain-animations-in-steps.md), compressed, and a read of those used them up. So the table decoded the whole mesh, vertices included, to have it once for all.

## Change

`Package::peek_native_export` gives the first bytes of a kept export and leaves the export as it is. A zstd stream decodes only the blocks that it needs. `peek_skeletal_bind_pose` reads the frame, the bones and the materials from the first 16 KB with the same parser as before. If they do not fit there, or the bytes are gone, the mesh is decoded as before.

`mesh_frame_slow.flag` (host: `ME_MESH_FRAME_SLOW`) brings the decode back. The log prints `ME mesh_frame_slow=`.

## Why it is safe

The parser and the bytes are the same, it only stops earlier. The kept bytes stay, so a tree that needs the whole mesh later still finds it. The stream has its own decoder, freed after the read: the one of the full reads would keep the window of the stream.

## Proof

- `me_skel_pc_sp00` (needs `D`, the data root): 22 retail meshes of closed packages give the same frame, bones, parents and bind pose as the decoded mesh, bit for bit. The question decodes nothing, the kept bytes stay, and the whole mesh can still be read after it. It fails with `ME_MESH_FRAME_SLOW=1`. It also found that a mesh below 16 KB was still used up by the read.
- `package_retained_native_export_survives_release_and_is_consumed`: the first byte, 100 bytes and all of an export, too many bytes, an export that was not kept.
- Flight seeds 1 to 3 and the deaths route: same ticks, same skinned vertices, same flight and drawn place of every helicopter with the flag on and off.

## Gain

Host: MEASURED, Flight seed 1, two runs each way, instructions of the part of the capture that holds the guards and the aircraft.

| | before | now |
| --- | --- | --- |
| tick 10,077 | 16.88 and 16.84 M | 0.77 and 0.77 M |
| tick 17,210 | 17.01 and 16.81 M | 0.82 and 0.79 M |

The decode does not come back on another tick.

Vita: not measured. COMPUTED: 16 M less is 86 ms at the mean rate of a tick (5.4 ms per million).

## Limits and reuse

`load_skeletal_bind_pose`, which Matinee uses, still uses up the kept bytes when the package is closed. By reading, a mesh that Matinee asks for that way could not be decoded afterwards. Not seen in a run.
