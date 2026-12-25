---
title: The feet of Faith stand on a slope after a crouch
kind: rule
scope: engine
status: host-proven
commits: [c8c96c30]
files: [src/core/foot_placement.h, src/core/foot_placement.cpp, src/core/pose_plan.h, src/core/pose_plan.cpp, src/core/animtree.cpp, src/core/natives_anim.cpp, tools/pc_function_bench/cases_anim.py, tools/pc_function_bench/host_anim.cpp]
games: [Mirror's Edge]
---
## Problem
For about 0.4 s after she crouches from a walk or stands up again, on a slope or on a step, a foot floated or sank where the
PC puts it on the floor.

## Cause
`TdSkelControlFootPlacement` (PC 0x01223770) had no control here. The scripts switch it on for a timer of 0.2 s, and it takes
0.2 s to go.

Read in the executable:

1. A ray goes from the hip through the foot, and `FootOffset + MaxDownAdjustment + 10` units further. Its end also leans 10 units
   along the axis of the foot, in X and Y only. It asks what blocks a move, with flags 0x2086 and no thickness (0x012c6a90).
2. The foot goes along that line until its sole is on the ground, from `MaxUpAdjustment` up to `MaxDownAdjustment` down.
   A ground steeper than 60 degrees does not count.
3. On a level floor (`Pawn.Floor.Z` is 1) and with no step under her (`SmoothOffset` is 0) the leg keeps its clip.
4. The hip and the knee turn as those of an arm that is pulled ([the hands](rule-hand-controls.md), 0x00d15120).
5. A control may also turn the foot to the slope, up to `MaxFootOrientAdjust` degrees. Those of Faith do not.

`OnSkelControlActive` (0x012209a0) makes the next tick start from where the clip has the foot. It is registered.

## Change
`foot_placement.h` has the rules without the world. `place_feet` in `animtree.cpp` runs once for a plan of a pose, only while
the strength of a control is above 0: it evaluates the bones from the root to the foot, sends the ray, and puts the result in
the plan as a `LimbPull` along Y. Whoever asks for a bone later gets the leg that stands.

`feet_off.flag` on the console and `ME_FEET_OFF` on the host keep the clip, as before.

## Why it is safe
Only bones change, and no rule of the game reads the feet of Faith while the control is on. The rest of the time the cost is
one comparison for each of the four controls.

## Proof
PROOF_HERE

## Limits and reuse
- When the ray meets nothing, the PC reads a normal that nobody has written: what happens then depends on what was in memory.
  Here the leg stretches by `MaxDownAdjustment`, 4 or 5 units. This is a choice.
- The controls of `AT_Cop` have the turn of the foot. No script switches them on.
- A tree with bones along another axis than Y is left alone, with a note in the log.
