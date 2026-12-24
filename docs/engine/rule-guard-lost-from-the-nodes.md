---
title: A guard who is far from every node goes back to the nearest one
kind: rule
scope: game
status: host-proven
commits: [26e39f5d, 4f3baf51, 4bac07c2]
files: [src/core/me_navigation.cpp, src/core/me_navigation.h, src/core/me_sp01.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
A guard who stood more than 1,200 units from the nodes of the level, after a fall or a push, stayed there for good.

## Cause
`UpdateAnchor` searched around him and stopped. On the PC it then runs the script `NoReachableAnchor`. The script asks
`GetNearestAnchor`, which was missing here and answered "none".

## Change
- `UpdateAnchor` as `0x011e7ec0`: the event, only when he has no node and `MovementState` is 1 (on the ground).
- `GetNearestAnchor` as `0x011eac10`: the nearest usable node of the list, in the network of his last node.
- `TdAI_Riot.IsWide` as `0x011eaf30`. The leader of a wide wall of shields searches with the radius of the wall
  (`0x011e8040`). `TdAI_Tutorial.SetBestAnchor` does nothing, as on the PC.

## Why it is safe
The script itself refuses to move him while he or the node is in front of the player.

## Proof
- Function bench, 4,000 inputs each, the same as the PC: `nearest_anchor` 24 branches of 26 (the two others need a
  vehicle), `update_anchor` 6 of 6, `wall_is_wide` 4 of 4. All three differed or were missing before.
- `me_sp01_bot_lost_far_from_the_nodes_comes_back`: he returns when nobody looks, stays when the player faces him or
  when he is not on the ground.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| Cost for a lost guard | not measured | not measured |

## Limits and reuse
- The radius of the wall of shields (`0x011e8040`) is read, not compared on the bench.
- The search of a lost guard visits the whole list of nodes, once per tick while he has none, as on the PC.
