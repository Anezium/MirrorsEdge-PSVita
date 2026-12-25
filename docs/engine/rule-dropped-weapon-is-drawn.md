---
title: A dropped weapon is drawn where its body lies
kind: rule
scope: engine
status: host-proven
commits: [491316b5]
files: [src/vita/me_characters.cpp, src/vita/me_characters.h, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/scene_app.cpp, src/core/me_rigid_body.h]
games: [Mirror's Edge]
---
## Problem
She threw a weapon away and it was gone. The weapon of a dead policeman was gone too. Both were in the game: they fell, lay
on the ground and could be taken again.

## Cause
The renderer looked for a weapon only in the hand of a body it draws (`MeWeaponPose::capture`). A dropped weapon is an actor of its
own, a `TdPickup`, and no code drew one.

What the PC does, READ in the scripts:
- `TdWeapon.DropFromEx` makes a `TdPickup` and gives it a copy of `DroppedPickupMesh`, the mesh that others see in a hand. The copy
  keeps the flags of its template (`rule-new-with-a-template.md`).
- It stays 1,000 seconds (`TimeThrownWeaponStaysInWorld`). In the last second, or 0.1 s after the throw when it has no rounds left, it
  goes to the state `FadeOut`. There it goes as soon as nobody has seen it for 0.1 s (`LastRenderTime`).
- It is never red. `TdWeapon.InitLOIMtrlInstances` colours the mesh in the hand only.

## Change
1. `me_dropped_weapons` lists the pickups that have a body and are in the picture, the nearest first, and sets their
   `LastRenderTime`. Before, an empty weapon went even while she looked at it.
2. The nearest four, up to 12,000 units away, get a row. These are the last rows of the policemen's weapons, which fill theirs from the first and
   come before them. No new memory.
3. A row keeps its weapon while it is chosen. The vertices are made again only when the weapon moves or changes its level of detail.
4. The light is read when it leaves the hand and again when it rests.
5. In the prologue there is one row more, for one weapon, of the only mesh there.

`dropped_weapons_off.flag` (host: `ME_DROPPED_WEAPONS_OFF`) draws none, as before. The log prints `ME dropped_weapons_off=`.

## Why it is safe
- A frame without a dropped weapon costs one test of a size.
- The rows of the policemen and of her own weapon are filled before, as they were.
- What moves the weapon, what touches it and who may take it did not change. Only `LastRenderTime` is new for the scripts.

## Proof
MEASURED on the host. The PC has no record of a pickup, so the place and the time are compared with our own body and with the scripts:
- `me_flight_a_dropped_weapon_is_drawn`, the shotgun thrown away at Elev_R1-St1: drawn on every tick from her hand to the ground,
  still after 65 ticks, lowest point 2.05 units under the floor line of her cylinder. At rest it is not skinned again, and its light was read twice. Behind her
  it has no row; when she looks again nothing is skinned. Empty, it stays 60 ticks while she looks at it, and goes within five
  when nothing draws it.
- `me_weapon_visual_sp00_disarm_and_fire`, the pistol of the course: drawn for 80 ticks, lowest point 1.67 units over the floor.
- Wrong program: with `ME_DROPPED_WEAPONS_OFF=1` both are red (6 checks and 1 check).
- 40 cases of weapons, disarms, grenades, officers and the course pass, none skipped.

Cost, instructions MEASURED on the host, time COMPUTED for the console with 6.9 ms for a million:
- 9,700 for each weapon in the picture on the game thread, 0.07 ms. Four: 0.27 ms.
- 88,000 more to skin the 3,593 vertices of the shotgun, 0.6 ms on the threads of the skin, only while it moves (about two seconds) or
  changes its level of detail. At rest nothing.
- One more draw call for each. The time of the GPU was not measured.

## Limits and reuse
- No body of ours casts a shadow, so a dropped weapon has none either. The PC gives it one.
- Four at a time. With eight armed policemen in the picture there is no row left for a dropped weapon.
- A pickup without a body is not drawn. Every weapon of the game names a physics asset, so each one has a body.
- The fall was not compared with the PC: there is no record of a pickup (`rule-grenade-and-dropped-weapon-body.md`).
