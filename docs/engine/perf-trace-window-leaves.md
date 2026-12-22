---
title: Clip static collision leaves to each short trace window
kind: perf
scope: engine
status: host-proven
commits: [6c9bc096]
files: [src/core/collision.cpp, src/core/collision_instanced.h, src/core/level_collision.cpp, src/core/level_collision.h, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
A short movement probe can repeatedly walk a large building mesh even when only
one wall is near the pawn.

## Cause
The existing 24 windows listed whole static placements. Their bounds include
empty space. An unchanged placement may contain hundreds of distant faces.

## Change
Visit the immutable mesh tree once per window. Save projected leaf boxes and a
triangle mask in traversal order. Drop instances with empty lists. Keep applying
live filters and the exact contact kernel on every cast. A full window uses at
most 512 leaf records and 192 instance slots. On overflow traverse the full tree.
Set window_slow.flag at boot or ME_WINDOW_SLOW on the host for the old path.

## Why it is safe
The window contains the swept box with two units to spare. Both the triangle
bounds and the plane must intersect it. Pad the bounds by twice the ray
barycentric tolerance times the largest span and keep inclusive boundaries.
Preserve the cooked rank, placement order and first resident level on a tie.
Moving instances never enter this list. Level changes and rebinding clear it.
Nested queries run outside the window while its owning trace is active.

## Proof
Both Mac replays matched the preceding build on reported gameplay and player
observations. ME_CHECK_WINDOWS compared 163784 casts from Start to Plaza and
100779 in the Office death replay with zero differences. Run alc3_clipped_window
and alc3_short_sweeps. Removing the ray padding fails the new boundary check.

## Gain
Host measurements on a Mac with the same executable toggled by ME_WINDOW_SLOW
gave mean whole tick instructions of 9.544 to 9.323 million before the climb
(1242 frames, 2.32% less) and 8.940 to 8.699 million during it (433 frames,
2.70% less). Count process instructions around tick_pad on frames 6484 to 8158
of the full replay with the ordinary touch index and E3 pose capture outside
the timed region. Split at the approach to the ledge. One pair of runs, with
possible background work in the process count. Vita time remains unmeasured.

## Limits and reuse
Enable ME_CHECK_WINDOWS only for host validation with repeatable query filters.
It executes the query again outside the window and checks identity, rank,
fraction, contact depth, position and normal. The mesh and sweep tolerances are
part of the argument. Recheck them when changing a contact kernel.
