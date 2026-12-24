---
title: The queue of a level sequence, and what waits in it for the next tick
kind: rule
scope: game
status: host-proven
commits: [49574e04]
files: [src/core/kismet.cpp]
games: [Mirror's Edge]
---
## Problem
In some ticks the actions of a level ran in another order than on the PC. In the training level a remote event came before the
message and the return of the controls, and the PC has it after them.

## Cause
Random sequences, run by the original program and by ours, showed five differences:
1. An action that still runs at the end of a tick got its place from its last step, not from its first. The results of a
   sequence inside a sequence were put under the running actions, not above them.
2. An event with all its outputs switched off did not enter the queue.
3. Compare and increment actions looked at the switch of an output. The original does not.
4. A gate with a count closed too early: it read a field that the class of this game does not have.
5. Stop and Pause for a delay that does not run were dropped. The original counts them as an activation.

## Change
- The run of a sequence (00e11ae0) keeps each running action once, at the place of its first step. At the end of the run
  they go on top of the queue (00e0e530), the first one uppermost. The next tick (00e12300) starts from there.
- An event always enters the queue of its sequence (00e123d0).
- `outputs_that_ignore_off` names the twenty classes whose native code sets an output without a look at its switch.
- The limit of a gate is `AutoCloseCount`.

## Why it is safe
On the 94 maps of the first two chapters each event was fired alone for 45 ticks, and then all at once. With the same random
draws for each object, no action starts in another tick. Only the order inside a tick changes, in two events of the training
level. The other game keeps its own path.

A changed order changes which draw a random switch gets. A recorded play can go another way after this change.

## Proof
`tools/kismet_bench/all.sh` runs 300 random sequences in the original program and in ours, 212,167 values: all equal. With the
code before this change 64 of the 300 differ. It also compares the order on the 94 maps with a kept result, which is our own
result: nine maps differ with the old code. Since me/sequence-maps the same command also runs the sequences of these 94 maps in
the original program: 11,251,453 values, all equal, so the kept order is the order of the PC within the limits below.

## Limits and reuse
`SeqAct_Interp`, remote events and random switches are in the random sequences since me/sequence-actions. A pause of a waiting delay, then a start, would
come one tick earlier than before; only later chapters have such links. The rules are those of the engine and fit every UE3 game,
but the class list was read in this one.

Cost: the tick of the sequences takes 0.3 to 1.5 microseconds more on a desktop processor, for the three biggest maps. Not measured
on the console.
