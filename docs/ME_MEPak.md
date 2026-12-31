# Compact Mirror's Edge stages

Run the normal cooks on the expanded PC packages. Keep that loose tree for the cookers and for live collision fallback. The compact stage needs cooked ALC3 collision, scenes, textures and sound. It keeps both the zone scenes and the VLP stream.

For a [packed release](../tools/deploy/MEPAK.md), reserve enough card space for **both the existing loose files and all new archives at once**. The installer only removes the old files once the archives have been copied and verified.

## ME-Setup v0.0.6

Start with a complete loose cook in private scratch. Run the signed collision and
completeness checks before discarding reports. The setup program leaves base UPKs
intact. For each story chapter it runs `me_strip_upk --rekey-alc --inventory` on
a separate copy, verifies the receipt against both trees and checks the resulting
ALC, ANP and boot keys. Both trees are checked again after packing. Keep the
original PC installation unchanged.

The runtime opens these paths below `ux0:data/MirrorsEdge/`.

| Path | Mount point and lifetime |
| --- | --- |
| `common.mpk2` | Root, shared boot, menus, tutorial and both Edge zones throughout the session |
| `lang.mpk2` | Root, selected base voices, language table and localization throughout the session |
| `sp00/graphics.mpk2` | `sp00/`, tutorial graphics replaceable independently |
| `sp01b.mpk2`, `sp02.mpk2` … `sp09.mpk2` | Corresponding chapter directory, including its local audio, only while selected |
| `films/*.mp4` | Physical files for SceAvPlayer |
| `cooked.rev` | Exact ASCII cache revision from the build header |

A loose file wins over any archive. Among mounts, the most recent matching
archive wins. A lookup error stops fallback. When common is present both other
base archives are mandatory. Without common, `base.mepak` and loose trees
remain supported. Chapters prefer MPK2 to MPK1. `loose_files.flag` disables
automatic mounting. A new VPK may need a fresh cook for its cache revision.
Unselected legacy chapters are left alone.

The setup manifest contains full SHA-256 values for every delivered file.
Each archive also passes `me_pack_v2 --verify` against its source during
production and a standalone check on verification. Receipts cover the manifest.
Use the normal installer for migration. It checks every transferred file before
removing superseded entries with matching hashes in the previous manifest.
Keep user files, settings and saves outside the managed list. Resolve any
unmanaged path conflict before retrying.

## Legacy MPK1 chapter packaging

Run the optional final pass **after** the last loose cook and **before** generating the install manifest. The ordinary loose release and QA recipes still use their original inputs.

```sh
bash tools/deploy/recipes/mepak.sh build "$OUT/sp01b" "$WORK/flight-pack"
```

For a release run, set `ME_MEPAK_OUT` to an existing absolute output directory. The Flight QA recipe and the chapter pack recipe then run the same pass in a fresh subdirectory named for the chapter. Flight waits until QA because its level pack is made after the loose merge.

The recipe builds a fresh `stripped/sp01b` tree for comparison and an `install/sp01b.mepak` with chapter-relative paths. Only the install tree goes in the new manifest. Copy any installation-specific flags separately. The recipe keeps MP4 films loose for SceAvPlayer. Leave saves, receipts, logs, route overrides and old manifests out of the input. Remove redundant IMA files only after confirming coverage in the cooked VAP banks.

The two tools also work independently.

```sh
build/me_strip_upk --in "$OUT/sp01b" --out "$WORK/small/sp01b" --rekey-alc
build/me_pack_container --root "$WORK/small/sp01b" --out "$WORK/card/sp01b.mepak" --verify
```

* Give the stripper a complete chapter, including all providers. It requires a fresh destination outside the source. It also accepts a single input and output package for inspection. Use `--keep-static-mesh` to preserve the native mesh data. A failed stage is incomplete and must be discarded.
* Keep each `MorphTarget` body intact in both mesh modes. The forearm targets have an empty property list. The 44-byte property probe covers only part of the vertex data that `load_morph_shape` needs. Rebuild previously stripped chapters from the original expanded packages to restore missing deltas.
* Version 7 collision files are validated against the original package sizes and SHA-256 digests. The stripper signs the new sampled source indices, removes the obsolete ME wide-index suffix, preserves volume keys and updates the front length and checksum. It does not convert other collision versions or update the collision algorithm. Cook again if the placement inputs or algorithm change.
* The AMB1 cooker runs on the output packages with one stamp derived from the ordered output digests. All providers use this stamp. Use the same core revision for runtime and cookers. For a loose baseline with the same revision and original UPKs, add `--refresh-only` to the stripping command.
* To pack common data, pass a separate root with paths such as `game/Engine/Config` and `plain/Core.upk` to the packer and name the result `base.mepak`. Keep the tutorial and prologue under their usual directories in the base. The runtime mounts base at the data root and story packs at the corresponding chapter directory. It probes chapter contents during validation and remounts the selected chapter for play.
* Loose files override entries. A loose `loose_files.flag` in the data root disables archive mounting at startup. Removing a pack does not create loose assets.

## Chapter delivery contract

Only `sp01b` and `sp02` through `sp09` use the reduced stream in
`deploy/mepak.py`. Keep the UPKs in `plain`, `menus`, `sp00` and
`sp01_z0` intact. The input must be the complete, checked loose cook.
Finish geometry, collision, texture, animation, audio and level conversions
before this pass. Keep the originals for any later conversion.

The chapter is dense. Copy bytes in [0, DependsOffset), patch only SerialSize
and SerialOffset in each export record and append the retained bodies in
export order, starting at DependsOffset. The old depends data, gaps and
omitted tails have no address in this stream. No zero filling or lookup by
old offsets is supported. Preserve Level, Model, Polys, SkeletalMesh,
AnimSequence, MorphTarget, FaceFXAsset and FaceFXAnimSet in full. For other
classes use the AMB scanner's whole body or prefix, including the minimum
probe. Keep field bodies and unrecognized tag lists whole. StaticMesh uses
the exception below. Rebuild AMB1 and WSN1 from these delivered offsets.
Identical source bytes can share a conversion, but different package names
need distinct WSN1 keys.

1. For each path record the expanded UPK length and SHA-256. Require a valid
   source sample index for each collision zone. Reject stale revisions,
   unknown algorithms, wrong levels and ALC3 source names, lengths or hashes
   missing from this chapter. A diagnostic trial build can explicitly admit
   its pinned earlier source revision. Normal builds require the current cook.
2. Hash the dense bytes and check the written file. Replace each named ALC3
   source with its delivered length and SHA-256, then update the front checksum.
   Write LF stamps and one chapter-wide sample table copied to every zone.
   For a delivered length L, read N = min(4096, L) bytes at offsets 0,
   floor((L - N) / 2) and L - N, once if L = N. All reads fall in [0, L).
   The cook checks each result through the runtime reader and fails on a
   full-file fallback. The sampled digest includes L as a little-endian u64.
3. The chapter stamp is SHA-256 over the concatenated 32-byte delivery
   digests in sorted path order, including aliases. Rebuild and reopen
   `E0/plain/animations.anp` with that stamp and the current revision.
   The base shared animation pack must use the same cooker revision.
4. `--inventory` with `--rekey-alc` emits private tab-separated rows on
   stdout. Each row has `MEUPK1`, relative path, source length, source
   SHA-256, delivery length and delivery SHA-256. Companions use 0 and
   `-` for the two UPK source fields. Keep this output separate from
   the stage. The Python recipe checks the original UPKs against the
   pre-strip inventory and rehashes the UPKs, AMBs, ANP, stamps, ALCs
   and sample indices before packing and after archive readback. A
   mismatch prevents publication.

The receipt is a private build handoff. Preserve a trusted archive digest
for installation and check it before mounting. Sampling alone cannot
detect edits outside the windows. The loose runtime can still attempt a
full hash on a sample miss. CRC checks on compressed blocks and the packer's
round trip alone cannot establish that the input stage was the intended one.
A reduced package cannot serve PC texture, sound or geometry fallbacks
that require a discarded tail.

Run `python3 tests/tool/test_upk_delivery.py` for receipt fault cases.
Link `tests/tool/check_upk_delivery.cpp` with the host core and run it
once per chapter with the original E0/plain, delivered E0/plain and
base plain directories, in that order. It compares mesh access and reads
retained animation and morph data after package release.

## Static mesh materials in stripped UPKs

For expanded v536/43 packages, the default strip keeps the bytes through the
first 24 bytes after the property terminator (Origin and BoxExtent). The
terminator ends at `tags.end`. The AMB1 property probe can extend beyond that
offset, particularly for an empty list. The stripper skips the sphere radius,
BodySetup reference, kDOP arrays and render streams.

When LOD0 has a readable, nonempty Elements table, the following little-endian
record starts at `tags.end + 24`. Offsets below are relative to the record.

| Offset | Type | Field |
| --- | --- | --- |
| 0 | 4 bytes | ASCII `AMSM` |
| 4 | u16 | Version 1 |
| 6 | u16 | Number of rows N, 1 through 4096 |
| 8 | i32 | First serialized material reference, including zero |
| 12 + 8i | i32 | Element i, MaterialIndex (word 8) |
| 16 + 8i | i32 | Element i, package material reference (word 0) |

The export ends at exactly `tags.end + 24 + 12 + 8*N`. The first reference
must equal row zero's reference. Keep duplicates, signed references and row
order. For an in-range index, GetMaterial looks up that row's number and
resolves the first row with that number. A larger nonnegative index is itself
a number to look up. An empty or unreadable table leaves only the bounds after
the tags. A file read error fails the cook.

AMSM supplies no collision geometry. Use cooked collision or the complete
original package for geometry. `--keep-static-mesh` retains full native bodies.
Rebuild earlier stripped stages from expanded sources to recover discarded
materials. The AMB1, ALC3 and MPK2 layouts are unchanged.

## Format and checks

MPK1 stores little-endian records defined in `src/core/vfs.h`. The CRC covers the first 56 bytes plus the entry, payload, block and path tables. Paths preserve spelling for enumeration. Lookup folds ASCII case and checks the full path after binary search. SHA-256 deduplication happens at cook time. A VAP, VTP or AMB alias forces its shared payload to RAW. Other files use independent 64 KiB LZ4HC blocks when they save more than four percent. Each block CRC covers its stored bytes. RAW payloads rely on install verification. The format limits one archive to INT32_MAX bytes.

Two shared decode slots each hold 64 KiB of input and two 64 KiB decoded blocks. Open package handles do not each retain a decode buffer. RAW reads bypass both slots. Positional reads use the archive descriptor directly. Removing a mount leaves existing readers valid.

```sh
ME_MEPAK_FLIGHT="$WORK/card/sp01b.mepak" build/amr_unit_tests --no-skip mepak_vfs
ME_STRIP_SOURCE="$OUT/sp01b/E0/plain/TdGame.upk" build/amr_unit_tests --no-skip upk_stripper_morph
ME_STRIP_SOURCE="$OUT/sp01b" ME_STRIP_STAGE="$WORK/small/sp01b" build/amr_unit_tests upk_stripper
python3 tests/tool/check_mepak_flight.py build/me_auto_player "$DATA" "$OUT/flight.route" \
    "$WORK/baseline/sp01b" "$WORK/small/sp01b" "$WORK/card/sp01b"
```

The last path must be absent beside the archive. The retail VFS test checks the chapter as the menu does, then compares the full scene hashes to the VLP3 directory. The Flight check compares player and camera tick traces, actor render-time hashes on each tick, periodic complete world hashes and the final world hash for seeds 1–3. It requires the Plaza checkpoint and zero deaths. The host cannot measure console boot time or heap headroom.

The comparison uses the recorded I/O timings in `tools/routes/flight.console-stream.txt` for every view. A speculative read can finish on a different tick even when replaying the same archive on an unpaced host. Set `ME_STREAM_CONSOLE` to another timing file to test another schedule. Set it to the empty string to investigate unpaced host timing.


## Flight size measurement

The g20 staged Flight chapter contained 2,238 files, including 239 expanded UPKs, nine zone scenes with sidecars, 1,310 loose textures and the level pack. The A2 run kept every zone fallback. This input contained no IMA files. Counts below use file lengths in bytes.

| Stage | Bytes |
| --- | ---: |
| Original loose chapter | 3,932,322,876 |
| Stripped and recooked | 2,074,037,529 |
| Unique content before compression | 1,354,321,206 |
| Verified MPK1 including tables and alignment | 719,587,152 |

The archive maps 2,238 paths to 1,732 payloads. Of these, 67 are AMB payloads shared by 239 paths and 61 are ALC payloads shared by 161 paths. The combined saving was 3,212,735,724 bytes (81.70%). Results depend on the input cook and the amount of duplicate content.

For the g21 runtime, the loose comparison refreshed AMB and collision keys on copies of the original UPKs. Each seed reached Plaza with zero deaths and 24 of 24 boot AMBs loaded in all three views. Player, camera and state trace files matched byte for byte per seed.

| Flight seed | Final frame | Final world hash |
| --- | ---: | --- |
| 1 | 16,983 | `4ab73412cb0345d4` |
| 2 | 16,962 | `f8a8a0f87f2d8488` |
| 3 | 17,027 | `d410ffdfca95ad2f` |
