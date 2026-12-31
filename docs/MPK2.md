# MPK2 v2 · storage and runtime reader

The host tool writes MPK2. The host and Vita VFS accept MPK1 and MPK2 through the same mount API. An archive contains one independently verifiable partition. Sharing is global within that archive, including across chapter and language directories in its input. There are no references to other archives.

## Vita dependencies

Build the static Zstandard library for ARMv7 hard-float with the same VitaSDK
as the application. Zstandard 1.5.7 supports the required frame inspection
and static decoder APIs. For the full game, compile the C files in
`lib/common`, `lib/decompress` and `lib/compress` with
`ZSTD_LEGACY_SUPPORT=0` and
`ZSTD_DISABLE_ASM`. Native export retention also needs the encoder. Install `include/zstd.h`, `include/zstd_errors.h`
and `lib/libzstd.a` in the SDK target prefix or an isolated prefix selected
by `-DAMR_VITA_ZSTD_PREFIX=...`. Use a fresh CMake build directory with
`-DME_VITA=ON`. The search excludes host paths. Do not mix host cache entries
or host libraries with a target build.

## Host commands

Build the CMake targets `me_pack_v2` and `mpk2_tests`. The latter runs with `--no-skip`. The normal POSIX host unit suite includes the same cases. Both targets use the standalone `amr_codecs` library. Its incremental hashes and portable block codec have no VFS dependency. The engine retains the file-based hash helpers. Both the standard LZ4 compressor and the project's block decoder are required. The Windows host uses CNG SHA-256, other hosts use the core incremental SHA-256 implementation.

```sh
me_pack_v2 --pack data/me out/shared.mpk2 --list shared.list --partition common --lz4
me_pack_v2 --verify out/shared.mpk2 data/me --list shared.list
me_pack_v2 --pack data/me out/scenes.mpk2 --list scenes.list --partition chapter --transpose
me_pack_v2 --pack data/me out/boot.mpk2 --list boot.list --partition common --lz4 --zstd-cold
me_pack_v2 --verify out/shared.mpk2
me_pack_v2 --stats out/shared.mpk2
me_pack_v2 --extract out/shared.mpk2 out/fresh
```

For the card comparison, add `--no-vsc-split` to the pack command only.
This still checks VSC structure but uses ordinary blocks up to 64 KiB for
the scene. Default fine packing keeps typed scene ranges. Verification and
extraction infer the layout per scene from the references. Both layouts use
version 2. Compare equal source lists and identical codec flags in ABBA order.
Record real card reads, load times and frame times separately from host counters.

Use a stable source tree, an existing output parent outside that tree and a new archive name. The packer reads sources in multiple passes. The packer exclusively creates a sibling temporary file and publishes the closed archive atomically without replacing an existing name. Handled errors remove the temporary file. An abrupt termination can leave an unpublished temporary file.

For installation, require both `--verify ARCHIVE ROOT` (with the original list when applicable) and an archive SHA-256 pinned in a trusted external manifest. Standalone verification checks internal consistency. A renamed file or a changed partition with recomputed CRCs can pass that check. Source comparison detects the rename, while the pinned archive digest also covers the partition. Extraction creates a new directory under a trusted parent and removes the new tree on failure. Exit codes are 0 for success, 1 for invalid input, integrity failure or I/O error, and 2 for usage. Stats performs the standalone check. Verification with a root also compares the complete selected path set, sizes and every logical byte against the source, including aliases. Both modes compute SHA-256 for each path.

Without a list the selection is recursive, excluding files with an ASCII case-insensitive `.mp4` suffix before validating their names. An empty `--list` argument is a usage error. Keep those movies loose. A list has one relative path per line, LF or CRLF, and must omit movies. Preserve path spelling and use slash separators. List input also accepts backslashes. Symlinks, Windows reparse points (including directory junctions), device names, reserved characters, empty components, trailing dots/spaces, traversal, file/directory conflicts and duplicate normalized paths are rejected. Keys fold ASCII A–Z to lowercase and backslash to slash. Stored paths are printable ASCII with forward slashes, at most 255 bytes. A partition is `common` (default), `chapter` or `lang`. Chapter ID, locale, mount order and archive identity belong to the external installation manifest.

## Wire layout

All integers are unsigned little-endian. Byte offsets are relative to the record unless explicitly absolute. Use the byte accessors in [mpk2_format.h](../src/core/mpk2_format.h). No native structs or unaligned casts are required. The archive consists of a 64-byte header, the physical store and the directory at EOF. The store starts at byte 64. Each extent starts at the next 16-byte boundary, with zero padding up to that boundary after the preceding payload. The last extent is padded in the same way. All CRCs are IEEE CRC-32 with the usual initial and final complement.

| Record | Byte offsets and fields |
|---|---|
| Header, 64 bytes | 0 ASCII MPK2, 4 version u32 = 2, 8 file count F u32, 12 reference count R u32, 16 physical extent count E u32, 20 partition u32 (0 common, 1 chapter, 2 language), 24 absolute directory offset D u64, 32 archive length u64, 40 sum of logical lengths u64, 48 directory CRC u32, 52 header CRC u32 computed with this field zero, 56 required features u64 |
| File, 304 bytes | 0 original path NUL-terminated and zero-filled to 256, 256 logical length u64, 264 first reference index u32, 268 reference count u32, 272 raw SHA-256 digest of logical content (32 bytes) |
| Reference, 16 bytes | 0 logical start within the file u64, 8 physical extent index u32, 12 decoded length u32 |
| Physical extent, 32 bytes | 0 absolute data offset u64, 8 decoded length u32, 12 stored length u32, 16 CRC of stored bytes excluding padding u32, 20 kind u32, 24 reserved u64 zero |

The directory contains the three arrays in table order starting at D, D + 304F and D + 304F + 16R. Its exact length is 304F + 16R + 32E, at most 64 MiB, and its CRC covers all three arrays. Use 64-bit products, require D within the archive and compare the computed length with archive length minus D. The host limits physical and cumulative logical lengths to signed 64-bit seek range. File records are strictly ordered by normalized key. Empty files have zero references and first index zero. Lists cover logical bytes exactly, in order from zero. A whole-file alias reuses the entire list with the same length and digest. Partial list overlap, gaps, unreferenced records, zero lengths, unknown kinds, invalid padding and trailing data are errors. Physical records describe disjoint payloads in ascending order. Reuse an extent by its index only.

## Units and codecs

The revision remains 2. At header offset 56 bit 0 selects typed graphics boundaries and permits transposed LZ4. Bit 1 permits cold Zstd frames in a common partition. Other bits are invalid. Zero selects the original Lot B/C rules, including fixed blocks for graphics. Old readers reject the nonzero field before mounting. With no recognized graphics or cold option the writer keeps the zero mask. A single block never needs two codecs.

Kinds 0 and 2 through 5 have equal decoded and stored lengths. SHA-256 selects whole-file and typed-unit candidates. A hit is compared byte for byte with the existing stored representation after any outer decoding. Distinct collisions stay in the bucket. Whole-file aliases are counted first. For each distinct reference list, `*_duplicates` counts references to an already stored unit and `*_saved` sums their byte lengths. Repeated units count both within one file and across files. A whole-file alias contributes only to alias totals. Multiple VAP keys naming the same interval contribute one reference, while equal wave bytes at two different offsets can save a unit.

| Kind | Representation |
|---|---|
| 0 | Raw block, up to 65,536 bytes. Ordinary files restart at zero and graphics restart at each span |
| 1 | With `--lz4`, independent LZ4 block with no frame header or dictionary, only when 100 × stored < 96 × decoded. The decoded length follows the kind 0 rule. |
| 2 | Raw private metadata or gaps, including the original inner headers and checksums |
| 3 | One AMB1 v3 stored block copied as-is after the 236 + 12 × block count directory |
| 4 | One ALC3 v7 mesh, including original four-byte rounding. Length before rounding is 12 × vertices + 28 × nodes + 10 × triangles. Meshes smaller than 4096 bytes follow ranks in the front. Others start at Front.bytes. Both runs follow descriptor order. Instances, transforms, sums, TLAS, order, ranks and solids stay private. |
| 5 | One complete VAP1 IMA wave, up to 32 MiB. Bank payload is limited to INT32_MAX bytes. The original LZ4 index and cue records remain in the bank. Equal logical intervals in a bank name the same wave. Distinct intervals are visited in physical bank order. Partial overlap is invalid. |
| 6, 7, 8 | Byte transpose with stride 2, 4, 24 respectively, followed by one ordinary LZ4 block. Requires bit 0. |
| 9 | A single Zstd frame for a cold block. Requires bit 1. No dictionary, skippable frame, concatenation or trailing bytes. |

### Block boundaries

The layout is derived from the normalized extension and the inner magic and version. Unknown graphics versions use ordinary blocks. Recognized layouts with malformed ranges fail packing and verification. Each span and gap is split into successive 65,536-byte blocks followed by its exact remainder. Padding, headers and trailing bytes are included. Equal decoded blocks share storage within each graphics family. The first stored representation determines the inverse transform even when identical bytes occur in different fields.

- VSC1 v3 (`.vsc`) uses the 96-byte header and the 32-byte draw records. Sort the two streams independently by start. Require exact disjoint coverage of the 24-byte vertices and U16 indices, with no holes or overrun. Draws, materials, texture references, lightmaps, bindings and strings form separate tables.
- VSL2 (`.vsl`) keeps the 56-byte header and length-prefixed level names together. Groups, clusters and relative indices use 4, 72 and 2 bytes per entry.
- VLP3 (`.vlp`) starts with the 48-byte header, 176-byte levels, 40-byte images, references and source digests. Sort nonempty file spans for welded vertices, LOD, metadata and images by file offset. The memory-only index reservation has zero file offset and consumes no disk bytes.
- VTX1 v1 (`.vtex` or `.vtx`) uses the 24-byte header, name and 16-byte mip descriptors. Each addressed mip starts its own span. RGB9E5 stays an opaque four-byte word. No floating-point conversion, texture decoding, swizzling or mip selection occurs.

### Codec selection and bounds

`--transpose` enables LZ4 and one additional candidate per eligible block. Try stride 24 on VSC and VLP vertices, 2 on VSC and VSL indices, 4 on VSC fixed tables and bindings, VSL groups and clusters, the other VLP spans and RGB9E5 mips. For n bytes, stride s and q = floor(n/s), write input byte i × s + lane to lane × q + i for each complete word. Copy the last n mod s bytes at their original offsets. Accept only if 100 × stored < 96 × min(raw, ordinary LZ4), including ordinary compression that narrowly missed the threshold. Invert after decoding into the upper half of the workspace, reusing the 64 KiB input half for the result. The stored CRC covers the encoded payload. The file digest covers the restored byte stream.

`--zstd-cold` is an explicit declaration that the selected common-partition MEUP, VST and INI files are preloaded outside gameplay. The writer rejects this flag on other partitions and excludes other file types, including banks. A cold file cannot supply compressed bytes through an alias to a hot file. Zstd level 9 uses windowLog 16 and independent blocks up to 65,536 bytes. Accept only if 100 × stored < 96 × the current best size. Before decoding, require an ordinary frame with a known content size equal to the reference length, zero dictionary ID, window at most 65,536 bytes and exact input consumption. Check the decoder return length as well. A static context in each fixed arena uses no allocator during reads. The linked Zstd library must provide the static context and frame inspection APIs. A cold mount fails if the context does not fit. Confirm preload timing in the integration and console runs.

The packer and verifier share the layout parser. Tests independently check the on-disk starts, lengths and kinds against fixed AMB, ALC and VAP fixture boundaries. The verifier reads the reconstructed AMB, ALC and VAP metadata and checks the expected unit boundaries and kinds against the references. This includes every VAP wave record, even when several keys name the same interval. A split wave fails even with valid CRCs and an unchanged logical digest. These are storage checks. Internal game semantics and source authenticity require the cook checks and a trusted manifest. No UPK bytes are stripped or rewritten.

## Runtime reader

Call `amr::vfs::mount_pack(archive, root, &error)` for each partition. The first four bytes select the reader. As with MPK1, loose files win, then the most recently added matching mount wins. Replacing a path keeps its priority. Keys use ASCII case and separator folding. Directory listings merge immediate children and preserve the winning spelling. Settings mounts advance the configuration generation. An open view keeps the original descriptor and generation alive after detach. MPK2 lookup distinguishes Found, Missing and Error. Only Missing continues to an older mount. A failed page read or invalid record stops lookup with EIO, including through stat, File::open and stdio. Payload I/O, CRC and codec failures also fail the selected read without retrying another archive.

The runtime checks header fields, exact 64-bit bounds and header CRC before reserving a reader. One forward scan through a 16 KiB buffer checks directory CRC, path syntax and strict order, reference ranges, logical total, physical placement, kinds and codec sizes. On access, the reader checks the selected logical interval and matching decoded size again. All compressed blocks are CRC-checked before decoding. Direct partial reads do not hash entire raw units. Keep the installation checks above for all payload CRCs, padding, alias and unit semantics, path conflicts, logical hashes and authenticity.

### Memory and I/O

- One shared LRU holds 96 pages of 16 KiB (1,572,864 bytes) relative to D. A File can cross a page. An Extent can start 16 bytes before the end because its array starts at D + 304F + 16R. A Reference fits in one page. The reader copies one fragment at a time into a record of at most 304 bytes. No pin survives the copy. A filling page is reserved while its positional I/O runs outside the tag lock.
- The budget also includes the scan buffer, fixed tags, three 128 KiB workspaces with 32 ranges and two 128 KiB static Zstd arenas for the non-audio workspaces, eight reader slots and allowances for mount headers, paths and scratch. A compile-time assertion bounds the sum below 2.5 MiB. The first mount allocates the pool. The last reader releases it. Detached views still occupy slots. Keep archive and root paths within 1,024 bytes each. Leave a free slot for replacement. Caller buffers, open file views, listing results, stream adapters and legacy MPK1 storage are separate.
- A lower bound on file keys starts a lookup or a prefix scan. A binary search on logical starts selects the first reference for a read. Further references advance sequentially. The reader sorts windows of up to 32 direct ranges by physical offset, coalesces overlaps, adjacent ranges and gaps of at most 15 bytes within 128 KiB, then scatters into logical order. Larger single ranges go directly to the destination. A workspace reuses its last decoded 64 KiB block until displaced. A read of complete compressed blocks can gather up to 16 adjacent aligned extents into 64 KiB, validating each CRC and decoding each frame independently. An audio bank uses the gather buffer alone.
- Each archive uses one descriptor plus a second descriptor when waves are present. VAP banks use the independent descriptor for page misses and payloads and have a separate workspace for multi-range reads. A single wave read bypasses the gather and decode locks. Vita uses `sceIoPread`, POSIX uses `pread`, and Windows serializes seek/read separately per descriptor. No payload read opens a file or allocates a buffer.
- Use `File::physical_slice(offset, length, &path, &base)` for a nonempty interval in one uncompressed extent, including a complete kind 5 wave or a subrange. `File::backing_slice` covers a whole direct file. Hold the view and keep the installed archive immutable while using physical offsets. The audio bank reads through `File::read_at`. The Windows stdio adapter materializes a seekable delete-on-close temporary because UCRT lacks cookie streams. On Vita and POSIX this adapter remains a callback stream.

### Tests and measurement

Build the host target `mpk2_vfs_tests` with `AMR_TEST_SWITCHES` enabled and run both checks.

```sh
mpk2_vfs_tests --no-skip
amr_unit_tests --no-skip mpk2_vfs_
```

The source parity test uses a generated tree by default. To check a private cook, set `ME_MPK2_ROOT`, `ME_MPK2_LIST` (one relative path per line) and `ME_MPK2_ARCHIVE` to the inputs and verified output of the pack command. Run `mpk2_vfs_tests --no-skip mpk2_vfs_source_parity` to compare directory names, sizes, full reads and randomized fragment lengths against the sources, including independent SHA-256 streams.

Test switches expose cumulative payload requests, logical extents, page hits and misses, and the budget in bytes. Payload requests exclude directory traffic. The combined host archive from Lot B averaged 20 physical runs per ALC file (p90 66, maximum 215). The 32-range window is provisional. Lot G must measure read counts, bytes, latency percentiles and audio underruns against sequential reads in an ABBA run on a real Vita. Host byte parity alone gives no console performance verdict.
