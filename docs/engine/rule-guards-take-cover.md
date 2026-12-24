---
title: The policemen take cover
kind: rule
scope: game
status: host-proven
commits: [86cb8dbc, f53eec71]
files: [src/core/me_cover.cpp, src/core/me_navigation.cpp, src/core/me_ai.cpp]
games: [Mirror's Edge]
---
## Problem
On PC a policeman goes to cover when Faith holds a weapon, or when he is under fire, and she is far enough. Ours never
did: he stayed in the open.

## Cause
`TdCover.FindClosestUsableCover` was a stub that always answered "no place", on purpose: the state `Cover` of
`TdAIController` calls 14 other natives that ours did not have, and with one missing he would enter the state and never
leave it. The list where the search starts, `WorldInfo.CoverList`, was also never built.

## Change
The 15 natives are in `me_cover.cpp` and are registered together; a missing script declaration stops the start.

| Native | PC |
|---|---|
| TdCover.FindClosestUsableCover | 0x012d9440 |
| TdCover.GetCoverQuality | 0x012d9090 |
| TdCover.IsCoverValid | 0x012d8cc0 |
| TdCover.IsWithinRestraints | 0x012d8520 |
| TdCover.GetMinimumEnemyCoverDistance | 0x012d8a30 |
| TdCover.HasValidCoverDirection | 0x012d8610 |
| TdCover.SelectCoverDirectionInternal | 0x012d8a90 |
| TdCover.ShouldIgnore | 0x012d8c30 |
| TdCover.AttemptReclaimCover | 0x012d82f0 |
| CoverLink.GetSlotLocation, GetSlotRotation, GetSlotFireLocation | 0x00ead020, 0x00eb09f0, 0x00ead1a0 |
| TdAIController.SetCoverAction, and its poll | 0x011e7ca0, 0x011e7cc0 |
| TdAIController.HaveAValidCoverPath | 0x011e9d50 |
| TdAIController.WeAreSuppressed | 0x011e7f90 |

- The search goes through every slot of every link. The best quality wins, then the nearest. It leaves out the place he
  has, and the one he left less than 10 s ago.
- A place is good (quality 3) when it is on his way: less than 15 % of detour, nearer than the enemy, no more than 150
  higher or lower. It must face the enemy within 0.85, be 500 away from her at least (or 1.5 s of her run), and have no
  colleague within 50.
- `HasValidCoverDirection` turns one rotator in place. For a slot with both sides, the second test looks along the slot
  itself and not to its right. This is what the PC does, and it is kept.
- `World.CoverList`: a level that arrives puts its chain in front, a level that leaves takes it out (0x00b82c80,
  0x00b82d20). The chain of a level comes cooked in `NextCoverLink`.
- `me_inside_path_limits` (0x0122ec40) now takes its distances in double, as the x87 code does.

This changes the game.

## Why it is safe
All or none: no policeman can enter the state while one of its natives is missing. `SetCoverAction` waits for the script
event `PerformCoverAction`; without a controller, or after a script error, the wait ends, so he cannot stay in it.

## Proof
2026-12-24.
- The PC functions run alone beside ours (`tools/pc_function_bench` of `me/guard-cover-bench`, cases `cover_*`): 17
  functions, all the same to the last bit, on 4,000 to 12,000 inputs each. For the whole search: the 63 links and 76 slots
  of `Escape_Plaza_Spt`, a policeman at one of his 9 factories or near a place, Faith on a grid, 4,000 searches: same
  link and same slot each time. One wrong bit in our answer makes a case red.
- These results need the sine table of `me/sine-table` (b0ed2c97), which is not in this branch. Without it
  `GetSlotLocation`, `GetSlotRotation` and `HasValidCoverDirection` differ in the last place on some inputs.
@TEST@

## Gain
A behaviour, not a speed. @COST@

## Limits and reuse
- Not measured on the console, not played yet.
- `IsValidClaim` has neither the test of the team nor the one of overlapping slots: its only caller skips both.
- Not compared: path limits with a brush, and a slot without marker outside of the bench. All slots of the Plaza have one.
- Two places where the PC reads a null pointer (an anchor but no marker, no enemy) answer "no" in ours.
- The Plaza is the only level of the first two chapters with cover links. Other chapters may have cover groups: the natives
  Contains, Enable, Disable and Toggle of `CoverGroup` are still missing.
