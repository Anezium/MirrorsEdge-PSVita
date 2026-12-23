---
title: Pose only the bones between the root and the one asked for
kind: perf
scope: engine-in-game-file
status: vita-measured
commits: [622bc9dc, 6c3cdae9, a5736ed8, 1dcd9055]
files: [src/core/animtree.cpp, src/core/animtree.h, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem

`turn_bot_aim` asks each tick where the weapon of a policeman is. The pose of a policeman waits until somebody reads it, so this one question built all of its 87 bones. It was most of the +2.6 % of the Plaza in round 2 (host).

## Cause

A place in the space of the component needs only the bones between the root and the weapon, about ten.

## Change

A question about one bone of a waiting pose evaluates that chain alone, through the same nodes and with the same operations. The pose goes on waiting. `pose_chain_slow.flag` (`ME_POSE_CHAIN_SLOW` on the host) builds the whole pose as before.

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
| Office fight, all 2,700 ticks | not measured | mean tick 37.4 to 36.5 ms |
| the 653 ticks with policemen drawn | not measured | mean tick 41.5 to 39.8 ms |

Eight runs of the same ticks over fdc0ed10f53d085d, 23 December 2026: four with the switch, four without, in two builds of one program. Each mean of the four with it is below each of the four without, except one pair over all the ticks (36.86 against 36.75). Frame by frame the pilot thread found -1.7 ms at the median and nothing at p90. The work outside the named phases falls from 6.0 to 4.1 ms, animation and collision each take 0.2 ms more.

A median over the whole window of two runs had first read as no gain: compare all the runs, and the ticks of the fight apart.

## Limits and reuse

Only the policemen of Mirror's Edge defer their pose. Another game gains nothing until its pawns do.
