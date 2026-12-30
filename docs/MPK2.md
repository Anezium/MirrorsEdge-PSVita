# MPK2 v2 · offline storage

MPK2 is a separate host format. The existing MPK1 tools, mounts and loose readers remain unchanged. No game code mounts MPK2 in this revision. An archive contains one independently verifiable partition. Sharing is global within that archive, including across chapter and language directories in its input. There are no references to other archives.

## Host commands

Build the CMake targets `me_pack_v2` and `mpk2_tests`. The latter runs with `--no-skip`. The normal POSIX host unit suite includes the same cases. Both targets use the standalone `amr_codecs` library. Its incremental hashes and portable block codec have no VFS dependency. The engine retains the file-based hash helpers. Both the standard LZ4 compressor and the project's block decoder are required. The Windows host uses CNG SHA-256, other hosts use the core incremental SHA-256 implementation.

```sh
me_pack_v2 --pack data/me out/shared.mpk2 --list shared.list --partition common --lz4
me_pack_v2 --verify out/shared.mpk2 data/me --list shared.list
me_pack_v2 --verify out/shared.mpk2
me_pack_v2 --stats out/shared.mpk2
me_pack_v2 --extract out/shared.mpk2 out/fresh
```

Use a stable source tree, an existing output parent outside that tree and a new archive name. The packer reads sources in multiple passes. The packer exclusively creates a sibling temporary file and publishes the closed archive atomically without replacing an existing name. Handled errors remove the temporary file. An abrupt termination can leave an unpublished temporary file.

For installation, require both `--verify ARCHIVE ROOT` (with the original list when applicable) and an archive SHA-256 pinned in a trusted external manifest. Standalone verification checks internal consistency. A renamed file or a changed partition with recomputed CRCs can pass that check. Source comparison detects the rename, while the pinned archive digest also covers the partition. Extraction creates a new directory under a trusted parent and removes the new tree on failure. Exit codes are 0 for success, 1 for invalid input, integrity failure or I/O error, and 2 for usage. Stats performs the standalone check. Verification with a root also compares the complete selected path set, sizes and every logical byte against the source, including aliases. Both modes compute SHA-256 for each path.

Without a list the selection is recursive, excluding files with an ASCII case-insensitive `.mp4` suffix before validating their names. An empty `--list` argument is a usage error. Keep those movies loose. A list has one relative path per line, LF or CRLF, and must omit movies. Preserve path spelling and use slash separators. List input also accepts backslashes. Symlinks, Windows reparse points (including directory junctions), device names, reserved characters, empty components, trailing dots/spaces, traversal, file/directory conflicts and duplicate normalized paths are rejected. Keys fold ASCII A–Z to lowercase and backslash to slash. Stored paths are printable ASCII with forward slashes, at most 255 bytes. A partition is `common` (default), `chapter` or `lang`. Chapter ID, locale, mount order and archive identity belong to the external installation manifest.

## Wire layout

All integers are unsigned little-endian. Byte offsets are relative to the record unless explicitly absolute. Use the byte accessors in [mpk2_format.h](../src/core/mpk2_format.h). No native structs or unaligned casts are required. The archive consists of a 64-byte header, the physical store and the directory at EOF. The store starts at byte 64. Each extent starts at the next 16-byte boundary, with zero padding up to that boundary after the preceding payload. The last extent is padded in the same way. All CRCs are IEEE CRC-32 with the usual initial and final complement.

| Record | Byte offsets and fields |
|---|---|
| Header, 64 bytes | 0 ASCII MPK2, 4 version u32 = 2, 8 file count F u32, 12 reference count R u32, 16 physical extent count E u32, 20 partition u32 (0 common, 1 chapter, 2 language), 24 absolute directory offset D u64, 32 archive length u64, 40 sum of logical lengths u64, 48 directory CRC u32, 52 header CRC u32 computed with this field zero, 56 reserved u64 zero |
| File, 304 bytes | 0 original path NUL-terminated and zero-filled to 256, 256 logical length u64, 264 first reference index u32, 268 reference count u32, 272 raw SHA-256 digest of logical content (32 bytes) |
| Reference, 16 bytes | 0 logical start within the file u64, 8 physical extent index u32, 12 decoded length u32 |
| Physical extent, 32 bytes | 0 absolute data offset u64, 8 decoded length u32, 12 stored length u32, 16 CRC of stored bytes excluding padding u32, 20 kind u32, 24 reserved u64 zero |

The directory contains the three arrays in table order starting at D, D + 304F and D + 304F + 16R. Its exact length is 304F + 16R + 32E, at most 64 MiB, and its CRC covers all three arrays. Use 64-bit products, require D within the archive and compare the computed length with archive length minus D. The host limits physical and cumulative logical lengths to signed 64-bit seek range. File records are strictly ordered by normalized key. Empty files have zero references and first index zero. Lists cover logical bytes exactly, in order from zero. A whole-file alias reuses the entire list with the same length and digest. Partial list overlap, gaps, unreferenced records, zero lengths, unknown kinds, invalid padding and trailing data are errors. Physical records describe disjoint payloads in ascending order. Reuse an extent by its index only.

## Units and codecs

All kinds except 1 have equal decoded and stored lengths. SHA-256 selects whole-file and typed-unit candidates. A hit is compared byte for byte with the existing stored representation after any outer decoding. Distinct collisions stay in the bucket. Whole-file aliases are counted first. For each distinct reference list, `*_duplicates` counts references to an already stored unit and `*_saved` sums their byte lengths. Repeated units count both within one file and across files. A whole-file alias contributes only to alias totals. Multiple VAP keys naming the same interval contribute one reference, while equal wave bytes at two different offsets can save a unit.

| Kind | Representation |
|---|---|
| 0 | Raw ordinary block, 65,536 bytes except the final block |
| 1 | With `--lz4`, independent LZ4 block with no frame header or dictionary, only when 100 × stored < 96 × decoded. The decoded length follows the kind 0 rule. |
| 2 | Raw private metadata or gaps, including the original inner headers and checksums |
| 3 | One AMB1 v3 stored block copied as-is after the 236 + 12 × block count directory |
| 4 | One ALC3 v7 mesh, including original four-byte rounding. Length before rounding is 12 × vertices + 28 × nodes + 10 × triangles. Meshes smaller than 4096 bytes follow ranks in the front. Others start at Front.bytes. Both runs follow descriptor order. Instances, transforms, sums, TLAS, order, ranks and solids stay private. |
| 5 | One complete VAP1 IMA wave, up to 32 MiB. Bank payload is limited to INT32_MAX bytes. The original LZ4 index and cue records remain in the bank. Equal logical intervals in a bank name the same wave. Distinct intervals are visited in physical bank order. Partial overlap is invalid. |

The packer and verifier share the layout parser. Tests independently check the on-disk starts, lengths and kinds against fixed AMB, ALC and VAP fixture boundaries. The verifier reads the reconstructed AMB, ALC and VAP metadata and checks the expected unit boundaries and kinds against the references. This includes every VAP wave record, even when several keys name the same interval. A split wave fails even with valid CRCs and an unchanged logical digest. These are storage checks. Internal game semantics and source authenticity require the cook checks and a trusted manifest. No UPK bytes are stripped or rewritten.

## Lot C reader budget

A possible mount plan preopens common, current chapter, language and an audio handle, with four slots for movies, base or transitions. Keep a single shared pool of 96 directory pages of 16 KiB (1,572,864 bytes) plus fixed tags, mount headers and record scratch below 2 MiB. Stream the directory CRC at install or mount. Binary search file keys and the selected file's reference starts. Both File (304 bytes) and Extent (32 bytes) can straddle 16 KiB pages. The extent array starts at D + 304F + 16R, guaranteed only 16-byte alignment. A 16-byte Reference cannot straddle a page. A crossing record needs at most two pinned pages and a 304-byte scratch record. Resolve the physical ID directly. Preallocate decode buffers and file views separately, before the game loop. Use positional reads, hold pins through completion and reserve independent audio I/O. For kind 5 a single physical base plus the intra-wave offset serves the entire stream without a block decoder.

The combined host archive averaged 20 physical runs per ALC file (p90 66, maximum 215). For Lot C, gather a bounded window of references into a preallocated queue, retain each logical destination, sort by physical offset and combine adjacent reads. Scatter completed ranges into their logical positions, reuse the queue for the next window and keep the audio handle independent. Measure read count, bytes, latency percentiles and audio underruns against sequential logical reads on real hardware before choosing the window size.

These are design budgets for a future runtime. The host verifier materializes the bounded directory and streams payloads in 64 KiB chunks. VAP index buffers are capped at 4 MiB each. Split deployment inputs to fit filesystem and reader limits. The format does not automatically shard archives or provide cross-archive deduplication.
