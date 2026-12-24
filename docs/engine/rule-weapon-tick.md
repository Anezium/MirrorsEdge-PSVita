---
title: Hits on fixed objects take effect later, and a guard's gun turns red before a disarm
kind: rule
scope: game
status: host-proven
commits: [c63f8315, 203637a4]
files: [src/core/me_weapon_tick.cpp, src/core/me_weapon_tick.h, src/core/world.cpp, src/core/world.h, src/core/me_sp01.cpp, src/core/me_native_gaps.cpp, CMakeLists.txt]
games: [Mirror's Edge]
---
## Problem
A bullet on a wall left no dust and no sound. The gun of a policeman did not turn red during his blow.

## Cause
A weapon has its own tick on the PC, `0x0120c990`, and ours had none. The script of a hit on a fixed object puts it in
`PendingImpacts` with a delay of its distance / 20000 s, and nothing took it out again. `TdWeapon.LOINotify` was empty.

## Change
- `me_tick_weapon`: the hits whose time is over call the script event `PlayImpactEffects` in the order of the list. The
  red fades with 1 - (time gone / whole time)^3, then `LOINotify(false)` ends it.
- `me_weapon_loi_notify` (`0x0120c630`): asks the script for the material instances when there are none, and gives them
  the parameter `LOI_Strength`.

## Why it is safe
The tick changes nothing for a weapon without a waiting hit and without red.

## Proof
Function bench, cases `weapon_tick` and `weapon_red` (`tools/pc_function_bench`): the same bits as the PC functions on 4,000
inputs each. They compare the times, the list, the order of the events and the value given to the material.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| Cost per weapon and tick | not measured | not measured |

## Limits and reuse
- The red does not show yet, for two reasons. `GetNumElements` says 0 here, so the script makes no material instance to
  give `LOI_Strength` to (on the PC it is the number of materials of the mesh, `0x00d196f0`). And only the materials of a
  level draw that parameter. The weapon keeps the value in `LOILastUpdateEffectAmount`: a renderer can read it there and
  needs no instance.
- The mark on the wall is not drawn: `DecalManager.AreDynamicDecalsEnabled` says no here.
- No game was played with this change. It lets more sounds and effects start in a fight.
