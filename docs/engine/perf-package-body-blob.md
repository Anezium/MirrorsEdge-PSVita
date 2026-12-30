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

Each reader serializes its own cursor and window. A RAM hit updates an atomic recency stamp.
Only slot reservation, pinning and removal share the pool mutex. A seventeenth disk request
waits if all slots are busy. Closing streams still occupy a slot until close returns.
The Windows stat adapter uses a temporary descriptor to identify the volume. A path check
rejects missing files first, then the adapter runs with a slot reserved.
Cold misses can add a stat, open and seek on the calling thread. The first capped host build
raised physical opens on SP01b boot from 68 to 106 and held the mutex across disk reads.
The revised pool performs all file operations outside that mutex.

On Vita, each AMB open or reopen sets `_IONBF` before the first seek. VitaSDK newlib
otherwise refills its default buffer in 1 KiB chunks. The package window already handles
the 236-byte header and the single table read (12 bytes per block). Each nonempty
section requests its stored bytes once. Any prefix in the window reduces the disk read.
This avoids a second 128 KiB buffer per stream.

In an ARM newlib host probe, a cold 873,007-byte section took 853 read calls with
the default buffer, 7 with 128 KiB and 1 with `_IONBF` when the backend returned all
requested bytes. The same counts apply to `funopen` callbacks. Inside a compressed
MPK1 entry, each uncached 64 KiB block still needs its own archive read and decode.

A parked packed stream releases its archive reference. Keep the archive mounted while readers
need it. A changed generation fails the version check. A failed open reports the path and errno
and permits a later retry. CRC and codec failures remain permanent for that section.

## Why it is safe
The header holds the revision of the core sources, the pack identity and the package size, and each block has a
CRC. A missing or stale blob logs once and falls back to the package. The index is produced by the same function
that decides what to read at run time, so both agree.

## Proof
900 raw state rows are identical with and without the blob; 30,160 objects and 8,167,139 property bytes counted the
same (6c35186a). For Mirror's Edge the graph hash is identical (526a9b61).

The host test `body_blob_stream_file_limit` loads 36 packages with blobs. Peak open streams fell from 72
to 16, with none left open after body release. With test switches enabled,
`body_blob_independent_readers` blocks one reader during disk I/O and checks another
reader and a parked destructor. `body_blob_all_slots_pinned` holds all 16 reads until
a seventeenth request is waiting.

On Windows, the SP01b harness simulated 3.5 MB/s for 30 seconds with forced zone requests.
Base 34b4f1e2 and the revised pool recorded zero main-thread lock waits above 0.2 ms and
zero main-thread physical opens in ticks. Forced zone changes include timeouts. This measures
lock contention on the host. Card latency remains unmeasured.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Alice, 9 startup packages | 3,543 -> 40 reads, 33.61 -> 5.49 MB | not measured in isolation |
| Mirror's Edge boot table, 2026-12-16 | 4,388.219 -> 3,140.288 (better reads) -> 1,547.526 ms (blob) | not measured in isolation |

## Limits and reuse
The core source hash changes even when the file format stays the same. Reuse of v0.0.4 data
(`b6ccb7521dc31c44a1e5b564dfb0df7f024695b9fc10913ebd7d51d679c15f71`) without reconversion
depends on the sealed revision alias audited at final v0.0.5 integration. This change alone
does not enable the alias. Without it, cook again. See [ME_BOOT_PERF.md](../ME_BOOT_PERF.md).
