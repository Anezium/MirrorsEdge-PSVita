---
title: Policemen turn at the speed of their template
kind: rule
scope: game
status: host-proven
commits: [c12a77da, 9329051b]
files: [src/core/me_ai.cpp, src/core/me_ai.h, src/core/me_world.h, src/core/world.cpp, src/core/world.h, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
Policemen turned a quarter slower than on the PC. Some still went round in circles in the Plaza.

## Cause
`TdAIManager.Tick` (0x01248110) was missing. Each tick it writes the turning speed of the template into the policeman. Ours
kept the default of the class.

| Units per second (65,536 is a full turn) | Value |
|---|---|
| Default of `TdAIController`, used before | 45,000 |
| Template of the policemen | 60,000 |
| Template of the riot police | 20,000 |

## Change
- `me_tick_ai_manager` gives every policeman the speed of his template.
- After a wall run, a springboard or a vault of the player (0x01247d50), the policemen within 400 units turn ten times
  slower, then recover over 5 seconds.
- A player who walks into a grenade area makes the manager ask the policemen for a grenade (0x0124a0a0, 0x01247c20).

## Why it is safe
- Speeds and delays come from the packages and from the code of the PC. Nothing was tuned.
- One pass over the policemen per tick. Areas are tested only when no grenade is in the air.

## Proof
- Rows of two recorded games on the PC, at 16.13 ms per tick: policemen turn by exactly 968 or 1,936 units, once or twice
  60,000 per second, in 130 rows. 45,000 per second appears 4 times.
- `me_flight_policemen_turn_at_the_speed_of_their_template`: the full turns of ours are of 4,000 units at 30 Hz, none of
  3,000. A vault nearby slows them to a tenth, and five seconds later the speed is back.
- `me_flight_policeman_answers_a_grenade_area`.
- Policemen who circle, come back or spin, per 100 s of life, 8 seeds, with [the hips](rule-policeman-hips.md):

| | PC | Before | After |
|---|---|---|---|
| Plaza | 0.08 | 0.22 | 0.11, no circle left |
| Lift | 0.00 | 0.14 | 0.14, one return trip |

## Limits and reuse
- Chapter 1 has two grenade areas and neither has a place to throw from. There the manager never throws, only scripts do.
- `RotationRate` read in the default properties is not the speed of the game. Look for who writes it each tick.
