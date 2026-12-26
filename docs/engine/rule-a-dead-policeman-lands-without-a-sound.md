---
title: A dead policeman lands without a sound, as on the PC
kind: rule
scope: engine
status: host-proven
commits: [000ac1cc]
files: [src/core/me_ragdoll.cpp, src/core/me_ragdoll.h, src/core/me_rigid_body.cpp, src/core/me_rigid_body.h, src/core/animtree.cpp, src/core/natives_engine.cpp, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
The figure of a dead policeman told nobody what it touched. Its script has three landing sounds, so a first version played them. The PC does not.

## Cause
`Dying.BeginState` of the policeman asks for the contacts of his body (`SetNotifyRigidBodyCollision`, 0x00d46990) from 150 units a second on, and
`Dying.RigidBodyCollision` chooses a sound by `ContactVelocity[1].Z`. The first version took the policeman for side 1, a guess. He is side 0, and
side 1 is the ground, which does not move. The fault is in the game's own script, and we keep it.

## Change
READ in the PC executable 58de3df2 and in the script:
- The script takes the first contact: a normal with |Z| over .5 and `ContactVelocity[1].Z` under -500, -300 or -200 give `BodyFallHard`,
  `BodyFallMedium` or `BodyFallSoft`, at the place of the body.
- 0x00f8d5c0 fills `ContactInfos` with the place, the normal and the speed of the two sides at that place. 0x00ea65d0 hands the list on without a
  swap and tells the script beside it which side is his; the script does not look. 0x00ea6840 compares the threshold with the speed that the body
  of the first bone kept from the tick before, for a contact of any part.

`MeRagdoll` keeps the contacts of a tick, one for each part, support and step, when the component asks for them. `me_tell_fallen` tells them after
the tick of the body, with the figure as side 0 and the ground as side 1. `me_tell_components` fills the third argument of the event.

`RigidBodyIsAwake` answers for a figure that fell, with `loose_new` on.

## Why it is safe
- A figure whose component does not ask keeps nothing.
- The scripts of the bag, the pickup and the grenade do not read `ContactInfos`: a loose body still gives the two components only.

## Proof
- MEASURED on the PC, one fall, `reports/ragdoll-pc/parapet-landing.tsv`: in all 8 contacts with the ground the policeman is side 0, with a speed of
  -181 to -346, and side 1 has a speed of 0. None of the three sounds is played.
- `me_sp01_bot_dead_body_lands_without_a_sound_as_on_the_pc` gives these 8 contacts to the script: no sound. With the two sides changed it plays 4,
  so the script and the ear of the test work. Then two falls in our scene: contacts that are fast enough, no sound.
- MEASURED on the host, on g21 127e41f68: green, 7 and 15 landings that are fast enough, no sound. With the two sides changed in `me_tell_fallen`
  the same case is red, 7 and 13 sounds.
- Not run on the console.

## Gain
The same silence as on the PC. A new sound here would be a difference.

## Limits and reuse
- `OtherComponent` is empty and the level is not told of the contact (`SeqEvent_RigidBodyCollision`): the script reads neither, and a policeman
  born in play has no such event.
- With `loose_new.flag` the live channel mask applies to each part against boxes, grenades and dropped weapons (0x00d46630, 0x00d46560).
  The two solvers exchange impulses once per tick. The landing script still receives only contacts with the level.
  In the PC recording the policeman is side 1 against his weapon and all 9 contacts were silent. Any future report of those
  contacts must keep that order because a hard contact with a flat normal on the other side would be heard.
