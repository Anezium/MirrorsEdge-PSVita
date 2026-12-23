---
title: A pursuit helicopter can change its target between air nodes
kind: rule
scope: game
status: host-proven
commits: [6e8c515b, 289cbdc8, 83b09d42, ecdc247f, d1347786, 64585450, ac148c8c, 20c2dc0a, 470e48f3, 40c786ac, e717bb3c, 544f3562]
files: [src/core/me_helicopter.cpp, src/core/me_helicopter_route.cpp, src/core/me_ai.cpp, src/core/me_path.cpp, src/core/natives_engine.cpp, src/core/world.cpp, src/core/kismet.cpp, tools/me_route_aircraft.h, tests/unit/test_me_helicopter.cpp, tests/unit/test_me_sp01_kismet_ai.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The pursuit helicopter could stay between the roofs for the rest of the chase after the pilot changed targets.
An aircraft could also appear stationary when the body and its gunners were drawn at the last skin position.

## Cause
The script sets PHYS_None. The PC pilot sees the player in a native tick (GOG 41238, 012300D0), and
`moveToward` advances the wanted position along the air route (0122F8A0). The aircraft moves in
`TickSpecial` (0122FB80). A walking controller's reach tests and a straight move miss these steps.

Two failures remained after implementing flight. The abort handler called `RouteCache_Empty`, which
only queried the array here. Once that was corrected, the pilot could still be more than 1,200 units
from every volume node. The last search in 00FB2340 starts at 00FB2EE8. Check the instructions there
even if a decompiler marks the block unreachable.

## Change
Release the controller's route array (00FA93B0, exec 00ADAF80). For a flyer, search the air links
that fit the pawn and allow flying. If the nearby nodes fail, project the aircraft onto a nearby
path. When the projection is reachable, place a temporary anchor with links to both ends (00FB1EA0).
Keep the anchor while a controller uses it as an anchor, a move target or the start of its path.
Release it after the last user leaves (00FB1DA0).

The flight step (01230990) brakes lateral motion, approaches the wanted position and turns a door
towards the target. On station it damps the velocity and adds drift. Move hard-attached gunners
after the turn. See [the drawing rule](rule-list-every-animated-actor.md) for the aircraft body,
crew and transform between skin updates, and [the native report](rule-name-missing-native-ticks.md)
for partial implementations.

## Why it is safe
Only the helicopter uses the air search. The cache release applies to every controller that calls
the native. The anchor owns its temporary links. Each endpoint and array insertion reports its
object reference for streaming. Flight waits for an enemy and still uses checked placement.
The level departure test covers the factory's aircraft and team independently of flight.

## Proof
The four `me_helicopter_` tests compare 36 states with the emulated PC routine, up to 240 steps.
Disabling translation fails all four. In `me_flight_helicopter_changes_its_mind_far_from_every_node`
the test moves the player between two positions and aborts moves at speed. It measures the longest
run below 150 units/s more than 1,200 units from every volume node over 2,400 ticks.

| Host core | Aborted moves | Routes retained | Longest rest in ticks |
|---|---:|---:|---:|
| 20c2dc0a | 1 | 1 | 2,147 |
| Cache release alone | 1 | 0 | 2,149 |
| Cache release and anchor | 16 | 0 | 17 |

On 64585450, releasing the script level left one aircraft, two pawns, two controllers and one team
in `me_sp01_kismet_ai_flight_level_takes_its_helicopter_and_bots`.

## Limits and reuse
When several links qualify the PC takes the first in octree order. This implementation tries the
nearest projection first. UE3 controller cache and anchor semantics can be reused separately from
the game's steering and door selection. The flight tests do not verify sound, spotlight, fire or
rotor dust. Host checks do not prove console rendering or timing.
