---
title: Read an effect once for its clock and its picture
kind: perf
scope: engine
status: host-proven
commits: [421a1588]
files: [src/core/particle_program.cpp, src/core/particle_program.h, src/core/particle_life.cpp, tests/unit/test_particle_read.cpp]
games: [Mirror's Edge]
---
## Problem
On the console `ParticleSystemComponent.SetTemplate` took 32.9 ms for four calls in one tick of the Office fight, and 41.8 ms for one call in
the tunnels (MEASURED).

## Cause
An effect that a script starts for the first time is read out of its objects in that tick. No file is read. The reader made two
passes, one for the clock and one for the picture, and each looked up every field by name. About 30 % of the time went to malloc and
free: a string for each type name that was compared, lists that grew one number at a time, modules that moved when their list grew.

## Change
- `Decoder` walks the objects once and fills both programs. What the clock side reads of a distribution is handed to the picture side of the
  same module (`seen`), which has two rules of its own: a valid table comes before the object, and the name of a parameter is text.
- The places of the seven fields of a raw distribution are found once for each emitter, and a table of numbers is copied as a block.
- Type names are compared without making strings. Lists get their size before they are filled, a module is built in its place, and a point
  of a curve is read once instead of once for each axis.

## Why it is safe
Nothing stays in memory after the reading but the two programs. The places are dropped at the start of each emitter, so a struct that left
with its package is never met. The order of modules, slots and levels is the same, and no name is made.

## Proof
Every field of both programs was compared, byte for byte, between the old and the new reader: 643 effects in the packages of chapters 0
and 1, and 2,391 in those of the other chapters, 0 differences. `me_effects_of_the_first_chapters_read_once_are_the_same` keeps this for
chapters 0 and 1: one reading against two, and a number that the old reader gave. Four wrong programs differ: no table first, two
swapped places, a parameter name with its capitals, the clock side given to the picture as it is. The unit case fails with the two of
them that were tried in it. A whole Flight has the same state hash at all 8,102 ticks.

## Gain
Host, million instructions (MEASURED):

| Reading | Before | After |
|---|---|---|
| All effects of chapter 0 (`Tutorial`, `Edge`) | 827 | 203 |
| All effects of chapter 1 (`Escape`) | 1,867 | 454 |
| Shot in concrete, shotgun | 8.2 | 2.1 to 2.5 |
| Bullets in an air duct | 10.9 | 2.9 |
| Heaviest tick of the Office part with a new effect | 14.7 | 8.4 |

The lists of the programs are about 3 % smaller, because a table keeps no spare room. Vita, COMPUTED: a quarter of 32.9 ms is about 8 ms for
the same calls. Not measured on the Vita.

## Limits and reuse
There is no switch: the results are the same bytes. The first use of an effect is still read in its tick. Placed effects are read
[ahead](perf-particle-templates-ahead.md), now with one walk per emitter. Effects from a cooked image (`APT1`) keep their own reader.
