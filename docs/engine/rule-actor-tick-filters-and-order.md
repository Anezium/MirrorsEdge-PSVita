---
title: Which actors tick, and in which order one actor does its work
kind: rule
scope: engine
status: host-proven
commits: [1e713fa7, c614decf, db825c49, 874417e7]
files: [src/core/world.cpp, src/core/player.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Input arrived one frame late, and disabled actors kept running their timers, because the steps of a tick were in the
wrong order.

## Cause
UE3 script does not say who ticks and when. That is decided by native code, and **it is not the same in all games**.

## Change
`World::tick` in `src/core/world.cpp`:
1. Skipped completely: `bStatic` actors, actors of a level that is loaded but not visible, and actors with
   `bTickIsDisabled`. The last flag stops the script `Tick`, physics, state code, timers and `LifeSpan` together.
2. For one actor: script `Tick`, then state code (latent functions), then timers, then `LifeSpan`.
3. Pawn physics is **after** `LifeSpan` in Mirror's Edge, and **before** state code in the Alice path.
4. In Mirror's Edge the controller runs `PlayerTick` during its own actor tick. The pawn, later in the list, uses the
   input of the same frame.
5. Kismet runs before actor dispatch. In Mirror's Edge the Matinee cast samples its pose between those two steps.
   Animation trees, the player camera (which reads bones) and particles follow the actors.

## Why it is safe
The Alice order is kept in its own branch; the profile of the package selects the path.

## Proof
Mirror's Edge: disassembly of the PC executable, authority tick at 0x00b56360 and controller at 0x00b5724c; PC
recordings of walking match ([walking rules](rule-walking-floor-and-steps.md)). Unit test for the disabled actor
(1e713fa7). `me_flight_a_wall_jump_on_the_last_tick_of_the_wall_run_as_on_the_pc`: the jump key goes down in the tick in which a
wall run ends at another wall, and the wall jump still takes. Height and move are those of the recording for 27 ticks, also when
her hands slip off the fence. Red when the input comes after the physics of the pawn. In one tick, where she touches the top of
the fence, she goes 3.1 units less along it than on the PC. For Alice's order, no evidence from the original code was found in the documents.

### Checkpoint reload in Mirror's Edge

The GOG world tick calls the level sequences at RVA 0x75bb25 before dispatching the first actor group at
0x75bb77. The group calls the actor tick at 0x755c89. This order lets a newly loaded sequence process its
first LevelLoaded before TdSPStoryGame.Tick consumes WorldInfo.bReloadScriptLevelsDone. Calling
OnScriptLevelsReloaded during streaming instead can reactivate an event while its first activation is
still queued. On SP02 this makes the elevator actor visible again after the checkpoint has hidden it.

SeqAct_Interp.Reset also seeks inactive actions to zero. The AnimControl track must sample the pose even
when playback never starts. The [retail rules](../../decomp/v006-issue8-rules.tsv) give the native ranges
and script exports. The test `me_jacknife_fallen_after_three_missed_jumps` takes three falls at 30 Hz
and checks both immediate and sliced reloads.

## Limits and reuse
For a new game, check first where pawn physics is relative to state code: it moves input by one frame. Tick groups
other than "particles later" are not modelled. The speed side is in [the tick loop entry](perf-actor-tick-loop.md).
