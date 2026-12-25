---
title: An object made from a template keeps every flag of the template
kind: rule
scope: engine
status: host-proven
commits: [1afde4c8]
files: [src/core/vm.cpp]
games: [Mirror's Edge]
---
## Problem
A `DecalComponent` that a script made with `new(...) class (template)` had lost `bProjectOnBSP` and `bProjectOnStaticMeshes`, so
no surface took it.

## Cause
Before the copy of each property the script machine destroyed the old value. Destroying a flag cleared the whole 32-bit word
that it shares with the other flags. So only the last flag of each word came through.

## Change
A property is destroyed first only when it owns memory (`prop_requires_destroy`): strings, arrays and structs with them.

## Why it is safe
The new object was zero before the copy, so a flag needs no clearing. It reaches every script that uses `new` with a template. In
the scripts of the game these are `DecalManager.SpawnDecal` and `TdPickup.SetPickupMesh`. Changes the game, not played yet.

## Proof
`me_weapon_visual_sp00_disarm_and_fire` reads the flags of the mark of a real shot. It was red before. There is no case
without game data: the world of the public tests is of another package version.

## Limits and reuse
Holds for every UE3 game that runs on this script machine.
