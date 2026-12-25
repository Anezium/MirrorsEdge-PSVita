---
title: Bind and load a weapon that only one zone exports
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [b1108e05, d1e38c39]
files: [src/core/animtree.cpp, src/core/animtree.h, src/core/me_sp01.cpp, src/core/me_sp01.h, src/vita/me_characters.cpp, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, tools/me_cook_characters.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
The officers of Flight E7 held an invisible shotgun, and nothing said so.

## Cause
Three separate faults hid the Remington 870:
- The cook wrote only the pistol and the rifle.
- The weapon class is in a startup package, but its mesh is an export of `Escape_St1_Spt`, a level of E7. At boot the
  linker makes an empty object for that import. The level arrives later with the real mesh, and the class default
  keeps the empty one. The spawned weapon had no skeleton, so no socket transform either.
- The renderer listed the weapon meshes once, at the first load of the cast.

## Change
- `animtree_loaded_mesh` returns the export that now stands for an empty import. The pose of a component puts it in
  that **instance** on its first use. The class default keeps the empty object: the unload of the level clears the
  instances, and the next visit works again.
- `retain_story_animations` keeps the native bytes of the weapon mesh of each AI factory that arrives. Without this,
  the package frees them before the renderer reads them.
- `load_weapons` runs at each zone change, between two renderers. It keeps the weapons of `kArmedTemplates`, adds
  those that the factories **of the zone to draw** equip, and frees the others. A weapon in the player's hands stays.
- A renderer that streams the levels lives through the whole chapter and gets the meshes once. `keep_weapons` then
  reads every `weapon-*.vsk` of the pack at the first load, and no row moves later. A weapon is known by its package and
  its export number, not by its object: the object goes away with its level, and another one can take its address.
- A visible weapon with no cooked mesh gives one `SP01 cast not drawn: ...: no cooked weapon` line.
- `me_cook_characters --bots` writes the shotgun with the two bodies of the same zone.
- For chapter 2 (Stormdrain) the same step knows two more templates: `AITemplate_SniperCop` (body `cop-gunner.vsk`, the
  name the renderer already looks for, and the Barrett M95) and `AITemplate_Assault_MP5K` (the body of the other assault
  officers, and the MP5K). A template it does not know still stops the cook.
- Asset names are compared without case. The sniper template says `SK_TKY_Cop_Swat_Sniper`, the package
  `SK_TKY_Cop_SWAT_Sniper`: with an exact comparison the body was missing.
- The lens of the M95 has no picture, only a reflection times 0.1. `me_scope_lens_map` writes one dark colour for it, the
  mean of that formula over the directions it can reflect.

## Why it is safe
An import that was resolved at boot takes the same path as before. A level kept in memory from the zone before is not
in the level list of the zone to draw, so it adds nothing. The weapon rows are sized on the rifle, which is larger.

## Proof
PC recording of 2026-12-22, GOG 41238: in 51 drawn poses, `LocalToWorld` of the shotgun over that of bone 55
(`RightWeapon`) of the officer is the identity within 0.003 units. The port gives the identity within 1e-6. With the PC
matrices the cooked mesh and the package mesh differ by less than 0.00001 units.

On PC the player can take it from behind (move 18, 58 ticks) and drop it with its five shells. With the same steps the
port takes it at the same tick.

- `me_flight_shotgun_is_in_the_hands_of_the_officer` checks the grip and the bones against the PC values.
- `me_flight_player_takes_and_drops_the_shotgun` checks the hands of the player, then the pickup.
- `me_flight_shotgun_is_in_memory_only_in_its_zone` goes E6, E7, E8, E7, E4 and counts the weapons.
- `me_flight_player_carries_the_shotgun_from_the_avenue_to_plaza` takes it in E7 and walks into volume 2216. The level of
  the mesh leaves, and the shotgun is held and drawn at every tick, with its five shells and its texture. The test is
  red when `load_weapons` forgets the weapon in her hands.
- `me_flight_weapons_keep_their_rows_for_one_renderer` reads the weapons in E6, goes to E7, E8, E7 and E4, and finds the
  same rows each time. In E7 the officer holds the shotgun that was read before its level. Without `keep_weapons` four
  of its checks fail.
- `flight.route` with streamed levels (1,024 units a slice, be098cbb): the shotgun is drawn on its 509 frames, and no
  visible character is missing.
- `me_flight_weapon_without_a_cooked_mesh_is_reported` expects the line for the FN Minimi.

- Chapter 2, 2026-12-25: 4 enemy bodies and 5 weapons come out of its 11 zones. The M95 has 5,889 vertices and the MP5K
  4,640, less than the rifle (6,425), so the weapon rows do not grow. The Edge and Flight files made by this tool and by
  the one before are the same bytes. Nobody has seen the sniper on the console yet.

## Limits and reuse
With streaming, the shotgun is in memory in every zone: 148 KB of vertices with its lighter mesh, 23 KB of indices and
175 KB of texture. These are sizes of the data, not a measure on the console.

1. **The FN Minimi of the helicopter gunner** is not cooked. Its line is expected when a gunner is in view.
   `tools/perf_check.py` has this exact line in `KNOWN`: it prints it with the reason, and any other undrawn actor or
   weapon is still red. Its mesh is exported at startup, so it needs no binding. What is missing:
   - The cook: 10,748 vertices, one more mesh and its texture.
   - Row space. The nine weapon rows have two streams of the size of the largest weapon (the rifle, 6,425 vertices,
     24 B each). With the Minimi they grow by (10,748 - 6,425) x 24 x 9 x 2 = 1.87 MB **in every zone**. A row of its own
     for the gunner, or a smaller mesh, avoids that cost.
   - A figure of the free memory on the console, before the choice.
2. **Dropped weapons.** A dropped weapon is a `TdPickup`. The PC draws it. The renderer has no row for any pickup,
   whatever the weapon, and no line says so.
3. **Effects of the shotgun.** The muzzle flash, the ejected shell and the tracer of the class defaults of the shotgun
   are empty imports too, like those of the FN SCAR-L. They are not bound.
