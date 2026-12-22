---
title: Stop visibility rays on the first accepted world obstacle
kind: perf
scope: engine
status: host-proven
commits: [83a3bb98]
files: [src/core/collision.cpp, src/core/collision.h, src/core/level_collision.cpp, src/core/level_collision.h, src/core/me_ai.cpp, src/core/me_trace.h, src/core/movement.h, src/core/natives_engine.cpp, src/vita/me_main.cpp, tests/unit/test_level_collision.cpp]
games: [Mirror's Edge]
---
## Problem
Bot sight, CanSeeByPoints and zero-extent FastTrace only ask whether
the world blocks a segment. On the Office route a guard can ask again
about the same wall on successive ticks.

## Cause
The nearest-hit implementation walked every level and continued through
each mesh after finding an acceptable obstruction.

## Change
Give collision worlds a boolean ray query with nearest-hit fallback. On
instanced levels, stop at the first accepted obstacle. Try the last static
instance for this observer and query purpose first. Each world has 64
direct-mapped slots. Clear them when changing the level set. Skip the
sweep memo for these rays. Keep actor tests after a clear FastTrace.

## Why it is safe
A hint stores indices, never a hit. It must pass the new bounds, triangle,
collision policy and live filter tests. A miss runs the whole query,
including live movers. Extra brush and replacement colliders retain their
normal merge. Sight targets are pawns outside the level geometry. Worlds
that trace actors use the nearest hit to distinguish a visible target.
Extent queries, contact details and hit collection retain their old paths.

## Proof
The obstacle test changes the live filter, drops the level and loads a
different wall. The mover test moves a door between casts. Skipping the
filter and skipping movers in two private builds failed the corresponding
assertions. ME_CHECK_ANYRAY compared against the nearest hit on Mac.
Office deaths gave 5951 casts, 3604 hint hits. Start to Plaza gave 15283
casts, 11901 hint hits. Zero differences. All gameplay rows and player
observations matched 6c9bc096 on both routes.

## Gain
Host, three pairs with the [window comparison](perf-trace-window-leaves.md)
protocol. Mean whole-tick instructions in millions fell from 4.835 to 4.651
in the fight (3.80%) and 5.578 to 5.314 in the climb (4.73%). The slowest
22 climb frames averaged 9.788 versus 9.500. Of 433 climb frames, 23 cost
more, at most 0.495 M on frame 7893. Vita time is unmeasured.

## Limits and reuse
Use this shortcut only where the identity and distance of the obstacle are
irrelevant and the filters are predicates. Slot collisions can lose reuse.
Set ME_ANYRAY_SLOW on host or create anyray_slow.flag at the Vita data root
before boot to force nearest hits. The boot log records the selected mode.
