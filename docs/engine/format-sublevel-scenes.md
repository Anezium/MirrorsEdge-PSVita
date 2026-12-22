---
title: Cook one display chunk per streaming level
kind: format
scope: engine
status: host-proven
commits: [fd7369ad, 5f66c082]
files: [src/core/level_stream_gate.h, tools/scene_chunk_cook.h, tools/scene_lod_cook.h, tools/me_stream_cook.cpp, tests/test_scene_chunks.py]
games: [Mirror's Edge]
---
## Problem
Two checkpoint scenes can draw the same surface with different triangles at a distance.

## Cause
The LOD builder protects coincident vertices at the edge of two draws. A neighbouring level in only one
restore set changes the simplification. In Flight the two affected roof draws had 109 such vertices in
E4 and E5, and 37 in E6. Baking lightmaps for a whole restore also changes the placement of shared charts.

## Change
Read the source map of each staged scene. Group draws by their owning level, preserving local draw order.
Remap materials, bindings and indices. Copy each lightmap footprint and its guard into level-local RGB9E5
pages. Store identical textures once by content. Require the resulting VSC to be identical at every occurrence
of the level. Lock shared positions across every pair of levels that can coexist, then build one VSL per chunk.
A level without draws takes no display storage.

The game thread owns a ticket for each requested package. Both game and display must mark it ready before
publication. A cancelled request cannot make a replacement ready. Hiding a level leaves its ticket resident.
These operations currently have host tests only.

## Why it is safe
A missing owner, changed chart, binding or material, invalid sidecar or unexpected overlap input stops the cook.
The lightmap copy uses whole texels and power-of-two dimensions. Both the scene and LOD readers check the output.
The original zone cook remains available. The runtime has not switched to chunks.

## Proof
Build the host target `me_stream_cook`. Stage all nine Flight sets with shared textures, including E1
(ChaseFlyby). Supply the pairs to preload and any additional simultaneous sets to budget. The output
directory must be new. For example, from a host build directory with `STAGE` pointing to the chapter
and `SRC` to the source root, run

```sh
./me_stream_cook SP01b "$STAGE" chunks 4+6 0+2 2+3 3+4 4+5 5+6 6+7 7+8 1+6 1+7 \
    0+2+3 2+3+4 3+4+5 4+5+6 5+6+7 6+7+8 1+8 6+7+4 --verify
python3 "$SRC/tests/test_scene_chunks.py" "$STAGE" chunks Escape_p
```

The Python comparison matched 40,729 source draws including materials, bindings, sampled chart regions and
LOD0. It lists each changed LOD row (58 across 29 draws in this cook). The verification option recomputes
each original zone twice, first with its original locks and then with only the extra seam locks. Both sets of
indices and errors must match their respective files. This checks cooked data. See [display residency](platform-level-residency.md)
for the comparison after reading the pack.

## Limits and reuse
The game supplies its restore sets and possible overlaps. Include levels retained by GPU work as well as
prefetch and cancellation. The report counts 24-byte vertices in user memory, 16-bit GPU indices and the
two texture pools in CDRAM. Its aligned column rounds the latter three pools separately to 256 KiB. VSL file
bytes are a separate figure. Metadata, allocation holes, in-flight scratch and GPU fences need runtime tests.

The seven normal Flight overlaps peak at 83.25 MiB of aligned image and index storage for E6 plus E7.
The 45 MiB free in the E6 log was sampled before the HUD and cast. Adding the existing 38.25 MiB of
scene textures and 4 MiB of indices, then subtracting the 2.25 MiB HUD block and the 0.5, 0.5 and 2 MiB
cast blocks, gives **82 MiB as an upper estimate**. Holes, later effects or different asset versions can
reduce this. The renderer measures the actual free count after persistent uploads and spills whole pages.

Starting an E4 Continue before E6 and E7 retire would require 88.50 MiB. Overlapping E6, E7 and E8
would take 107.25 MiB. Those are stress cases. Cancel speculative reads and retire the last GPU use
before admitting a replacement. The 39,643,632 bytes of E6 plus E7 vertices alone exceed 26 MiB.
The reader transfers each chunk in pieces of up to 128 KiB into a fixed user-memory vertex range.
