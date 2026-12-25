---
title: Particles turn about a line, and take a colour or a direction that the game gives
kind: rule
scope: engine
status: proposed
commits: []
files: [src/core/particle_program.h, src/core/particle_program.cpp, src/core/particle_visual.cpp]
games: [Mirror's Edge]
---
## Problem
Three things of the particles were not read: `ParticleModuleAttractorLine` (smoke that is drawn round a fan),
`ParticleModuleColorByParameter` (the ghost trail of the time trials) and `DistributionVectorParticleParameter` (the steam of the
vents that the helicopter blows away).

## Change
- The line, PC 0x00d70400: the speed gets the way from the line times the line, times the strength at (range - distance) / range,
  for one tick. The PC forgets to add the first end when it looks for the nearest point of the line. Ours does the same.
- The colour, PC 0x00d75030: the first parameter of that name, each byte times 0.00390778. Without one, the default colour, to the
  power 2.2 (0x0115e240).
- The vector, PC 0x00de2460 and 0x00d75d30: a range and a mode (as it is, without its sign, straight) for each axis. A number of
  that name stands for the three axes. Without one, the constant.

## Why it is safe
Only the picture reads the first two. An effect without these modules takes the same way as before.

## Proof
- `particle_tape_modules_match_pc` compares the line with the calls that were recorded on the PC.
- `particle_visual_a_line_turns_and_the_game_gives_the_colour`, `particle_visual_a_vector_parameter_steers_each_axis`.

## Limits and reuse
The colour and the vector are read in the PC program and not recorded: no tape holds one.
