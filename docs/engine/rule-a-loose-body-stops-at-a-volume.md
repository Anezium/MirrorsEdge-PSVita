---
title: A loose body stops at a volume by the rules of bodies, not of lines
kind: rule
scope: engine
status: host-proven
commits: [PENDING]
files: [src/core/collision.cpp, src/core/collision.h, src/core/me_trace.h, src/core/me_rigid_body.cpp, src/core/me_rigid_body.h, tests/unit/test_me_loose_bodies.cpp]
games: [Mirror's Edge]
---
## Problem
A dropped weapon, a grenade or a box went through an invisible wall that stops it on the PC.

## Cause
The bodies here ask the level with thin rays, and a ray passes a volume whose `BlockZeroExtent` is off. The PC asks no such thing: it gives
the volume a body of the physics library.

## Change
READ in the PC executable 58de3df2:
- 0x00d4dd80 gives a `BlockingVolume` a body when its component has `BlockRigidBody`. `BlockZeroExtent` plays no part.
- 0x00f8c6b0 gives a shape its channel (`RBChannel`) and its mask (`RBCollideWithChannels`). The scene compares the two crosswise
  (0x00ac525d: OR, OR, SWAP_AND): two bodies meet when one of them takes the other. The volumes and the still meshes of the levels
  have an empty mask, so it is the loose thing that decides. A first version asked both sides, and then no volume of the game stopped anything.

A ray can now name the body that asks, `LineTraceQuery::body`. A volume then answers by these two rules. Everything else in the level answers
as before. The rays of a loose prop, a grenade and a dropped weapon go through `me_trace::body_ray`, which names it.

A body whose middle is already inside the volume falls as if the volume were not there: the ray is asked again without the rule. The library
would push it out, nothing here does.

## Why it is safe
- Only the rays of loose bodies name a body. The rays of shots, of the player, of the cameras and of the policemen take the path as before.
- A body asleep sends no ray.

## Proof
MEASURED on the host. `me_loose_prop_stops_at_a_volume` throws a prop of `Subway_Ren` at 1,500 units a second at a volume of that level that lets
lines through:

NUMBERS

## Gain
RESULT

## Limits and reuse
- How many volumes this concerns, COMPUTED from five levels. "Near" is a loose thing of the level within 500 units, or a place where a policeman starts:

| Level | Volumes that stop bodies | Of these, lines pass | With a loose thing near |
| --- | --- | --- | --- |
| `Edge_Pt2_Spt` | 32 | 2 | 0 |
| `Escape_Off` | 5 | 3 | 0 |
| `Subway_Ren` | 5 | 2 | 1: six `KActor` 380 to 398 units away |
| `Subway_Tunnel_Spt` | 2 | 1 | 1: the start of a policeman 457 units away |
| `Cranes_Plaza_Spt` | 23 | 2 | 0 |

- A weapon dropped at such a wall was not recorded on the PC.
- A fallen policeman uses [other sweeps](rule-fallen-body-meets-walls.md), which do not name a body.
