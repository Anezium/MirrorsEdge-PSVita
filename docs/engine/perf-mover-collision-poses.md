---
title: Rebuild the collision of a mover only when its transform bits change
kind: perf
scope: engine
status: host-proven
commits: [9fd8cfab, 9b66cebc, a262fef5, 168bf333, 538bbddc]
files: [src/core/collision.cpp, src/core/collision.h, src/core/movement.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Doors, lifts and other `InterpActor` meshes must collide at their live position, and each sweep computed it.

## Cause
A cooked collision world is static. A mover needs its matrix, inverse and bounds from `Location`, `Rotation`,
`DrawScale`, `PrePivot` and the component transform, which scripts and Matinee write at any time.

## Change
- Mover instances are listed when a level is adopted (`instanced_movers_` in `src/core/collision.cpp`), with
  the address of the collision flag they share. A disabled mover is skipped before its pose is read.
- The packed inputs of the pose are kept. When the bits are equal, the matrix and bounds are reused.
- During a single read-only walking step, a scope says that no script can run, and poses are not even
  compared again (a262fef5).
- Moving brushes are refitted, not rebuilt.

## Why it is safe
The comparison is on raw bits, so every writer is seen. The scope of a262fef5 must not contain anything that
calls a script or moves an actor; the encroachment and touch code stays outside of it.

## Proof
Unit tests on moving brushes and on movers disabled, moved and scaled between two sweeps; golden replay hashes
unchanged.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Any | not measured in isolation | not measured in isolation |

## Limits and reuse
Only `InterpActor` placements stored with a local mesh are treated as movers. In a new game, check which other
classes move their collision (`KActor`, vehicles) and that the cook keeps a local mesh for them.
