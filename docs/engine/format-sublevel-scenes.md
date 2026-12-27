---
title: Cook one display chunk per streaming level
kind: format
scope: engine
status: host-proven
commits: [fd7369ad, 5f66c082, 267155bc]
files: [src/core/level_stream_gate.h, tools/scene_chunk_cook.h, tests/unit/test_scene_chunk_cook.cpp, tools/scene_lod_cook.h, tools/me_stream_cook.cpp, tests/test_scene_chunks.py, tools/scene_lod_build.cpp, src/vita/scene_lod.cpp, src/vita/scene_lod_stream.cpp, src/vita/level_pack.h, tests/unit/test_scene_lod.cpp, src/vita/light_storage.h, src/vita/level_resident.h, tools/level_budget.h, tools/me_stream_pack.cpp, tests/unit/test_level_resident.cpp]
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

A thin island retained from the original lightmap can make a whole row taller. The level cook
also tries a skyline in the same stable order by height. For each page it finds the lowest
free top edge across the width of the rectangle, breaking ties on the left. It only switches
layouts when the total number of rows after rounding each texture height to a power of two
is smaller. Both layouts copy the same source rectangles, including the filter guards.

The game thread owns a ticket for each requested package. Both game and display must mark it ready before
publication. A cancelled request cannot make a replacement ready. Hiding a level leaves its ticket resident.
These operations currently have host tests only.

The display-only gate lives beside the resident display code. Adding a header under
`src/core` changes the revision compiled into ALC and AMB readers even when the game code
and the asset format are identical. Compare the generated revision with the staged release
before installing a display-only build.

A chapter of the [chapter table](../../tools/me_chapter_table.py) is cooked with `--chapters FILE`
([pack of a chapter](rule-story-level-pack.md)).

## Why it is safe
A missing owner, changed chart, binding or material, invalid sidecar or unexpected overlap input stops the cook.
The lightmap copy uses whole texels and power-of-two dimensions. Both the scene and LOD readers check the output.
The original zone cook remains available. The runtime has not switched to chunks.

## Proof
`me_scene_chunk_packs_light_charts_without_losing_their_guards` fits four charts into 512 rows
where shelves require 1024. It checks bounds and disjoint rectangles across several pages,
including a full 1024 by 1024 chart.

On the same ten Mall zones and the live set L2, the row layout needs 89,653,248 bytes
in the packed light pool with the original narrow strips restored. The alternate layout
needs 85,458,944. The old 83,886,080-byte cap alone allowed 83,099,648 bytes of Mall
pools. That would leave only 786,432 bytes after enabling haze and opening objectives.

### Default haze and the objectives page

**READ** from the serial 960 × 544 LUT path. With haze on and bloom, cheap effects and
Uber off, `LightStorage::plan` requests 327,424 bytes. The kernel rounds that block to
524,288 bytes. Sampled S8D24 scene depth moves from a 2,088,960-byte user block to a
2,097,152-byte CDRAM block. Display depth stays in user memory. This preserves the
[depth placement](perf-light-cdram.md) of `647b5806a`.

**COMPUTED** for successful first-choice allocations. Subtract 2,621,440 video bytes
and restore 2,088,960 user bytes once in each profile and in `flight_estimate()`.
The 82 and 80 MiB video estimates become 83,361,792 and 81,264,640 bytes respectively.
The host and Vita both limit level pools to the smaller of the configured cap and
available CDRAM less 2 MiB. A whole 4 MiB light page can then move to mapped contiguous
or user memory without changing its texels or sampler. Explicit `--free` values and the
console's `before_pools` sample already account for renderer allocations.

`me_stream_haze_profiles_match_gxm_allocations` checks the eight explicit profiles and
Flight against the renderer's allocation sizes. `me_stream_objectives_leave_a_mib_after_light_page_spill`
checks page placement and fragmented free spans.

**MEASURED on host** with `me_stream_cook --verify` and `me_stream_pack --check --stage`.
The table gives bytes for the rebuilt level packs. Both start with 83,361,792 available
video bytes after haze. Free counts are allocator projections for one span per bank.

| Pack | CDRAM reserved | Free before objectives | Free with objectives |
|---|---:|---:|---:|
| SP05 | 78,905,344 | 4,456,448 | 3,407,872 |
| Flight (SP01b) | 78,381,056 | 4,980,736 | 3,932,160 |

SP05 keeps the same VLP and mirror file hashes as the first g29 cook. One additional
4 MiB light page uses mapped user RAM. This leaves 679,936 user bytes after the
655,360 bytes for stacks. Flight now needs 67,764,224 light bytes across the banks.
The same admission check on the older g28 Flight pack leaves 4,456,448 video bytes
with objectives open. Vita bandwidth and allocation fragmentation remain unmeasured.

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
cast blocks, gives **82 MiB before haze**. The default haze leaves **79.5 MiB**. Holes, later effects or
different asset versions can reduce this. The renderer measures the actual free count after persistent uploads and spills whole pages.

Starting an E4 Continue before E6 and E7 retire would require 88.50 MiB. Overlapping E6, E7 and E8
would take 107.25 MiB. Those are stress cases. Cancel speculative reads and retire the last GPU use
before admitting a replacement. The 39,643,632 bytes of E6 plus E7 vertices alone exceed 26 MiB.
The reader transfers each chunk in pieces of up to 128 KiB into a fixed user-memory vertex range.

### Draw-relative LOD indices

VSL1 and VLP1 store absolute 32-bit indices and repeat the same ordered triangle lists.
The old 21 MiB contiguous allowance spills the rest into user memory. Counting each source
package once from the original survey files gives 86,244,053 bytes for Heat E4+E5 and
83,733,128 for Jacknife E7+E8 in vertices and spilled LODs, before pool rounding. This
exceeds the 60,387,328 free user bytes estimated for Flight with haze. These are projections.

VSL2 and VLP2 keep the tables, replace each word with a little-endian 16-bit offset from
its source draw and share only whole lists with identical values in the same order. The
first occurrence sets the offset. A range may be shared across draws with different bases.
Readers still accept version 1. Offline verification expands the lists for triangle checks.
Live selection adds the draw base in the existing window calculations and writes the final
indices into the same staging buffers. It allocates no full absolute copy.

For the original Flight chunks, run level_resident_every_lod_range_matches_original_sidecars
with ME_LEVEL_CHUNKS pointing at the old loose files and ME_LEVEL_PACK at the new pack.
All 170,028 ranges and 16,357,773 corners matched, including winding. The index lists
took 15,104,268 bytes instead of 65,431,092. Packing the original VSL1 or recooked VSL2
produced identical VLP2 files. The 14 initial checkpoint camera hashes matched VLP1,
including all 5,264 draw records and index slices. The 58 previously documented differences
between zone and chunk simplification were unchanged. The connector-aware Flight LOD
pool fell from 34,255,768 to 10,603,949 bytes. Check vsl_ms and stream_memory on device.

### Welded sublevel packs

VLP3 appends a little-endian zone count and one SHA-256 per zone to the directory after
the texture references. The directory checksum covers this table. The cooker writes the
digests of the input VSC files in zone order to cook.id after extracting the chunks.
The live path requires VLP3 and compares each installed zone's VSL source digest before
opening the display. An entirely absent optional restore has no scene to compare. Require
E0. Run the packer's --check with --stage before installation to hash the actual scene
files as well. The quick boot check cannot detect a replaced VSC with a stale VSL or
corruption inside vertex and texture payloads.

After UV mapping and simplification, the packer merges only byte-identical 24-byte
vertices within one draw. It remaps every absolute LOD word before sharing relative
lists. The original centroid stays in the draw record, followed by the original first
vertex as a 32-bit word. Every draw still occupies its original interval for U16 window
selection. If comparing two draws in one group could give either answer at 65,536,
keep both unchanged. Also keep a draw if welding changes the ordering or ties of
cluster minima. Translate the window base to physical memory only when packing.
The logical base array costs four heap bytes per resident source draw.

The nine-zone Flight check compared 170,028 ranges and 16,357,842 ordered corners,
including attributes. All 14 restore cameras matched the loose chunks for draw order,
index counts, centers, LOD selection and every submitted corner. Changing one vertex
bit failed the corner check. The Heat and Jacknife pairs matched 11,626,077 and
11,570,805 corners respectively. The [pool estimates](platform-level-residency.md)
include the larger LOD lists from the reduced sharing of welded ranges.
