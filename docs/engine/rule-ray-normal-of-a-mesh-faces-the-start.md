---
title: The normal a ray gets from a mesh or its hull faces the start of the ray
kind: rule
scope: engine
status: host-proven
commits: [8477d6e7]
files: [src/core/actor_collision.cpp]
games: [Mirror's Edge]
---
## Problem
A script that traced a static mesh got a normal that pointed on along the ray. Her barge pulled the loose door of the office towards her
instead of pushing it away.

## Cause
MEASURED in ours, 400 rays around her in the office, each with and without the complex flag: every normal of a mesh (213 of 213) and of a convex
hull (66 of 66) pointed away from her. Those of the level geometry (360) and of boxes (139) were right. The triangles of a mesh and of its hull
are stored with their corners in the order opposite to that of the PC.

## Change
`adjust_retail_trace_hit` turns the normal of a hit on a mesh, a hull, a box or a sphere when it points along the ray.

## Why it is safe
- A normal that already faces the start is not touched. The time and the place of the hit stay the same.
- The script `Trace` (native 277), the rays of the particles and the floor of the slide pass here. The sweeps of the walk do not.

## Proof
- The impulse of her barge on `Escape_Off.KActor_4` is `-HitNormal * 1000`. Old: towards her. New: (957, -290, 0), away from her. MEASURED on the
  PC: the door goes that way, first speed (182, -25, 16).
- `me_flight_a_barge_moves_the_loose_door_of_the_office`.
- 178 cases near it (rays, blows, weapons, doors, slides, walks), old against new, with the door too: the same results. 165 pass, 11 are skipped,
  2 are red in both (`me_walking_sp00_a_door_that_opens_pushes_her`, `me_walking_sp00_plank_edge_and_railings`).

## Limits and reuse
- A ray that starts inside a mesh, or hits the back of a one-sided sheet, also gets a normal towards its start. Whether the PC does the same
  there was not read.
- What follows the normal changes with it: the side of a decal, the way sparks fly, the push of a blow. None of these was compared on a picture.
