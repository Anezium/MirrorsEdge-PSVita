---
title: Filter teleport contacts in snapshot order
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [142071ed]
files: [src/core/actor_collision.h, src/core/actor_collision.cpp, src/vita/me_main.cpp, tools/me_pad_bench.cpp, tests/unit/test_actor_collision.cpp]
games: [Mirror's Edge]
---
## Problem

Teleporting bots pay for two passes over the level, including thousands of actors without usable collision bounds.

## Cause

The touch grid omits world geometry and some primary components. It can also retain an old volume shape. Using it alone would lose contacts.

## Change

Filter the ordered snapshot one slot at a time. Test live flags and reject geometry early for encroachment. If the class lacks all three actor-level fallback fields, only a cylinder, box or brush component can yield a valid shape. teleport_full.flag selects the original tests.

## Why it is safe

These are necessary conditions from destination_pair, actor_shape and overlaps_destination. The moved shape and actor list stay fixed. Each next slot reads the current component and fields after any callbacks. The original Touching cleanup visits all prior contacts, even those no longer overlapping.

## Proof

ME_CHECK_TELEPORT=1 runs the full contact test on every rejection. The synthetic callback test covers movement, collision enable, destruction, spawn, old touches and an EncroachingOn veto in both modes. Both modes matched all five aeb0ff5f replays with ME_CHECK_BINDINGS=1, including draw, trace and prop bytes.

## Gain

Host medians of three alternating runs, destination µs on E3 frames 5, 18 and 24 fell from 1124, 754 and 482 to 881, 687 and 386. Plaza frame 39 fell from 794 to 708. Vita not measured.

## Limits and reuse

The streaming filter still visits every actor slot. No spatial index is trusted across raw writes and callbacks. Keep the shape eligibility test in step with actor_shape.
