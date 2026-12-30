---
title: Cook the package bytes the parsers read into one blob
kind: perf
scope: engine
status: host-proven
commits: [6c35186a, 526a9b61, 24cbf60a, 9c57c685]
files: [src/core/body_blob.h, src/core/body_blob.cpp, src/core/body_blob_cook.cpp, src/core/package.cpp, tools/body_blob_format.py]
games: [Alice, Mirror's Edge]
---
## Problem
Starting a level read the packages with thousands of small card reads: 3,543 reads and 33.61 MB for the nine
startup packages of Alice, of which 12.26 MB were really used to create objects (6c35186a, 9c57c685).

## Cause
UE3 creates an object by parsing the first bytes of its export. The exports are spread over the file, and each jump
of the reader pulls bytes nobody uses. On the Vita the card gave 3.0 to 3.8 MB/s (console run att9, 9c57c685).

## Change
An offline tool writes `<package>.amb` (magic `AMB1`) with exactly what the parsers will ask for, in three sections:
tables and per-export index, field bodies, first bytes of each instance. Each section is LZ4 blocks of 64 KiB, read
in sequence. The reader API did not change, so no parser changed. Packages without a blob use a 16 KiB read window,
and 1 KiB after a jump.

All workers share a limit of 16 open package and blob streams. Binding a blob closes the package stream.
A cold read outside the saved window reopens it after checking the file version and size. Eviction preserves
the window, cursor and byte counts. Releasing bodies closes both streams. Cold collision builds can still
read the package until the loader releases its bytes.

## Why it is safe
The header holds the revision of the core sources, the pack identity and the package size, and each block has a
CRC. A missing or stale blob logs once and falls back to the package. The index is produced by the same function
that decides what to read at run time, so both agree.

## Proof
900 raw state rows are identical with and without the blob; 30,160 objects and 8,167,139 property bytes counted the
same (6c35186a). For Mirror's Edge the graph hash is identical (526a9b61).

The host test `body_blob_stream_file_limit` loads 36 packages with blobs. Peak open streams fell from 72
to 16, with none left open after body release.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Alice, 9 startup packages | 3,543 -> 40 reads, 33.61 -> 5.49 MB | not measured in isolation |
| Mirror's Edge boot table, 2026-12-16 | 4,388.219 -> 3,140.288 (better reads) -> 1,547.526 ms (blob) | not measured in isolation |

## Limits and reuse
Works for any UE3 package the runtime can already parse. **Every change in `src/core` invalidates the blobs**, because
the identity is a hash of the sources: cook again before each device test. Detail:
[ME_BOOT_PERF.md](../ME_BOOT_PERF.md).
