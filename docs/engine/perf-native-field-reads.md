---
title: Bind repeated movement and firing reads by class
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [764f282b]
files: [src/core/bound_reads.h, src/core/movement.cpp, src/core/movement.h, src/core/me_ai.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
Walking, velocity integration and bot fire decisions repeatedly resolve the
same field names on the same pawn or controller.

## Cause
Even hits in the world property cache require a generation check, a hash,
a string comparison and a class scan. Multiple movement substeps and firing
checks repeat that work on each bot.

## Change
Bind typed fields once per concrete class. Select the row at entry to pawn
physics or the fire decision. Keep reads of other objects, optional missing
fields and all writes on their original named paths. Keep the row alive across
nested calls. Validate the provider, linker generation and binding revision
on entry, as the world property cache does.

## Why it is safe
A field stores the descriptor and the spelling of the key. It reads the live
property buffer at each use, including after callbacks. Boolean bit masks and
component references use the same rules as World. Binding never interns an
optional name. Named setters retain touch invalidation, boolean notifications
and Matinee base handling.

## Proof
The synthetic test uses GroundSpeed on two classes at different offsets,
changes a value between reads, then removes a level and verifies a fresh
binding. It failed when both classes shared a row and when the cache ignored
the unload. Fast, slow and checked replays matched d0f1c149 on every frame of
Flight (16,488) and Office with two deaths (10,362). Compared exact position
bits, heading, movement, checkpoints, death state, input, VM steps, calls and
gameplay report rows.

## Gain
Host ME_CHECK_NAMES=1 compared 3,234,969 Flight and 2,177,946 Office reads
against the named getters with zero differences. With the other changes on,
process instructions over frames 7000 through 7050 including replay logging
fell from 1,054,491,001 to 1,046,942,939 in Flight and from 937,531,849 to
932,203,079 in Office. This is a single host pass. Vita timing is pending.
Compare the same Office fight with and without names_slow.flag and check
names_slow in boot.log.

## Limits and reuse
ME_NAMES_SLOW=1 selects named getters on the host. A row is for one concrete
class during one native call. A new receiver needs its own row. This change
covers the movement solver and bot fire checks only.
