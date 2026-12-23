---
title: The aim of a policeman closes in on the player he sees
kind: rule
scope: game
status: host-proven
commits: [d0a06dd7, 3e6d9ba6, b3dc51e6]
files: [src/core/me_ai.cpp, src/core/me_ai.h, src/core/me_player.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
No bullet of an ordinary policeman could hurt the player, in any chapter. They fired, always wide.

## Cause
A burst starts wide of the target. `BaseOffset` then falls while the policeman sees the player, and a bullet is dropped
as long as it is above `OffsetThreshold`. The native tick that lowers it was missing (`TdAimBot`, 0x01252040, 0x012537f0,
0x01252610), so the offset stayed at its maximum.

| Aim template | Maximum, by distance | Threshold | Hit before the change |
|---|---|---|---|
| Assault | 50 / 90 / 200 | 40 / 70 / 130 | never |
| `PatrolCop_Remington`, `Assault_Neostead` | 15 / 40 | 10 / 20 | never |
| Gunner of a helicopter | 200 | 80 | never |
| Pursuit cop | 1 | above 1 | always |
| Perfect aim | 0 | | always |
| Sniper | its own class, `TdAimBotSniper` | | not concerned |

## Change
- The offset falls by the rate of the difficulty, 20, 35 or 40 per second, and 1.3 times faster when the player comes
  closer. It keeps still when the player is hidden.
- `bFirstShot` (0x011ea52e): once a wall has stopped the line of fire, the next burst starts wide again.
- The angle of suppression (0x011ea2b8) is measured on the ground. A difference of height no longer counts.

## Why it is safe
- The rates and the thresholds are those of the packages. Nothing was tuned.
- It makes every fight of every chapter harder than before, as on the PC: policemen could not hit at all.

## Proof
One program reads the rows of the PC recordings and ours: same places, several seeds, normal difficulty on both sides.

| Place | | Bullets | Hits | Share | First hit | Dead |
|---|---|---|---|---|---|---|
| Lift `Elev_R1-St1`, first life | PC, 10 runs | 127 | 38 | 30 % | +144 | +228 |
| | ours, 32 seeds | 316 | 111 | 35 % | +145 | +227 |
| Plaza, route of the automatic player | PC, 6 runs | 121 | 7 | 6 % | +1065 | +1078 |
| | ours, 8 seeds | 134 | 12 | 9 % | +1091 | +1117 |
| Office, first life | PC, 7 deaths | 384 | 54 | 14 % | +441 | +508 |
| | ours, 5 deaths | 191 | 39 | 20 % | +414 | +478 |
| Office, second life | PC, 7 deaths | 358 | 56 | 16 % | +455 | +522 |
| | ours, 5 deaths | 151 | 40 | 26 % | +426 | +474 |

Median ticks at 30 Hz, from the arrival of the squad at the lift and in the Plaza, from the first bullet in the Office. The
Office kills with the same 8 hits on both sides. Fewer bullets miss in ours because the first squad arrives 14 ticks later
and fires one burst instead of two.

With the [places of the PC when they appear](rule-spawn-in-free-space.md), [the sidestep](rule-policeman-sidestep.md) and
[the turning speed](rule-policeman-turning-speed.md), 8 seeds each: lift 25 hits of 71 (35 %), Plaza 21 of 166 (13 %),
Office 54 of 272 (20 %), then 55 of 224 (25 %). Ours still hit a little more often than the PC everywhere.

- 17 points per bullet at the lift and 12, 13, 14, 17 or 27 in the Office, on both sides. 8 bullets kill in the Office.
- `me_flight_lift_policemen_shoot_the_player_down`: first bullet that hurts 151 ticks after they appear (PC 123 to 148),
  then 17 points each. No bullet hits without the change.
- `me_sp01_bot_aim_closes_in_on_a_player_he_sees` and `me_sp01_bot_fire_check_restarts_the_aim_and_suppresses_flat` check
  the rules alone.
- Two recorded games of a human player from the start of Flight to the Plaza: 500 and 131 bullets, 3 hits, and the four
  deaths are falls. A player who runs is almost never hit.

## Limits and reuse
- The port always plays at normal difficulty, as the recordings do.
- Third life of the Office: ours kill from 420 units with 19 bullets per death (31 % hit), the PC from 2,960 with 39
  (22 %). One policeman of the second squad leaves the window he shoots from on the PC. The cause is not found.
- When a policeman sees the player for the first time depends on the search for the nodes around them: 50 nodes per tick,
  19 ticks per round. Compare runs at the same phase of it.
