---
title: The first contact: BSP first, then times that are already pulled back
kind: rule
scope: engine
status: host-proven
commits: [87d74fd8, 30e8041b, b6c14b16]
files: [src/core/component_time.cpp, src/core/component_time.h, src/core/level_collision.cpp, src/core/octree_order.cpp, src/core/octree_order.h, src/core/me_trace.h, tests/unit/test_octree_order.cpp]
games: [Mirror's Edge]
---
## Problem
Each thing alone gave the right contact, and the check of the world still chose another one.

## Cause
`UWorld::MultiLineCheck` (0x00c10f70) asks the BSP first and shortens the line to that contact and five units more. Only then come
the other things. Each of them reports a time that it has pulled back from its surface, by an amount of its own kind. The world
compares those times, not the raw ones. With the flag 0x200 it stops at the first thing that its octree visits, which is not the
nearest one. A BSP contact then returns at once.

## Change
- `LevelCollisionWorld::first_contact` does it in that order, `ComponentTimes` holds the pull-back of each kind.
- `first_in_octree` finds which of the things met comes first in the octree. We keep no octree: its shape follows from how many
  things lie in each cell.
- Off switch: `ME_FIRST_CONTACT_SLOW=1`, `first_contact_slow.flag`.

## Why it is safe
Only checks that take the times of the PC (`past_end`) use it. The others keep the nearest contact.

## Proof
MEASURED, function bench with the PC's own octree, 700 boxes in each of Escape_Off and Escape_R1, another first contact:

| Question | With the switch, Off / R1 | Now, Off / R1 |
|---|---|---|
| a move | 24 / 37 | 12 / 43, all of them things at an equal time |
| a trace, nearest | not measured alone | 10 / 36, all of them things at an equal time |
| a trace, any (0x200) | 59 / 69 | 0 / 0 |

## Limits and reuse
- Equal times: of several things at the same time the PC takes the one that its octree gave last, after a sort that is not stable.
  We take ours. The place is the same, the normal or the name of the thing can differ.
- ACCEPTED (pilot, 24 Dec 2026): any contact (0x200) differs in 1 of 3,000 rows.
