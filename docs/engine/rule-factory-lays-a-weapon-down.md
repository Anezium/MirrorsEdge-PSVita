---
title: A spawner whose factory is a pickup lays a weapon down
kind: rule
scope: game
status: host-proven
commits: [29b0a313]
files: [src/core/kismet.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
Two spawners of the campaign make a weapon on the ground, not a man: the Barrett M95 in `Convoy_Chase_Spt` and a Colt
1911 in `Cranes_Off_Spt`. Ours had no `TdActorFactoryPickup`, so no weapon lay there.

## Cause
`factory_create_actor` knew the factories of men, of the helicopter and of emitters. For any other it wrote one line in
the log and made nothing.

## Change
As the PC does, 011bd460:

1. It makes the weapon of `InventoryClass` at the spawn point.
2. It makes the pickup of the weapon's `DroppedPickupClass`, or of `NewActorClass` when the weapon has none. Without a
   pickup it takes the weapon away again.
3. The pickup gets the weapon, its class and the mesh `DroppedPickupMesh`.
4. It lies there for ever with `bLiveForever`, else for `LifeSpanInSeconds`.
5. If the action is a `SeqAct_TdActorFactory`, the ammunition comes from its three numbers, by difficulty.

The spawning of men in stages, a choice of the console, leaves such a spawner alone: there is no pawn to build.
This changes the game and nobody has played it yet.

## Why it is safe
Only a factory of this class takes the new way. There is no name of a map in the rule.

## Proof
`me_flight_spawner_lays_a_weapon_down` gives such a factory to a spawner of the escape and checks the weapon, the class,
the mesh, the time and the 3 rounds. It is red without the change.

## Limits and reuse
It costs two actors, once for each such spawner.

The PC function is read, not run on the bench, because it makes actors. The two levels were not run. Nobody has compared
the place where the weapon lies with the PC.

The store of the weapon's class in the pickup is not reported to the list of holders. A level package carries such classes
itself (`Convoy_Chase_Spt` has the Barrett), so the class can leave with its level. Today the report of `Inventory`, two
lines before, puts the pickup on the list, and a drop clears all its references. `tools/reference_stores.txt` names the
line as a debt until it has a report of its own. It must have one before chapter 3 is built.
