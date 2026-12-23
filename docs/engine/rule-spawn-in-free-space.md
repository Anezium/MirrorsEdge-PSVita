---
title: An actor is fitted in the world at its spawn point
kind: rule
scope: engine
status: host-proven
commits: [88549c5f, c93e0a25, a66a402f]
files: [src/core/kismet.cpp, src/core/natives_engine.cpp, src/core/world.cpp, tests/unit/test_me_sp01_vita.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The officers of Flight E7 had their feet in the ground until their first jump: centre at z 1348.2, 1389.0 on the PC.

## Cause
1. `UWorld::SpawnActor` (PC 0x00c156a0, call at 0x00c15774) asks `FindSpot` 0x00c14ea0 for free space with the cylinder
   of the new actor. The factory here used the raw spawn point. Most points are path nodes, at the height of the scout,
   43 units too low for a policeman (half height 90). The points of the class `TdCopSpawnMarker` are already right.
   A script `Spawn` did not ask either. The player starts at a checkpoint in this way, and most checkpoints of chapters 2
   to 9 are about 40 units too low. She stood in the floor and only the inner side of its hull held her.
2. `FindSpot` and its helper 0x00c14a90 trace with 0x2086: no bit forces the triangles, so a mesh answers with its simple
   shape. `find_destination_spot` asked for both shapes. A contact with the triangles is pulled back by 4 units and one
   with a simple shape by 1, so 11 of 108 answers were 3 units too high.

## Change
- `Kismet::factory_create_actor` calls `actor_test_spot` for a policeman before the spawn. With no room it refuses the
  point, as `SpawnActor` does.
- `n_Spawn` does the same for an actor that collides with the world, unless the script passes `bNoCollisionFail`
  (0x00c1574b..0x00c1578e).
- `find_destination_spot` sets `simple_line` and `simple_box` in Mirror's Edge, unless the actor asks for complex
  collision.

## Why it is safe
The search returns the point unchanged when it is free, so a policeman on a marker does not move. The x and y of the
spawn points do not change in any zone. `SetLocation` and teleports share the search and now follow the same rule.

## Proof
A private recorder called `FindSpot` in the PC game (GOG 41238) at five checkpoints, for every spawn point of the loaded
policeman factories: 108 answers, 72 different points, E3 to E8. The port gives the same place for all, within 0.01.

| Checkpoint | Points | Rise of 43 | Other |
|---|---|---|---|
| Office_AfterCS (E3) | 21 | 17 | 4 at 0 |
| After_Office (E4) | 21 | 18 | 3 at 0 |
| Chase_SolarPanels (E6) | 16 | 9 | 3 at 47, 4 at 0 |
| Elev_R1-St1 (E7) | 26 | 22 | 4 at 0 |
| Plaza (E8) | 18 | 15 | 3 at 0 |

- `me_flight_spawn_points_*` checks these values. `me_flight_officers_of_the_avenue_are_born_on_the_floor` checks the
  points of E7, then starts its factories and checks the 25 officers.
- `me_campaign_checkpoint_spawns_her_on_the_floor` starts at four checkpoints of chapters 2, 3 and 5 and wants her
  standing at the height of the floor. Before, a start at `SP03_Plaza_01` fell to its death again and again.
- The 159 checkpoints of chapters 2 to 9, 3 s each: nobody starts lower than before except `Scraper_Start` of chapter 9.

## Limits and reuse
- `SpawnActor` also calls `CheckEncroachment` (0x00c12f50) after the spawn. We do not.
- The error was the same in every zone: the policemen of E3, E4, E6 and E8 who start on a path node also rise by 40
  units at birth, as on the PC. Before, they stood on the floor after their first jump or step.
- The points of the checkpoint `Chase` (E5) were all answered at the checkpoints beside it.
- Not checked on the console.
