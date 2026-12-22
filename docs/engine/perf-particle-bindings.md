---
title: Bind particle fields once and never create names while looking up
kind: perf
scope: engine
status: host-proven
commits: [56c178cb, c5b455e4, 96abd6c4, c0365802]
files: [src/core/particle_life.cpp, src/core/particle_life.h]
games: [Alice, Mirror's Edge]
---
## Problem
The particle clock runs for each component on each tick, and spent its time searching fields by name and sorting.

## Cause
Particle modules are reflected objects: rate, bursts, delays and lifetimes are read by name.

## Change
Records are indexed by component. The list in tick order is rebuilt only when a component or an actor is added or
removed. Field positions are kept per class.

## Why it is safe
A lookup must use `find`, not `make`: creating a name for a field that does not exist shifts the numbers of all later
names, and these numbers are in the state hash and in saved data (56c178cb). The cached owner is checked each time, so
a component moved to another actor is seen.

## Proof
State hashes and particle event traces are unchanged. Unit test
`particle_life_visual_axes_reuse_tracks_live_owner_and_component`.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Any | not measured in isolation | not measured in isolation |

## Limits and reuse
Generic. Rules of the clock itself: [particle life](rule-particle-finish-and-pool.md).
