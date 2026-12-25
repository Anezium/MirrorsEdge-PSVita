---
title: Light people with the lamps of the levels around them
kind: rule
scope: engine
status: proposed
commits: [65028481, 5c9aa2b7, 0bbae5d6, c17fbdd3, a5d07aff, 31bd026f5, 07b6e29ae]
files: [src/core/character_light.h, src/core/character_light.cpp, src/core/level_collision.cpp, src/vita/npc_light.cpp, src/vita/me_sp01_vita.cpp, src/vita/me_characters.cpp, src/vita/render.cpp, shaders/tex_char_v.cg, tests/unit/test_character_light.cpp]
games: [Mirror's Edge]
---
## Problem
Everybody had the light of a sunny roof, in an office and in a sewer too. A white vest shone in a dark street.

## Cause
The renderer had one constant light for all characters. The PC works it out. Read in the executable: a pawn has a `DynamicLightEnvironmentComponent`. It sums the lights of the loaded levels at one
point into second order spherical harmonics, one set per colour.

- A lamp counts when it is enabled, when its lighting channels meet those of the mesh, and when the point is inside its
  radius (0x00ff1490). `CompositeDynamic` of the lamp takes the place of `Dynamic`. A mesh that names no channel gets
  `Dynamic` when it is attached (0x00d321a0).
- Its strength is `(1 - d²/r²)^falloff`, times the square of the cone for a spot, times the sRGB colour and the brightness.
- A lamp that casts shadows asks one ray (0x00ff11e0). The sky asks none.
- Lamps that stand are summed every 0.3 s, give or take a fifth, for somebody in the picture, and every 4 s for the
  others. The light goes to the new sum in a straight line. Lamps that ride are summed in every tick (0x00ff58e0).
- The bounce adds a share of the light from the opposite side (0x00ff4b60): .2 for a pawn, .1 for the arms of the player.
- After the bounce comes `AmbientGlow`, the same from every side (0x00ff52fb). It is 0 by default. The maps set it on
  210 actors: 138 `InterpActor`, 64 `SkeletalMeshActor` and 8 `KActor`, up to a full 1.0 in the Mall.
- The result is drawn as one lamp in the main direction plus the rest (0x00ff4690).

## Change
`CharacterLights` keeps the live light components of the loaded levels and does this sum. There is no cook and no file:
the lamps are objects of the levels already, so a scene that switches, fades, colours, widens or moves one is followed.

The vertex program shows `ambient + lamp * max(floor, n.direction)`. The rest of the light gives its mean to `ambient`
and its slope along the lamp to `lamp`. With `floor` -1 the same program shows the constant light of before.

A ray outdoors is long and dear. So:

- one piece of a ray in a tick for the lamps that stand, over everybody, and one for those that ride. The pieces of a ray
  end at 1,500, 6,000 and 24,000 units and at the lamp. What was in the way last is asked first. A sum may take some
  ticks, and who waits longest goes first
- lamps that ride are in a list of their own, because only they are asked in every tick
- a thing that leaves the picture keeps its light for 60 s, so it needs no whole sum in one tick when it comes back
- somebody who has moved less than 10 units keeps his answers for 2 s
- the collision world remembers what was in the way last for each lamp of each person, in a table of its own
- people outside of the picture are summed too, so that their light is ready when they come in

It is OFF. `level_light.flag` on the console and `ME_LEVEL_LIGHT` on the host switch it on. The first comparison with a
picture of the PC (guard in the last room of chapter 1, camera known) shows guards darker than on the PC: white glove 202
208 217 there, 87 96 105 with the lamps alone, 131 134 142 with the constant light. The materials of the guards and of the
arms and legs of the player add a light of their own, which is not written yet, and which explains only a part of it.

## Why it is safe
The light reads the game and writes nothing into it. It has no part in the random numbers of the game.

## Proof
- `character_light_sphere_has_the_numbers_of_the_pc`: the sphere against its closed form.
- `character_light_of_today_is_the_same_in_the_new_program`: the constant light, 2,000 random sides of a body.
- `character_light_follows_the_lamps_of_a_level`: each lamp of three real levels is switched, faded, coloured, widened and
  moved, and the sum follows.
- `character_light_asks_a_long_ray_in_pieces`: something in the way of the sun at eleven distances is found, the free
  pieces lie end to end, and one piece in a tick is the most.
- `character_light_spreads_its_rays_over_the_ticks`: at most two rays in a tick, and the same light in the end as the sum
  at once.

The places of all actors are equal with and without the light on all 17,429 ticks of the Flight route.

## Limits and reuse
- The numbers are read in the executable. No recording of the PC has been compared yet.
- The volumes of a light (`bUseVolumes`, 0x00ed9170) are not asked. About 8 lights of the campaign have some.
- The ray passes through people. On the PC a guard can stand in the light of another.
- The point is the place of the actor, not the centre of its bounds.
- A mesh whose light environment is off meets the lamps by their own channels. The PC lights it per pixel, here it is lit
  like the others.
- The program has one lamp and one ambient colour. The curvature of the rest is lost.
- The crowd keeps the constant light.
- The shadow that a light environment throws on the floor is not drawn.
