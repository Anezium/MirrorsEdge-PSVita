---
title: The director track of a Matinee moves the view of the player and gives it back
kind: rule
scope: engine
status: host-proven
commits: [d178e9d4, 98a9ca48, 38fcb9d5]
files: [src/host/director_bench.cpp, src/core/matinee.cpp, src/core/matinee.h, src/core/me_title.cpp]
games: [Mirror's Edge]
---
## Problem
Behind the main menu the camera followed a player who fell under the city for ever.

## Cause
Each of the 51 Matinees of `TdMainMenu` has a director track with one cut to a `CameraActor`. `Matinee` knew the cut, for the
streaming of another game, but nothing gave it to the player.

## Change
`Matinee::direct_view`, after 0x00e42290: the cut that has begun last (0x00e3ce70) names a group. The first cut begins just
after its time, a later one at its time. If its actor is not what the
player looks at, the first cut keeps the old target and calls the event `NotifyDirectorControl(true)`, then
`PlayerController.SetViewTarget` with the time of the transition. Without an actor the old target comes back.
`Matinee::end_direct_view`, after 0x00e424a0: the end of the Matinee gives the old target back and calls `NotifyDirectorControl(false)`. It asks for no
view that the player already has. The transition is always of type 1 with the exponent 2.

## Why it is safe
Only with `Matinee::directed_player`, which only `MeTitle` sets. In a chapter nothing changes.

## Proof
MEASURED on the host: 57 s after the menu opened, the city drawn from this camera has its shore, its towers and its horizon where a
capture of the PC has them (looked at, not computed). `tests/test_me_menus_play.py`, walk "city": the lens is the one of the track, the height holds and the camera goes round.
MEASURED: `tools/ui_tree_bench/director.py` runs both PC functions, with 0x00e3ce70 and 0x00e3c540, beside `amr_me_ui director`
on random cuts, times, deleted actors and views: the calls to the controller and the view after each are the same (52,570 values,
0 different). With each of the three old faults put back the bench finds it: the first cut 112, the end 24, the transition 241 different.

The commit 38fcb9d5, which brought the rules of the first cut, of the end and of the transition, says that its bench had not run yet.
It ran in 98a9ca48, with the result above.

## Limits and reuse
- A director track without any cut: the PC still calls `NotifyDirectorControl(false)` at its end, ours does nothing. No Matinee of
  the main menu is like that. What the controller answers for its view (0x00fa6680) was given to the bench, not compared.
- A cut with a transition time stops the script: `SetViewTarget` has no timed blend yet. The menu has none.
- The chapters of Mirror's Edge still leave the view alone; whether one of them needs it has to be compared with the PC first.
- Any UE3 game: set `directed_player` once the controller exists.
