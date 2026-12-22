---
title: Each component works on its own copy of the animation tree
kind: rule
scope: engine
status: host-proven
commits: [25490bdf]
files: [src/core/animtree.cpp, src/core/natives_anim.cpp]
games: [Mirror's Edge]
---
## Problem
In Jacknife the unload of `Stormdrain_All-std_Slc_Spt` was refused after the player had used the first valve: "unsafe
metadata reference". The game stayed in the old zone.

## Cause
`AnimTreeTemplate` is shared by all actors with that tree and lives in a package that stays. Only an actor made by script
got a copy. For an actor placed in a level the code used the template itself and wrote `SkelComponent` in its nodes, so
the template of the valves held a component of the level.
The state was shared too: `TdValveSkeletalMeshActor.AddValveRoll` adds the angle to a bone control of the tree. In the
template it would stay for the next valve.

## Change
A component of any live actor gets its copy at the first use of its tree. `FindMorphNode` makes the copy before it gives a
node to script, which writes the weight of that node.

## Why it is safe
It is the rule of the original. The copy belongs to the component and leaves with it.

## Proof
PC: `USkeletalMeshComponent::Attach` 0x00d24ae0 tests `Animations` (offset 0x218) and `AnimTreeTemplate` (0x214). When only
the second is set it calls `CopyAnimTree` 0x00d01df0 and stores the result in `Animations`. It does not look at the actor.
The three other callers, `SetAnimTreeTemplate` among them (0x00d246d0), store a copy too.

Host:
- `me_flight_placed_actors_copy_their_animation_tree` gives one tree to the 14 skeletal actors that a zone of Flight
  places. With the old rule all 70 nodes are shared.
- `me_jacknife_gate_unload` of the chapters branch, merged with this one: from Canals to Gate1, red with the old rule and
  green with the new one in the same binary.
- The 159 checkpoints of chapters 2 to 9 start, 10 seconds each, with `ME_GC=check` and no missed reference.

## Limits and reuse
A copy costs one object for each node when the tree is first used: 3 objects and 22 microseconds on the Mac host for a
valve. No placed actor made one in the first 10 seconds of the 159 checkpoints. The original copies when the level
arrives. It has not been measured on the console, and the angle of a second valve was read in the script, not seen in play.
