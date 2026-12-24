---
title: Faith's arms follow her view, and her clips move her view
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [1caa0f68, d94828f9, 228dab40]
files: [src/core/animtree.cpp, src/core/pose_plan.cpp, src/core/pose_plan.h, src/core/me_parkour.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_me_slide_pose.cpp]
games: [Mirror's Edge]
---
## Problem
- When she looked up or down with a weapon or in a run, her arms stayed level. With the machine gun they were 34 degrees off
  the PC at 34 degrees of view, in a run 70 degrees off at 70.
- Her view never moved with her body: no kick at a shot, no swing at a caught ledge, no roll when she stood up.

## Cause
1. The two controls `SpineXLeft` and `SpineXRight` (`TdSkelControlAim1p`, 0x01222D50 and 0x012220C0) had no code.
2. `ATdPawn::PlayCustomAnim` (0x012BAA50) sets `bDeltaCameraAnimation` on the clip that starts in `CustomCameraNode` or
   `CustomWeaponNode1p`. We did not. The two places that read the flag were there and never ran: the clip copies the bone of
   the eye onto the bone of the camera (0x01212590), and the view adds the turn between both (0x012B5690).

## Change
1. The mode of `ATdPawn::GetAimMode` (0x012BA920) says which arms follow: both in a run or with a heavy weapon, the right one
   alone with a pistol, none in a move that keeps its own arms. The strength changes over 0.5 s, 0.1 s in moves 17 and 63.
   The control turns the arm by the view and moves it by the reach of the neck.
2. `play_custom_anim` sets the flag after a clip has started in one of these two slots. The scripts and the two readers do
   the rest.

## Why it is safe
- The arms do not move the game: with and without them the hash of every tick is the same on the whole Flight (3 seeds) and on
  the route with deaths.
- **The camera moves the game, as on the PC.** A shot starts at the view and goes along it (`GetBaseAimRotation` asks
  `GetPlayerViewPoint`), so a second shot during the kick leaves up to 8 degrees aside. The scripts are the same ones on both
  sides; only the turn was zero.

## Proof
WORK IN PROGRESS, paused on 24 Dec 2026: the table is not written yet and the whole case set has not run.
- Roll and pitch per tick against the PC recordings: standing up over 18 ticks has no gap (it was the full 1.39 degrees), and
  every pistol shot is equal to 0.01 degrees.
- `me_slide_pose_sp00_30hz`, `_60hz` and `_full_entry` are RED with this change. They expect a roll of 1.39 / -1.17 taken from
  another scene; we measure 1.59 / -1.07 at 30 Hz and 1.59 / -0.90 at 60 Hz. Not settled which side is wrong.

## Limits and reuse
- The turn of the view when she is hit is another change (branch me/hit-turns-view).
- `rule-hand-controls.md` still says that no recording of the PC shows a pistol or a ledge. That line is out of date.
