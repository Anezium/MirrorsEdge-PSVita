---
title: A sequence action calls the handler of each of its targets
kind: rule
scope: game
status: host-proven
commits: [c3956917, e137ad89, 5aca4a58, a7ed5f1a]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/natives_engine.cpp]
games: [Mirror's Edge]
---
## Problem
The switches of the levels did almost nothing. Smoke, steam, leaves, lights, wind, volumes, sounds and lens flares that a
level turns on or off kept the state of the map file. The same was true for the clothes of the people in the street, the
speed of the helicopter, the switch for reaction time, and the failure of the player that a level asks for. No line in the
log said it.

## Cause
In the original one common piece of native code (00e12820) takes each target of an action and calls the function
`On<action>` that the script of the target has. A pawn without it hands over to its controller, and a controller to its pawn.

Ours had this common way, but only for the classes of a list. An action outside the list went to a branch of its own. For
`SeqAct_Toggle` that branch called the handler of three classes only, two of them of the other game. Other actions had no
branch at all: they said "is not simulated" and skipped their targets.

## Change
- Twelve more actions take the common way: `Toggle`, `SetSkeletalMesh`, `SetParticleSysParam`, `PlayFaceFXAnim`,
  `ForceFeedback`, `TdPlayerFail`, `TdDisableReactionTime`, `TdEnableReactionTime`, `TdPauseTimer`, `TdFallOnBack`,
  `SetHeliSpeed`, `AISetSniperBlindAimSpot`.
- `Toggle` first does its own part (00e1c7d0): each linked `Bool` becomes true, false or its opposite, by the input that is
  active. Each linked event is switched the same way and gets `Toggled`. Before, all three inputs made the opposite.
- An action without native code of ours calls the handlers too, and leaves one line in the list of missing native code.
- A target that is skipped, as on the PC, leaves one line for each pair of action and class.
- `LensFlareComponent.SetIsActive` keeps its state. Lens flares are still not drawn.

- `SkeletalMeshComponent.PlayFaceFXAnim` exists and answers that nothing starts: no face moves in ours. The handler of the action asks for it
  since the common way calls it, also in the training level, and the missing native ended a strict run there. 5aca4a58 and a7ed5f1a are the same
  change on two branches. The PC function moves the face; this one does not copy it.

## Why it is safe
The other game keeps its branch and its list. The conditions of the call are those of the original: the switch of the action
for handlers, one parameter, and a parameter of the class of the action.

This changes the game, not only the picture: volumes, blocking actors, wind, failure and reaction time now obey the level.

## Proof
- `tools/kismet_bench/graphs.py` runs random level sequences in the original program and in ours: `Toggle` and the common part
  ran more than 100,000 times with real actors of the maps as targets, and all agree.
- `me_kismet_each_linked_target_runs_its_handler`: on every map of all chapters each linked target runs its handler. Before the
  change none of 1,815 did. `me_kismet_actions_on_the_player_run_their_handler`: the actions on the player.

- `me_training_sp00_combat_from_checkpoint` ends again since `PlayFaceFXAnim` answers. The animation of the face itself: not done, not proven.

## Limits and reuse
Three actions could not be shown on a map, because their targets are made while the game runs: `SetHeliSpeed`,
`PlayFaceFXAnim`, `AISetSniperBlindAimSpot`. These still lack their own native part: `SeqAct_DelaySwitch`,
`SeqAct_CauseDamageRadial`, `SeqAct_ForceGarbageCollection`, `SeqAct_ForceMaterialMipsResident`. The original runs its native
part before the script function `Activated`, ours after it. No effect of this was looked for. The common way fits every UE3 game.

Cost: not measured on the console. Emitters that never ran now run. Computed from the files: one trigger near the office can start
13 emitters at once, and the heaviest one asks for 17,563 particles. Our simulation stops at 1,024 sprites and 32 mesh
pieces for each emitter.
