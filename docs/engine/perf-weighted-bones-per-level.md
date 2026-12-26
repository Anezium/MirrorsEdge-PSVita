---
title: Evaluate and skin the bones used by each mesh level
kind: perf
scope: engine
status: host-proven
commits: [680684b8a]
files: [src/core/drawn_poses.cpp, src/core/drawn_poses.h, src/vita/alice_file.cpp, src/vita/alice_file.h, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/skin_kernel.cpp, src/vita/skin_kernel.h, tests/unit/test_skin_neon.cpp]
games: [Mirror's Edge]
---
## Problem
A distant guard still paid for a full palette after the renderer chose a lighter mesh.

## Cause
The [PC mesh level rules](perf-pc-mesh-levels.md) change the triangles and weights while the underlying
pose stays the same. A reduced mesh can leave most of the skeleton unweighted.

## Change
At load time collect the root and every bone with a nonzero vertex weight for each VSK level.
Evaluate the required parent chains for deferred poses and build just the required palette entries.
Keep the original bone indices so the vertex stream and cooked files stay unchanged.

## Why it is safe
The root supplies the common scale. Parent transforms precede their children. When a reused pose
changes level, finish the captured plan before building the new palette. A departing asset also
settles its readers before the animation data goes away.

## Proof
`me_skin_used_bones_exact_sparse_palette` compares the output vertex bytes against full skinning.
It covers two weighted bones, a zero-weight index of 255 and a separate root.

## Gain
Host counted 3 matrix evaluations for the 108-bone test mesh, with identical output bytes.
No separate skin time was measured. Vita timing is pending.

## Limits and reuse
The count is specific to the test mesh. A full pose can still be needed for gameplay, physics or a
level transition. An empty list uses the full palette.
