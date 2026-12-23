---
title: Pose only the bones between the root and the one asked for
kind: perf
scope: engine-in-game-file
status: vita-measured
commits: [622bc9dc, 6c3cdae9, a5736ed8]
files: [src/core/animtree.cpp, src/core/animtree.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem

`turn_bot_aim` asks each tick where the weapon of a policeman is. The pose of a policeman waits until somebody reads it, so this one question built all of its 87 bones. It was most of the +2.6 % of the Plaza in round 2 (host).

## Cause

A place in the space of the component needs only the bones between the root and the weapon, about ten.

## Change

With `pose_chain.flag` (`ME_POSE_CHAIN` on the host), a question about one bone of a waiting pose evaluates that chain alone, through the same nodes and with the same operations. The pose goes on waiting.

Nodes can move on between that question and a later reader of the whole pose, such as a footstep. The first question of a tick therefore keeps the inputs of the nodes it visited, and the whole pose is built from these. A level that leaves builds the waiting poses first, because the kept inputs may name its clips.

## Why it is safe

Each bone of the blend depends on its own tracks and weights only. Cases that are not a plain tree use the whole pose as before: a swing, a Matinee pose, a trace observer.

## Proof

`ME_CHECK_POSE_CHAIN=1` compares every bone with the whole pose of the same moment, byte by byte, and every later pose of the tick with the first one. Flight, Start to Plaza:

| Seed | Questions | Bones | Different | Later poses | Different |
| --- | --- | --- | --- | --- | --- |
| 1 | 21,166 | 211,625 | 0 | 990 | 0 |
| 2 | 21,781 | 217,775 | 0 | 1,124 | 0 |
| 3 | 20,662 | 206,585 | 0 | 1,029 | 0 |

The later poses found two faults in the first versions: the inputs were not kept, then they were forgotten when a level left. With the switch the actor hashes of seeds 1 to 3 equal those of 974c8d35. The policemen tests pass with and without it.

## Gain

| Scene | Host | Vita |
| --- | --- | --- |
| Office fight | not measured | none: tick 36.2 and 36.9 ms with, 36.7 and 37.6 without |

Four runs of the same 2,700 ticks over fdc0ed10f53d085d, 23 December 2026. Tick for tick, the two runs with the switch differ from the first plain run by -0.56 and +0.13 ms, the second plain run by +0.24 ms. The animation phase takes 0.1 to 0.2 ms more. The switch stays off.

A policeman that is drawn needs his whole pose in the same frame anyway.

## Limits and reuse

Only the policemen of Mirror's Edge defer their pose. Another game gains nothing until its pawns do.
