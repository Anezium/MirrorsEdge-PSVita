---
title: What every cooked file must say about its origin
kind: format
scope: engine
status: host-proven
commits: [3459acfa, 6c35186a, d8373de2, 7082179c]
files: [src/core/cache_hash.h, src/core/collision_revision.h.in, src/core/body_blob.h, src/core/native_retention.h, src/vita/texture_pack.h, tools/amr_stage_pack.py]
games: [Alice, Mirror's Edge]
---
## Problem
A cooked file from yesterday's code or from another copy of the game loads without error and gives a wrong game.

## Cause
The console works with files derived from the packages, and each one depends on the packages, the configuration, the cook
options and the code that made it.

## Change
Each format starts with a magic name and version, then:
- the identity of the source: size, GUID or hash, and the export count when export numbers are used;
- a revision, computed at build time from the source files of `src/core`, for files whose content depends on parsers;
- the identity of the pack it was deployed with;
- a checksum of the content.

| Magic | Content | If it does not match |
|---|---|---|
| ACC1, ALC1, ALC3 | collision | ALC: error. ACC1: slow rebuild |
| AMB1 | package bytes | reads the package |
| NRM1 | late assets | missing: old walk. Invalid: error |
| VSC1, VSL1 | scene, LOD | error |
| VTP1 | textures | reads loose files |
| VAP1 | sounds | reads loose files |

## Why it is safe
A fallback is allowed only when the result is the same and the log says it. If the result could differ, stop.

## Proof
Each loader has unit tests with a damaged file, another revision and another source.

## Limits and reuse
A change of any file in `src/core` changes the revision, even a comment, and asks for a new cook. This is safe but slow.
Cheaper check of the source on the console: [samples](perf-sampled-source-identity.md).
