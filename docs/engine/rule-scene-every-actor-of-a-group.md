---
title: A scene moves every actor of a group, not the first alone
kind: rule
scope: engine
status: host-proven
commits: [9a05e15d, aaf1b3e0]
files: [src/core/me_matinee.cpp, src/core/matinee.cpp]
games: [Mirror's Edge]
---
## Problem
A group of a scene can name several actors. Ours moved the first and left the others: one of the two gates of the metro
station (`Subway_Stat-Plat`), one of the two doors of the lift (`Scraper_Roof-Mill`, `Scraper_Lobby-Shaft`), one of three
gates of the factory, one fan out of five or six (`Subway_FanP`), one of three lamps of the train, one of four smokes.
93 groups of the campaign lost actors: 65 of them only switch emitters, the others move, light or blow.

## Cause
`me_group_actors` kept the first actor of a group without a character. It was written for rigs, where the variable of the
player stands beside the rig.

## Change
`SeqAct_Interp` 0x00e4f380 makes one instance of the group for each actor that its variables name, in their order. Ours
now does so. A further actor gets each track that changes an actor: movement, properties, materials, particles,
visibility and animation. A group with a rig still keeps its rigs alone.

## Why it is safe
No map has a rig and another actor in one group, counted in the 2573 packages, so rigs change nothing. Events stay with
the first actor, so an output fires once.

## Proof
`me_scene_moves_every_actor_of_a_group` plays the scenes of four real maps: 8 groups of several movers, no actor stays
behind. The rule itself is read in the PC program, not run in the bench. Not played on the console.

## Limits and reuse
The movers cost their collision tick on the console, six fans at most in one scene; not measured. Toggle tracks are not
run yet, whoever writes them finds all the actors of the group here. The PC fires the events of a group once for each
actor; ours once in all.
