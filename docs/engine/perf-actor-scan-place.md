---
title: Look at the place of an actor's cylinder before its filters
kind: perf
scope: engine
status: host-proven
commits: [dfe1e00c]
files: [src/core/actor_collision.h, src/core/actor_collision.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
A trace against the actors looks at 8 to 170 candidates. In the Office fight almost all are guards and
triggers far from the line. One script Trace spent about 81,000 instructions on that scan.

## Cause
Each candidate went through its flags, its class, its component and the building of its shape. The test that
rejects it, the bounding box of its cylinder, came last.

## Change
Keep next to each candidate where its place, its collision component, its radius and its height are. Read them live and
do the box test of the cylinder sweep first. A walking pawn does the same against other pawns. ME_ACTOR_SCAN_SLOW on the host
or actor_scan_slow.flag selects the old order.

## Why it is safe
The filters only read, so their order does not matter to an actor who is missed. The test is the one of the full sweep, with the
same expressions on the same live bytes. The class of the component is compared first, so a replaced component goes through the
old path. A ray at projectile targets tests the limbs of a pawn, which reach out of the cylinder, so pawns are not rejected there.

## Proof
Every actor is the same on all 56,093 ticks from Start to Plaza, seeds 1 to 3. ME_CHECK_ACTOR_SCAN runs the old filters and
sweep for each rejected candidate: 2,994,130 on seeds 1 to 3, 0 differences.

## Gain
Host, Office fight, seed 1, two runs each way, millions of instructions per tick: collision mean 1.220 to 1.173, p95 2.167 to 2.112.
Identical runs differ by 0.01 to 0.04, so this is close to the noise. Memory: 12 bytes per candidate in three lists.

Vita: not measured.

## Limits and reuse
Box and brush components keep the old order. The lists are still made again after a write to a collision flag.
