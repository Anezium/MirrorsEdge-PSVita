---
title: A roll gives her its speed, and she keeps it when the roll ends
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [e4dd7550]
files: [src/core/me_parkour.cpp, src/core/me_parkour.h, src/core/movement.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem

At the checkpoint "Cops" of the prologue, a player who does nothing dies 3.4 s after the start on the PC. With the
clock of the world repaired, ours died between 5.7 and 7.8 s. The hits of the PC took 21 points, ours 16 to 18.

## Cause

The clip of the roll moves her. On the PC that goes through her walk, so her speed is the way she made in the tick. She
still has it when the roll ends, and slides on until the friction stops her. Ours moved her with the clip but left her
speed at zero. She stopped dead at the end of the roll, 24 units short.

At "Cops" those 24 units matter. A volume that starts 14 units past the end of the roll makes the four policemen
perfect shots. On the PC she slides into it before their first round. Each of the four first rounds then hits, and the
fifth one kills. They aim at her centre, so each bullet first goes through the trigger of the music around her. The
script measures the distance again from there, and gives the full damage of a shot from close by.

## Change

`MeParkourInput::apply_skill_roll` gives her the speed of the way that the clip moved her. Nothing else changes: the
next tick of the roll does not read it, and the ordinary walk brakes it afterwards.

## Why it is safe

- Only the roll after a landing (movement state 91) reaches this code.
- A wall that stops her also stops the speed, because it is taken from where she really went.
- The scripts and the pictures that read her speed during a roll now see what they see on the PC.

## Proof

- PC, 87 recorded rolls that end with a speed: in all 5,244 ticks of rolls that move her the speed is the way she made,
  and the first tick after the roll still has it (230 of 240 units a second in most of them). Compared by a program.
- PC, recorded start of "Cops": -7930.4 -4527.4 with a speed of -180.9 -31.9 in the slide, and -7948.1 -4530.5 at rest.
  Ours has the same numbers. Before, it stood at -7924.4 -4526.3.
- "Cops", eight seeds: 84 points lost at 2.57 s (81 in one seed), the fifth hit of 21 at 3.33 to 3.57 s. PC: 84 points
  lost at 3.37 s, when its record starts, and the fifth hit of 21 at 3.40 s.
- `me_sp01_a_roll_keeps_its_speed_when_it_ends` is red without the change (speed off by 795, wrong place, no perfect
  shot) and green with it.
- Nothing else moved: the 377 cases give the same results as before, five prologue tapes and the Flight route with
  deaths, three seeds each, are the same tick by tick. None of these six routes shows the change; only "Cops" does.

## Limits and reuse

- The PC falls from about 52 units higher at this checkpoint, so she lands one or two ticks later than ours. Not
  explained yet.
- The first two seconds of the PC at "Cops" are not recorded. That the four first rounds hit is read from the health at
  3.37 s and the size of the hits.
- On the PC the speed is also the way she made in the moves 3, 10, 21, 22 and 24 (8,960 ticks). Ours was not compared
  there.
