---
title: A dead policeman is heard when he lands
kind: rule
scope: engine
status: host-proven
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
MEASURED on the host by the test of the fall, in g21 36233459: a plain fall gives 3 soft, 3 medium and 1 hard sound, thrown down at 700 units a second
6, 6 and 1, and none after two seconds. This proves that ours is heard, not that the PC plays as many. Not run on the console.

## Gain
The player hears a policeman fall.

## Limits and reuse
- GUESS: the figure is the second side of the contact, and its speed is the one just before the contact. The script reads index 1 and waits for a
  fall, so with another order or the speed after the contact it would stay silent. No recording of the PC was compared.
- READ: `ContactVelocity[1]` is the second actor of the pair. 0x00ea65d0 hands the list on without a swap and tells the script beside it which side
  is his, but the script always reads [1].
- A hint against the guess: 0x00f8d5c0 asks the library for the speed of the point at the moment of the report, and 0x00ea6840 prefers the speed kept
  from before to that one. If the report comes after the floor has pushed, the PC plays few or none of these sounds and ours plays too many.
- What settles both: one run of the PC game with `reports/ragdoll-pc/parapet.tape` that logs, at each call of 0x00ea65d0, `ContactNormal.Z`, the two
  `ContactVelocity.Z` and the last argument, which side is his.
- `OtherComponent` is empty and the level is not told of the contact (`SeqEvent_RigidBodyCollision`): the script reads neither, and a policeman
  born in play has no such event.
- With loose_new.flag the live channel mask applies to each part against loose bodies (0x00d46630, 0x00d46560). The two solvers exchange impulses once per tick. Contact sounds here still cover the level alone.
