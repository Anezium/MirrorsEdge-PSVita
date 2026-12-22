---
title: Sort opaque draws by GPU state and skip repeated binds
kind: perf
scope: engine
status: host-proven
commits: [48a60052]
files: [src/vita/render.cpp]
games: [Mirror's Edge]
---
## Problem
A large scene has thousands of draws, 4,310 in one zone of Mirror's Edge, and each one set its programs, textures and
uniforms again.

## Cause
The cooked scene is in actor order, so two neighbours rarely share a material.

## Change
Visible draws are put in three lists. Opaque and masked draws get a 64-bit key: masked, vertex lit, two-sided, sRGB,
special tint, other flags, light map, texture. They are sorted by key, and a bind equal to the current one is skipped.
Blended draws are sorted by distance, far to near.

## Why it is safe
The depth buffer makes the order of opaque draws invisible, and the sort is stable, so frames are repeatable. The cache
of the current state is reset at each scene start and after any pass that binds by itself.

## Proof
`tests/render/trace.cpp` records the GXM calls and checks the program and uniforms of each draw, and the order of the passes.
It was not run for this entry.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Any | not measured | not measured |

## Limits and reuse
Generic. On this GPU, sorting opaque draws from front to back has no use: hidden surfaces are removed by the hardware
([entry](perf-opaque-hidden-surface.md)).
