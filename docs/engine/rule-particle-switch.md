---
title: The particles have three steps, none, all but large soft smoke, all
kind: rule
scope: engine
status: proposed
commits: []
files: [src/core/particle_look.h, src/core/particle_program.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
The large sprites of soft smoke fill the screen several times over. COUNTED on the host in chapter 1: 5.15 covered screens at the
95th percent of the pictures in Chase. All the other particles are small.

## Change
`particles.flag` on the card holds a number:

| Value | What is drawn |
|---|---|
| no file, or 0 | nothing, no picture is loaded and no step is made |
| 1 | everything but the sprites that cover what is behind them without a hard edge and that can get broader than 100 units (2 m) |
| 2, or an empty file | everything |
| 3 | everything, and no smoke at half its size: only to compare the cost (rule-particle-half-smoke.md) |

The breadth is read once, when the effect is: the largest size at the birth times the largest factor over the life. So a
sprite does not come and go with the distance, and one that is left out costs no step.

## Why it is safe
The clock side of an effect (how long it lives, when it is given back, its sounds) does not read the pictures.

## Proof
`particle_switch_leaves_out_the_large_smoke`.

## Limits and reuse
The 100 units are a choice, not a figure of the PC. Not measured on the console yet: the default stays 0 until then.
