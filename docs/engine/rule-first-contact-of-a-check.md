---
title: The first contact: BSP first, then times that are already pulled back
kind: rule
scope: engine
status: host-proven
commits: [87d74fd8, 30e8041b, b6c14b16, 3ae871bd]
files: [src/core/component_time.cpp, src/core/component_time.h, src/core/level_collision.cpp, src/core/octree_order.cpp, src/core/octree_order.h, src/core/me_trace.h, tests/unit/test_octree_order.cpp, tests/unit/test_level_collision.cpp]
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
- It had the off switch `ME_FIRST_CONTACT_SLOW`, which is gone: [a level needs its solids](rule-level-needs-its-solids.md).

## Why it is safe
Only checks that take the times of the PC (`past_end`) use it. The others keep the nearest contact.

## Proof
MEASURED, function bench with the PC's own octree, 700 boxes in each of Escape_Off and Escape_R1, another first contact:

| Question | With the switch, Off / R1 | Now, Off / R1 |
|---|---|---|
| a move | 24 / 37 | 12 / 43, all of them things at an equal time |
| a trace, nearest | not measured alone | 10 / 36, all of them things at an equal time |
| a trace, any (0x200) | 59 / 69 | 0 / 0 |

### Cost
Two questions instead of one. Host instructions of collision per tick, seed 1 from the start of Flight to the Plaza (MEASURED):

| Part of the way | Old contacts | Those of the PC, first form | Now |
|---|---|---|---|
| all | 414 k | 579 k | 424 k |
| Office | 59 k | 130 k | 74 k |
| Office_AfterCS | 1,069 k | 1,345 k | 893 k |
| Avenue | 786 k | 1,143 k | 919 k |
| Plaza | 492 k | 652 k | 519 k |

- The part for the BSP asks only the levels whose tree lies near. A check that takes the first found uses the window of near things
  too. The face of a BSP node comes from a list. Off switch for the first two: `ME_CHECK_PARTS_SLOW=1`, `check_parts_slow.flag`.
- 57,105 boxes met the test of a hull in 18,540 ticks, 3 a tick, and 9,967 that of a box element. The hulls are not the cost.
- The old column is another run (18,720 ticks), so she and the policemen do not stand at the same places.
- COMPUTED at 6.7 ms for a million: .07 ms a frame for all, .9 ms on the Avenue, 1.2 ms less in Office_AfterCS. Not measured on
  the console.

## Limits and reuse
- Equal times: of several things at the same time the PC takes the one that its octree gave last, after a sort that is not stable.
  We take ours. The place is the same, the normal or the name of the thing can differ.
- ACCEPTED, with this count: two recordings of a person on the PC (Flight, 25,600 ticks) give 44,414 different moves of her box: the
  move she made, the one the stick asked for, the look for the floor. 10,548 of them meet something. In 774 several things come at
  one time, and in 547 we name another one. The normal is another in 4. Two of those are one place of Escape_R1 (11106, 29208, 2811), where
  a floor and a steep side come together: the look for a floor takes walkable faces only, so she keeps the floor. The other two
  move her by less than .1 unit. The name can still change the sound of a step.
- ACCEPTED (pilot, 24 Dec 2026): any contact (0x200) differs in 1 of 3,000 rows.
