---
title: Own rule, unseen - a pedestrian whom nobody sees walks one tick in four
kind: perf
scope: engine
status: host-proven
commits: [9fe42d88]
files: [src/core/crowd.cpp, src/core/crowd.h]
games: [Mirror's Edge]
---
## Problem
At the start of the Flight 37 people walk in the street far below. Nobody is in view at 22 of the 24 cameras of the PC route, and the walk costs
1.0 to 1.5 ms of the game thread on the Vita, COMPUTED.

## Cause
The PC moves everybody in each tick, seen or not (performPhysics, 0x00fc0240).

## Change
This is our own rule. The PC does not do it.
- Unseen: farther than 20 m from the eye and from the player, outside a cone ten degrees and 500 units wider than the picture, and in no
  picture of the last second.
- He then makes one step in four ticks, a quarter of the people in each tick. What pushes him is asked once. His speed, its braking, his way
  and his turn advance for the four ticks.
- crowd_slow.flag or ME_CROWD_SLOW=1 brings the walk of the PC back, together with the old search.

## Why it is safe
- Nobody is seen to jump. Whoever was drawn makes every step from the next tick on, whatever camera drew him. When he comes near or into
  the wider cone, he first makes up for the ticks he waited. If a picture had him before that, he goes on from where he stands.
- Near the player everybody walks in each tick, so what touches her is unchanged. A pedestrian blocks nobody.
- People who are laid on the ground count their ticks for it, so they are left out. No spawner of chapter 1 has them.
- Goals, actions and deaths go by time and not by ticks.

## Proof
me_sp01_kismet_ai_flight_crowd_unseen, start of the Flight, 600 ticks, against the walk of the PC: way 50,872 against 49,852, moves 5,535
against 22,124, 37 people in both, at most 10 people moving in one tick. The longest step is 10.7 units unseen and 2.8 once drawn. The PC walk has 2.6.
The people are not in the same places as with the PC walk.

## Gain
Host: PROVISIONAL, instructions counted on a loaded Mac, to be done again. The walk is about 72,000 instructions per tick with nobody in view.
Vita: not measured. That is 0.34 ms, COMPUTED with 4.77 ms per million. With all that 37 more actors cost elsewhere (actor loop, touch
index) it is about 0.7 ms with a player who stands still, and 0.3 to 0.9 ms along the PC route.

## Limits and reuse
Not timed on the Vita. In the station and at the plaza people are often in view and gain little.
The method serves any cosmetic actor: seen lately, near, or in the view means every tick.
