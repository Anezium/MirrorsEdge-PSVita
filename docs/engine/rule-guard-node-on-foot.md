---
title: The node of a place is one from which a policeman can walk
kind: rule
scope: game
status: host-proven
commits: [3a1b21fd]
files: [src/core/me_navigation.cpp, src/core/me_navigation.h, src/core/me_path.cpp]
games: [Mirror's Edge]
---
## Problem
A path search begins and ends at the node near a place. The engine took the nearest node in sight, also over a hole, on another floor or
behind a step too high. The policeman then ran to an edge or against a wall.

## Cause
0x00fb2340 asks more, for each of the 32 nearest nodes whose box comes within 1200:
- a ray from centre to centre, else between the two tops. For a goal the top is that of the goal, and a place has none; the engine took
  the height of the policeman;
- then a walk: `actorReachable` (0x01237d70) or `pointReachable` (0x012355e0), from the place of the node;
- a pawn that no node reaches gets the nearest node in sight. A place without actor gets none;
- no usable node within 1200: it gives up. Else it tries the links near the place: the point on the link, then the ends beyond 1200.

The walk itself (0x00f38370, 0x00f33350) was another one: the PC walks crouched when he can crouch, else with the size of his class, takes
102 strides at most, and after a fall tries again with strides of one step height. A node also counts as reached one step higher or lower
(0x00eae760).

## Change
`ReachWalk` is that walk, `walks_to` and `goal_on_anchor` the two halves of `actorReachable`, `Around::within` the query by distance in the
octree. `me_nearby_node` has the four steps of the PC in the same order. It takes the goal of the search.

One difference stays: for a point on a link the PC makes a temporary node that leads to both ends. The engine gives the nearer end.

## Why it is safe
Someone who stands on a node or on a link, the most common case, gets it before any walk.

## Proof
PC function bench, 3000 to 4000 inputs each, on a ground of eight strips with steps, holes and slopes, none differs now. Before, on 2000 inputs in the
range of the game: `start_node` 601, `goal_node_place` 698, `goal_node_pawn` 344, `walk` 1260 (113 with another answer),
`point_reachable` 75, `reached_node` 34. The octree is the code of the PC, with one cell.

## Limits and reuse
Cost: a search away from nodes and links does about one walk, 20 sweeps, with four nodes around (measured on the bench). A pawn that nobody
can reach costs one walk for each node in sight, 32 at most. The timer `walk` shows it. Not measured on the console, no whole game was played.
Flying and swimming policemen are not covered.
