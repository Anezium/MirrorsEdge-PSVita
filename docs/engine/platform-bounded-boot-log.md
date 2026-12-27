---
title: Bound the Vita boot log and collect both segments
kind: platform
scope: engine-in-game-file
status: host-proven
commits: [ffbbb2fab]
files: [src/core/card_writer.cpp, src/core/card_writer.h, src/core/me_sp01.cpp, src/core/me_sp01.h, src/vita/me_main.cpp, tools/deploy/install.py, tools/deploy/accept.py, tools/deploy/quick_console.py, tests/tool/test_deploy.py, tests/unit/test_me_save_hud.cpp]
games: [Mirror's Edge]
---
## Problem
The append-only boot log reached 623 MB on a Vita. Every launch and every story session shared its history.

## Cause
The main file and a second handle for story diagnostics both appended. A handle kept open during rotation could
continue writing the wrong segment.

## Change
One stream starts empty at launch. The card worker splits writes at 2 MiB and retains one preceding segment in
`boot.log.prev`. Inline diagnostics stop at one segment and report overflow. The collectors recognise the bounded
launch marker, join both parts when necessary and still support saved offsets for older builds.

## Why it is safe
Only startup and the card writer may open a segment. Even an oversized batch cannot cross the byte limit.
If the worker cannot start, the single-segment path needs no rotation. Collection refuses a missing launch header.

## Proof
`me_boot_log_truncates_and_bounds_even_one_large_batch` starts with an old file and writes through two boundaries.
The `BootLog` deployment case uses a memory card fixture for a split line, a lost header and legacy offsets.
The cap test and all four existing card log tests passed on Linux. The deployment suite passed 68 tests
and skipped one.

## Gain
Host tests use 16-byte segments. Vita has at most 4 MiB across the two segments of a launch.

## Limits and reuse
The preceding segment belongs to the current launch. Collection of a complete run requires its header to survive.
Windows host builds use a regular file and only truncate at startup. The Vita and POSIX builds use a stream callback.
