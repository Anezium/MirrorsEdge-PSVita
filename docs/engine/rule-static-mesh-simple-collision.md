---
title: Static meshes use their simple collision unless the package says no
kind: rule
scope: engine
status: host-proven
commits: [c7d582a7, 35cd84cd]
files: [src/core/collision.cpp, src/core/level_collision.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
With the wrong choice of shape, a player is stopped by details that the original ignores, or goes through others.

## Cause
A static mesh has two collisions: triangles (kDOP tree) and simple shapes (`BodySetup`). Two flags choose between them.
They are written in the package only when they differ from the default, and **the default is true**.

## Change
- `UseSimpleLineCollision` for rays, `UseSimpleBoxCollision` for sweeps with a size. No tag means true.
- True and no `BodySetup`: the query hits nothing. It does not fall back to the triangles.
- False: the triangles are used.

For Mirror's Edge the choice is stored in the cooked file. Alice keeps the older behaviour, both shapes together
(see [the rejected source](rejected-cooked-flags-collision.md)).

## Why it is safe
The choice depends on the type of query, so both shapes stay in the file.

## Proof
Alice, recompiled Xbox code: sub_82740C68 (defaults), sub_82745730 (line), sub_82746078 (point). Mirror's Edge, PC
executable: 0x00be3dda (defaults), 0x00dbaf6d (choice by size), 0x00dbafae (no hit without `BodySetup`).

## Limits and reuse
Same rule found in two games three years apart, so expect it everywhere. Queries that force complex collision are not
complete. Detail: [COOKED_COLLISION_FLAGS.md](../COOKED_COLLISION_FLAGS.md).
