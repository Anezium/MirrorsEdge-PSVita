---
title: Clip static collision leaves to each short trace window
kind: perf
scope: engine
status: host-proven
commits: [2293af2f]
files: [src/core/collision.h, src/core/collision.cpp, src/core/collision_instanced.h, src/core/level_collision.cpp, src/core/level_collision.h, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
A short movement probe can repeatedly walk a large building mesh even when only
one wall is near the pawn.

## Cause
The existing 24 windows listed whole static placements. Their bounds include
empty space. An unchanged placement may contain hundreds of distant faces.

## Change
Keep up to 192 static placements in traversal order. Only visit a placement's
mesh tree when a cast first reaches it and passes the live filters. Store the
projected leaf boxes and triangle masks, including a valid empty result. Apply
live filters and the exact contact kernel on every cast. Keep at most 64 leaves
per mesh and 512 per window. If either bound is exceeded, discard just the
partial list and use ordinary traversal for that mesh until window replacement.
This avoids building unused lists and losing all neighbours to a dense mesh.
Set window_slow.flag at boot or ME_WINDOW_SLOW on the host for the old path.

## Why it is safe
The window contains the swept box with two units to spare. Both the triangle
bounds and the plane must intersect it. Pad the bounds by twice the ray
barycentric tolerance times the largest span and keep inclusive boundaries.
Allow for cancellation in the plane normal using the product of the maximum
absolute edge components and the sum of absolute center offsets. The needle
regression uses a host ray hit at fraction 0.4 that the former plane test
discarded. Retaining an uncertain leaf allows the regular kernel to decide.
Preserve the cooked rank, placement order and first resident level on a tie.
Moving instances never enter this list. Level changes and rebinding clear it.
Nested queries run outside the window while its owning trace is active.

## Proof
The synthetic overflow test fills 64 leaves, overflows a different placement
with 65, then appends another list. Removing the per-mesh cap fails the test.
ME_CHECK_WINDOWS uses a full traversal outside the window as its reference.

Both Mac replays matched the preceding build on reported gameplay and player
observations. ME_CHECK_WINDOWS compared 163784 casts from Start to Plaza and
100779 in the Office death replay with zero differences. Run alc3_clipped_window
and alc3_short_sweeps. Removing the ray padding fails the new boundary check.

## Gain
Original eager implementation, Host, Apple Silicon. Count instructions on the game thread around the whole
tick_pad call, using thread_selfcounts. A two-instruction loop of 1000000
iterations measured 2001649 instructions including the counter calls.
Process-wide counters were too noisy for the tail because they include workers.
Run three pairs in order new/old, old/new, new/old, using ME_WINDOW_SLOW
and holding the later mover block switch on its old path for both sides.
Enable the ordinary touch index, capture E3 character poses outside the
measurement, and match player positions at all 1675 frames from 6484 to 8158.
The approach to the ledge divides 1242 fight ticks from 433 climb ticks.

| Pair | Office mean, old to new | Climb mean, old to new | Slowest 22 climb ticks, old to new |
|---|---:|---:|---:|
| 1 | 5.432 to 5.141 | 6.071 to 5.952 | 10.623 to 10.385 |
| 2 | 5.417 to 5.139 | 6.059 to 5.953 | 10.605 to 10.390 |
| 3 | 5.460 to 5.096 | 6.097 to 5.904 | 10.669 to 10.311 |

All entries are millions of instructions. Taking the median of each frame's
three observations first gives 5.432 to 5.134 in the fight (5.49% fewer) and
6.072 to 5.946 in the climb (2.07% fewer). The climb p95 falls from 8.508 to
8.166. The slowest 5% average falls from 10.621 to 10.375 when ranked separately
and to 10.368 when following the original 22 frames. Four of those 22 cost more,
up to 0.545 million extra. Across the whole climb 124 ticks cost more. The
largest increase was frame 7811, from 6.164 to 7.076 million. This is the
whole tick difference, which cannot isolate list construction. Vita timing
still needs the display bench.

## Limits and reuse
Enable ME_CHECK_WINDOWS only for host validation with repeatable query filters.
It executes the query again outside the window and checks identity, rank,
fraction, contact depth, position and normal. The mesh and sweep tolerances are
part of the argument. Recheck them when changing a contact kernel.
