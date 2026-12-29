---
title: What every cooked file must say about its origin
kind: format
scope: engine
status: host-proven
commits: [3459acfa, 6c35186a, d8373de2, 7082179c, 790bcdd5, 2526ec43]
files: [src/core/cache_hash.h, src/core/collision_revision.h.in, src/core/body_blob.h, src/core/native_retention.h, src/vita/texture_pack.h, tools/amr_stage_pack.py, tools/deploy/trial_cook.py]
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

The normal build keeps the full core hash. Global ACC1 v3, AMB1 v2 and [v3](format-wsn1.md), the source receipt,
sample indices and the checkpoint store use it. NRM1 also hashes its host cooker. The
ALC1 and ALC3 images instead key the algorithm version, configuration, source packages
and placed inputs. The Flight index header and every row carry or depend on the core
revision. Older indices have only signed rows.

For private ME trials only, pass `-DME_TRIAL_REVISION=<installed 64 lowercase hex digits>`
to both builds. Empty is the default. The readers additionally accept this one AMB1
and collision source identity. The first signed row fixes the revision of an index
without a header. An index with a header must use that revision throughout. Writers,
global ACC, NRM and checkpoint slot checks keep their normal revision. Trial profiles
live in `ux0:data/MirrorsEdge/trial-save`. Automatic routes use no profile files.

The uncompressed trial SELF carries `ME_TRIAL_ONLY_V1` and logs the installed and
current revisions. The release and installer entry points in this tree refuse that
marker. Never use an older checkout's release wrapper to qualify a trial.

## Proof
Each loader has unit tests with a damaged file, another revision and another source.

At each full release, run the following check on the cook host against the accepted
unpacked output. The host build needs `amr_body_cook`, `me_cook_collision` and
`me_sp01_cook`. This also checks a candidate before any trial.

    python3 tools/deploy/trial_cook.py "$WORK/host" "$OUT" "$WORK/stage/legacy"

The check regenerates SP00, Edge and all installed Flight zones in a temporary
directory. It compares all ALC bytes, and all AMB1 bytes except the separately
checked revision and header CRC. It verifies sample signatures before comparing
every ordered fingerprint and source digest. A missing file, an extra file or an
unsupported ACC or NRM requires a normal release. Different payloads must be cooked
and installed together with their reader.

## Limits and reuse
The host linker maps at c5fb1445 include AI, Kismet and streaming in all four tools.
The Mac linked 91 C++ objects for each of the body and SP00 cookers, 97 for the
story cooker and 92 for native retention. In particular, the offline world registers
an unload listener and the story cooker also supports audio streaming. A file list
that drops those dependencies would fail a link check. Byte equality qualifies
only this staged ME input set. It cannot establish general reader compatibility
or qualify changes to other formats such as scenes, textures or audio. A Mac
recook of a Linux stage failed on the serialized Tutorial_Art mesh even with an
identical source key and triangle corner hash. Use the original host and toolchain.

Cheaper check of the source on the console: [samples](perf-sampled-source-identity.md).
