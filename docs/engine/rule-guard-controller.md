---
title: The controller of a policeman stops with him, cuts his corners and remembers his route as on the PC
kind: rule
scope: game
status: host-proven
commits: [35e4e6c2, fb1cb805, dd2f6ead, 405f2b06, ab4c59ab]
files: [src/core/me_path.cpp, src/core/me_ai.cpp, src/core/me_cover.cpp, src/core/me_sp01.cpp, src/core/world.cpp, src/core/me_helicopter_route.cpp, src/core/natives_engine.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The functions of `TdAIController` and `TdAIAnimationController` that the PC calls in chapters 0 and 1 had no comparison with
the PC. Read whole and run beside ours, six of them differed.

## Cause
They were written from the scripts and from what was seen, not from the whole functions of the PC.

## Change
| PC | What differed | Now |
|---|---|---|
| TdAIController.Tick 0x011e7b30 | The controller of a dead policeman still ran its state, its timers and its script tick | Without a living pawn it does nothing (`me_bot_ticks`) |
| GetDestination 0x00eae440 with ShouldOffsetCorners 0x011e9f40 | A policeman who patrols at a walk went to the middle of each node | He goes to the side of the node where the next link leaves, by the free width of the link. Not when he runs, nor before a special move. The helicopter had this rule already: both share it |
| SetRouteCache 0x011ef6a0 with 0x011ef480 | A jump ahead was refused during a melee move; a node that asks for a new path after its move did not order it; the radius of a missing link was not cleared | One function, `set_route`, in the order of the PC |
| IsBusyCrouching 0x0120d170 | A pawn without any mesh was not taken for a first person one | Same test. The game has no such pawn |
| execMoveToward 0x00fa7b00 with IsOnPath 0x00fa0c30 and 0x00fa6560 | The link of a leg counted as soon as it existed. With the rule of the corners above, a policeman off his link aimed at its side | The link counts only while he is on it or his anchor holds; the place comes first from the links of the leg before (`take_leg`). The next link is searched in the whole route |
| setMoveTimer 0x00f2ee30 and 0x01232e50 | The time that a move may take was measured to the side of the node, and the order of the products differed | To the goal itself, in the order of the PC |
| CheckRemainingPathLength 0x011e9710 | Absent: the script of the runner policeman (`TdAI_Pursuit.ReportNearMiss`) asks it | Native. `EnoughSpaceForStartMove` uses the same code, now in double as the x87 code |
| CoverGroup and TdCoverGroup: EnableGroup, DisableGroup, ToggleGroup, Contains (0x0122db30, 0x0122dbe0, 0x0122dc90, 0x0122e400) | Absent. Five groups in the game: one in SP03, two in SP04, two in SP05 | Natives |
| TdMove_BotStop.PrePerformPhysics 0x011fdfd0 | Before the clip of his stop, a policeman went on along the way his body faces | He goes on along the way he moves (`VelocityDir`, 0x4cc) |

`me_hears_noise` holds the rule of 0x011e86c0 and 0x00fa67e0 out of `MakeNoise`, so that the bench can run it; its products
are in the order of the PC. This changes the game.

## Why it is safe
A dead policeman's body still ticks: only his controller stops, and every class of `TdAIController` has this same tick on
the PC. The other changes only act where the PC acts.

## Proof
`tools/pc_function_bench`, `controller_cases.py`: each function and ours get the same bits, 1,500 to 23,000 inputs per
function, every answer the same. One field aside: in 3 of 1,500 searches of an anchor (0x011e7f00) ours also notes
`LastAnchoredPawnTime` on a node; nothing in ours reads it.

Against recordings of the PC game:
- First policeman of the Plaza, ten recordings of ten seeds: he passes (5601.63, 63364.90) and stops at (5884.91, 63360.66).
  Ours passes the same place and stops at (5884.90, 63360.67). `me_flight_plaza_policemen_start_and_stop_as_on_the_pc` had
  its stop from another game, 1.1 units aside: it now has the one of the ten recordings.
- Third policeman of the lift: he leaves for the middle of the node, not for its side
  (`me_flight_lift_policemen_run_to_the_door_the_player_came_by`). In the same test the second one is 20 units further back
  than before: its limit went from 400 to 450 units after 7 s, for him only.

## Limits and reuse
Not played yet. The clear ways and the links under his feet are answered in the case of the route. No script sets
`bUsingPathLanes`, so the lanes of GetDestination are not written.
A link with `bCheckForObstructions` asks 0x00fa1fd0 on the PC: not written, and not counted in the maps.
The third policeman of the lift starts to run about 1.5 s after he appears; on the PC he walks until 3.4 s. Not explained.
