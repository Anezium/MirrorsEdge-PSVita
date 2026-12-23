---
title: The pause menu refuses the restart where the level script or a loading level forbids it
kind: rule
scope: game
status: host-proven
commits: [3a575721]
files: [src/core/me_sp01.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A restart from the menu during the second lift of Flight, while the next level loads, left the player unable to change
move: she ran, but could not barge the first door. Only another restart or a death freed her.

## Cause
The menu offered the last checkpoint whenever there was one. The level script sets `bDisableLoadFromLastCheckpoint` from
the cabin to the roof, and nothing read it.

## Change
The entry is there only when the PC would allow it as the menu opens (`TdUIScene_SPPause.PostInitialize`):
- `TdPlayerController.CanLoadFromLastCheckpoint` is true: the flag is clear and the cutscenes may be skipped;
- no level is on its way (`IsStreamingLevels`, 0x0129E780, the same test as `me_loading_level`).

## Why it is safe
- The conditions come from the PC script itself, which the port calls.
- At every checkpoint of Flight the entry is there on the first tick.

## Proof
PC recordings of the ride at 30 steps a second. Frame 0 is the button; "locked" is `bAllowMoveChange` 0.

| What happens | Loading ends | After it |
|---|---|---|
| Nothing | 725 | free, restart allowed again |
| Death at 20 | 723 | locked, still so 238 frames later |
| Restart forced at 184, without the menu | 650 | locked, still so 191 frames later |
| Death at 300, once the lift is up and the level loads | - | free, but still short of the next checkpoint 1,460 frames later |

So the fault is in the game. The PC hides it in the menu only: a death at that moment locks the player there too.

- The flag is set 199 frames before the button, as the player enters the cabin.
- `me_flight_menu_offers_no_restart_in_the_second_lift`: refused in 252 of 252 ticks from the button to the roof. Without
  the change, in none.
- `me_flight_menu_offers_the_restart_at_every_checkpoint`.
- 40 automatic routes: 39 finished, no death. Seed 4 stopped in the tunnel before the Plaza, where the player stays stuck
  crouched for a moment after the slide. The release base gets stuck there too, for two seeds of 40. With the 12 seconds
  that the console's route gives this slide, seed 4 finishes.

How long the entry is refused, on one route of Flight:

| | Levels load at once | Loading times of the console, simulated |
|---|---|---|
| Share of the route | 4 % | about 27 % |
| Longest, second lift | 10 s | 60 s |
| Longest, Office | 5 s | 43 s |

Nearly all of it is the flag of the script, which stays set until the next level is there. The loading test alone adds
8 seconds, at the Avenue.

## Limits and reuse
- A death during the ride can still lock the player, as on the PC. The window lasts as long as the level loads, so it is
  wider on the console.
- The refusal lasts longer than on the PC for the same reason. That is the PC rule with slower loading.
- The PC shows the refused entry in grey. The port leaves it out.
- The training has another pause menu and is unchanged.
