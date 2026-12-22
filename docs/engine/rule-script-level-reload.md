---
title: A respawn loads the script levels again
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [c1de1ffa, c89696b9, e0f10dbf]
files: [src/core/me_sp01.cpp, src/core/kismet.cpp]
games: [Mirror's Edge]
---
## Problem
Flight, the lift after the rooftops. After one death there, the five men of the ambush never came
back, and a player who had pressed the lift button before the death could not press it again. The
chapter was blocked.

## Cause
Both come from Kismet events with `MaxTriggerCount` 1. On our side they stayed used after a death.
Two rules of the original were missing.

## Change
- `TdSPStoryGame.ResetLevel` only sets `WorldInfo.bReloadScriptLevels`. The native tick of the game
  engine answers it: every **visible** streamed level whose package name contains `_Spt` or `_Lw`, in
  any case, is unloaded, memory is collected once, and the same levels are loaded again. Only then
  `OnScriptLevelsReloaded` runs and resets the rest. `Session::reload_script_levels` does this.
- A streamed level adds its root sequence to `SequenceObjects` of the root of the persistent level.
  Script walks that array, so `Sequence.Reset` of a respawn also reaches the levels that are not
  loaded again (`_Slc`, art). `Kismet::list_streamed_root` does this, for Mirror's Edge.

A level that the linker cannot give back, because others use its classes, stays and only gets the
script reset. In Edge (SP01a) this concerns `Edge_Pt2_Spt`. The boot log names it: `script levels kept`.

The reload is left out when the chapter starts and on Continue: these levels have just arrived.
Continue also leaves them out of the script reset, because the PC opens a new map there and resets
nothing (`Kismet::leave_new_levels_out`, see [the setup of a policeman](rule-factory-bot-setup.md)).

## Why it is safe
The steps are those of a checkpoint restore, now shared with it: ask for the unload, check that
nothing stays, load, check that everything is there. A failure stops the game with a reason in the
boot log instead of going on with half a level. The runtime keeps its own list of root sequences, so
the added entries are not ticked twice.

## Proof
- PC, `UTdGameEngine::Tick` 0x011c8150 and the reload 0x011c6360.
- PC run of `tools/pc_oracle/tapes/sp01b_lift_death.tape`: at the respawn the objects of
  `Escape_R1_Spt`, `Escape_R1-St1_Spt` and `Escape_R1_LW` are new, all their trigger counts and
  `RemoteEvent_11` of `Escape_R1-R2_Slc` go back to 0, the lift is down and closed, the men come again
  and the button works.
- Unit tests `me_flight_lift_squad_comes_back_after_a_death` and
  `me_flight_lift_button_works_after_a_death_and_leads_to_the_plaza`.

## Limits and reuse
A kept level is a difference from the PC: its actors are reset, not made again.
The time of the reload on the console is not measured. The boot log gives it: `script levels
reloaded`. Alice has no such flag. For another game, look for native code that reads a flag set by
its restart script.
