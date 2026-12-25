---
title: A dead policeman is heard when he lands
kind: rule
scope: engine
status: proposed
commits: [000ac1cc]
files: [src/core/me_ragdoll.cpp, src/core/me_ragdoll.h, src/core/me_rigid_body.cpp, src/core/me_rigid_body.h, src/core/animtree.cpp, src/core/natives_engine.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
A dead policeman fell to the ground without a sound.

## Cause
`Dying.BeginState` of the policeman asks for the contacts of his body (`SetNotifyRigidBodyCollision`, 0x00d46990) from 150 units a second on, and
`Dying.RigidBodyCollision` plays the sound. The figure told nobody what it touched.

## Change
READ in the PC executable 58de3df2 and in the script:
- The script takes the first contact: a normal with |Z| over .5 and `ContactVelocity[1].Z` under -500, -300 or -200 give `BodyFallHard`,
  `BodyFallMedium` or `BodyFallSoft`, at the place of the body.
- 0x00f8d5c0 fills `ContactInfos` with the place, the normal and the speed of the two sides at that place. 0x00ea6840 compares the threshold
  with the speed that the body of the first bone kept from the tick before, for a contact of any part.

`MeRagdoll` keeps the contacts of a tick, one for each part, support and step, when the component asks for them. `me_tell_fallen` tells them after
the tick of the body. `me_tell_components` fills the third argument of the event.

`RigidBodyIsAwake` answers for a figure that fell, with `loose_new` on.

## Why it is safe
- A figure whose component does not ask keeps nothing.
- The scripts of the bag, the pickup and the grenade do not read `ContactInfos`: a loose body still gives the two components only.

## Proof
Not compiled yet.

## Gain
The player hears a policeman fall.

## Limits and reuse
- GUESS: the figure is the second side of the contact, and its speed is the one just before the contact. The script reads index 1 and waits for a
  fall, so with another order or the speed after the contact it would stay silent. No recording of the PC was compared.
- `OtherComponent` is empty and the level is not told of the contact (`SeqEvent_RigidBodyCollision`): the script reads neither, and a policeman
  born in play has no such event.
- A figure does not touch boxes, grenades and dropped weapons (0x00d46630, 0x00d46560).
