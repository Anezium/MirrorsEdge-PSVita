---
title: A BSP surface has one texture coordinate
kind: rule
scope: engine
status: host-proven
commits: [d4f8b028]
files: [tools/me_diffuse_material.h, tools/me_sp01_cook.cpp, tools/me_spread_layer.h, tests/unit/test_me_material_graph.cpp]
games: [Mirror's Edge]
---
## Problem
The blue wall of the mall had no ribs. Its material reads a picture on UV1, and it lies on a BSP surface.

## Cause
A BSP vertex in the package has two pairs: the world projection and the place in the light map. The cook took the second pair for
UV1. The pattern was stretched once over the light rectangle of each face, or averaged when another layer read UV0.

The PC has one texture coordinate there (READ in MirrorsEdge.exe):
- The vertex has 0x24 bytes (filled by 0x00be0220): +0x14 the texture coordinate, the projection x 0.0078125 (0x00be043f to
  0x00be04f2), +0x1c the light map coordinate (0x00be04f7).
- The vertex factory of a model is set up in 0x00be1cd0 with ONE texture coordinate (0x00be1dfe). The light map coordinate has its
  own place (0x00be1e02) and goes to its own input (0x00f8038b).
- FLocalVertexFactory gives the last coordinate to each higher channel (0x00f80311 to 0x00f80389).

So UV1, UV2 and UV3 of a BSP surface are all UV0.

## Change
- `graph::coordinate_count(mesh)` is 1 without a mesh, and `graph::coordinates(info, mesh)` gives channel 0 at the rate that the
  material asks for.
- `bake` puts all layers of a surface with one coordinate on it. Two layers no longer mix two charts, so none is averaged for it.
- The light still reads the second pair.
- `me_bsp_chart.h` is gone. It baked the harbour front of chapter 7 in the light chart to keep "both coordinates". There is only one.

## Why it is safe
A mesh keeps its own count. Only surfaces without a mesh change, and only where a material asks for a channel above 0.
Each triangle still moves by whole repeats alone ([the phase of a BSP texture](rule-bsp-texture-phase.md)), now for these layers too.

## Proof
Unit case `me_material_graph_bsp_has_one_texture_coordinate`: one layer on UV1, two layers on UV0 and UV1, and a sum of both. All six
checks were red before.

MEASURED on 28 December 2026: three scenes cooked by the old and the new program, with the same options.

| Scene | BSP surfaces | with another coordinate | with another picture | Meshes or lights changed | Materials | Pictures |
|---|---:|---:|---:|---:|---:|---:|
| SP01b E7, plaza and mall | 1,228 | 279 | 15 | 0 | 962 to 748 | 8.15 to 8.15 MB |
| SP05 E4, mall | 2,133 | 274 | 31 | 0 | 607 to 486 | 7.19 to 7.19 MB |
| SP07 E3, harbour | 1,904 | 176 | 124 | 0 | 684 to 686 | 6.07 to 5.74 MB |

There are fewer materials because a mixed graph had one for each face. The batches of the plaza go from 1,459 to 1,268, those of the
mall from 1,063 to 964.

Beside the PC (`me_image_check` with the haze and the colour curve): the blue wall of `mall3_90` goes from .185 to .159 and the sign on
it from .216 to .181. No surface of 148 gets worse by more than .005. The ribs of the wall are there now, but it stays too dark. The
cause of that is not known.

Two cases changed because the game was right (addresses above): `me_material_graph_second_uv_is_averaged_without_a_chart` has a mesh
now, and `me_material_graph_default_and_floor_patterns` expects channel 0. Two cases of the light chart of the harbour are gone with
the chart, and `me_material_graph_harbour_front_has_its_tiles_on_the_world` took their place.

## Limits and reuse
- The harbour front has a stain at .018 on the same coordinate. One picture cannot hold it beside the tiles, so it becomes its mean
  (`averaged-slow-layer`): .034 of a mean colour of .83 on average, .19 at most. The light chart had kept the stain and lost the tiles.
- Not read: the coordinates of a decal on a BSP surface.
- `me_cook_scene` (the tutorial) already gave UV0 to a BSP surface.
- Not seen on a console yet.
