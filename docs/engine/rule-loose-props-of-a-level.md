---
title: A loose prop of a level has a body, asleep until something asks
kind: rule
scope: engine
status: host-proven
commits: [d48ad23f, ffd70beb, 90490be6, 0557910f]
files: [src/core/me_rigid_body.cpp, src/core/me_rigid_body.h, src/core/me_level_factories.h, src/core/natives_engine.cpp, src/core/kismet.cpp, src/core/world.cpp, src/vita/me_main.cpp, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, tools/me_cook_characters.cpp, tools/presence_check/loose_meshes.py, tests/unit/me_one_map.h, tests/unit/test_me_loose_bodies.cpp, tools/pc_function_bench/cases_bodies.py, tools/pc_function_bench/host_bodies.cpp]
games: [Mirror's Edge]
---
## Problem
A loose thing of a level moved after a blow or a barge only. `WakeRigidBody`, a blast that asks for a push, and the start flag of the level did
nothing. A touch told the script above 2 m/s, a number of ours, and never told the level. The second dead rat of chapter 2 did not exist: the level
makes it with `ActorFactoryPhysicsAsset`, which made nothing.

## Cause
The body of [the grenade](rule-grenade-and-dropped-weapon-body.md) knew two classes and one way in, `AddImpulse`.

## Change
1. **Who has a body.** Any actor with physics 10 that is not a pawn, made when something first asks: `WakeRigidBody` (so also `bWakeOnLevelStart`),
   `AddImpulse`, `AddRadialImpulse`, `FireImpulse`, `SetRBLinearVelocity`, `SetRBAngularVelocity`. A new body sleeps when its actor has no speed (0x00bd9c20).
   A prop that hangs on an `RB_ConstraintActor`, or on any class made from it such as `RB_BSJointActor`, gets none. Joints are not simulated, so it
   would wake and fall. It stays as the level placed it.
2. **What it costs.** The scene walks the list of the bodies that are awake. A body leaves the list when it rests, and an actor that leaves
   physics 10 or the world loses its body.
3. **A push and a change of speed.** `AddRadialImpulse` without `bVelChange` is divided by the mass (mode 1 of the library), with it is not (mode 2).
4. **A touch** (0x00ea6840, called for each contact after the scene by 0x00ac1b00). The speed of each side is the one its actor kept
   (`PreviousVelocity`, the scene before the last), or that of the point of contact when it kept none. What counts is the difference along the
   normal, not a force. The script hears it from `ScriptRigidBodyCollisionThreshold` on, never with a threshold of 0. The level hears it
   (`SeqEvent_RigidBodyCollision`, 0x00ea4670) above `MinCollisionVelocity`, with `ImpactVelocity` and `ImpactLocation`.
5. **Its sound** (0x00ea8a10). A `KActor` is heard when the speed along the normal, or 70 times the spin when that is more, passes the
   `ImpactThreshold` of its material, and `ImpactReFireDelay` is over. A slide has its own limits, and ends in the first tick without one (0x00ea44c0).
6. **The factory** (0x00ee2390): mesh, asset, scale and flags of the factory, `Velocity` = `InitialVelocity`, awake if `bStartAwake`.
7. **Whom a blast reaches.** `FireImpulse` (0x00d4a100) asks the collision tree (0x0102d620), so an actor or a component that does not collide feels
   nothing. A thrown grenade and a dropped weapon stand in the tree and are thrown as well.
8. **The picture.** A `KAsset` is drawn in the rows of the small animated bodies, with their light and their limits of distance and count. One that is
   placed is known by its level and number, one that a factory makes by its mesh, because it has no number. `me_level_factories` lists what the actions
   of a level can create. The cook of the characters writes a row of the type `factory` in `cast.list` for each skeletal mesh of that list.

Switch: the behaviour before is the default until the console has given a figure for the cost of the bodies. `ME_LOOSE_NEW=1`, on the console the file
`loose_new.flag`, gives every loose prop its body. The console writes `ME loose_new=0` or `1` in its log. A case that needs the bodies asks for them itself.

## Why it is safe
- A level where nothing asks has no body, and the scene returns at its first test.
- The pile of the storm drain stays as it was: `SetPhysics` wakes no body here, it does on the PC. That needs body against body. The numbers are in
  [the list of differences](../KNOWN_DIVERGENCES.md).
- The actors of the group `PhysXOnly` stay shut down by their script.

## Proof
Bench, 0x00d45c80 and 0x00ea6840 on 4,000 inputs: same bits. 0x00ea8a10: every decision, flag, time and number told to the sound and the sparks is
the same. The place of the sparks is at most 0.07 unit off and their turn 0.3 degree, because ours turns with a quaternion and the PC with a matrix.

| Unit case (real levels, a floor of the test) | What it holds |
|---|---|
| `me_loose_prop_asleep_costs_nothing` | the office door: no body at first; awake it falls 105 units and rests after 141 ticks; then no ray and an empty list; a checkpoint puts it back to the last unit; `SetPhysics` ends its body |
| `me_loose_prop_a_blast_asks_the_mass` | 10 m/s as a change of speed, 3.109 as a push on 3.217 of mass |
| `me_loose_prop_tells_its_level_how_fast_it_hits` | the level hears the first touch of the fall, not with 5,000 asked, and not at exactly the speed asked |
| `me_loose_prop_on_a_joint_stays` | the crane hook of chapter 3 keeps still, three boxes beside it move |
| `me_loose_prop_a_blast_of_the_level_reaches_a_grenade` | 3 m/s at 150 units, nothing beyond the radius, nothing when the grenade is out of the tree |
| `me_loose_prop_a_factory_throws_a_rat` | the second rat starts at (2141.4, -21318.5, -5352) with (400, -100, -200) and rests 106 units further after 30 ticks |

Two cases with the whole game ask the draw rows of the console code. `me_flight_two_blasts_throw_the_dead_rat` finds the placed rat in 110 of 110
ticks, `me_loose_prop_what_a_factory_makes_is_drawn` the made one of chapter 2 in 90 of 90, with 983 vertices. A picture of the second one on the
grating of the storm drain was looked at.

`loose_meshes.py` was red for Flight and for chapter 2 with the characters cooked before, one mesh each, and is green with the new ones. The cook adds one row to
`cast.list` in each chapter and no file. Of chapter 1 every other file stayed the same.

Fourteen wrong programs, one fault each, turned a unit case or a bench case red. 35 cases that touch grenades, dropped weapons, the door, the rat and the
factories pass. Two of them were red first: `KActor.Reset`, which a checkpoint calls, turned the sleeping door by one unit of rotation.

Whole chapters played by the host with the switch off and on, one program, one seed:

| Chapter | Ticks | Result |
|---|---|---|
| Edge | 9,169 | state, skin and aircraft the same |
| Flight | 16,316 | state, skin and aircraft the same |
| Jacknife | 30,599 | skin and aircraft the same; the state differs from tick 11,036, when the factory makes the rat (one actor more). Place of the player the same in every row |

Both Jacknife runs play every step of the route. They end red for one death that the route does not plan, a jump of the route itself, as the run of
the merge lane without this change does.

On the final code, all MEASURED on the host:

- Full suite not run. It was stopped at 892 of 2,413 cases by the load rule of the Mac: 773 pass, 95 skip, 24 are not in this program, none fails.
  Two had no result, because the stop cut them.
- Touched cases, 79: 74 pass and 5 skip. Those 5 only write input files for the PC bench and need its folders.
- Vita: touched objects compile with the timed player off and on, not linked.
- `amr_w1_health_tests`, `amr_audio_level_tests` and `amr_particle_cook_tests` need the data of the other game: not checked.
- The three chapters above were played before the last two commits. The same routes with every `ME_CHECK_` mode on the final code: not run yet.
- Not run on the console.

## Limits and reuse
- A body meets the level alone: no other body, no pawn. The PC has no push by a pawn either.
- The two force fields push the bodies in them: [their sheet](rule-force-fields-push-loose-bodies.md).
- One joint of a level exists in all 641 packages: the `RB_BSJointActor` 7654 of `Cranes_Plaza_Spt`, chapter 3, between the crane hook (`KActor` 3761)
  and the world (READ). The other 166 joints belong to physics assets, the bodies of figures and animals. The PC wakes the hook with the level. Here it
  keeps still until the joint (0x00dc3ac0) exists. That loses little:
  - It hangs 1,040 units straight below the joint. The centre of the hull of its mesh is .38 unit off that line, so by its own weight it leans
    .02 degree and moves about .4 unit (COMPUTED).
  - She cannot push it, `BlockNonZeroExtent` and `BlockRigidBody` are off. No force field of chapter 3 reaches it. The impulse actor 7671 stands 82 units
    away, but nothing in the package fires it (READ).
  - A bullet can still move it on the PC, free to 15 degrees. Nobody has recorded it there.
- The material of a contact is that of the component or of its mesh. Of the two sounds of a prop the first plays first, then they take turns. The turn is one for all props together, as on the PC (one byte, 0x01f67254).
- The rat is one stiff box, as in the sheet of the grenade.
- The mesh of a factory costs no memory in chapters 1 and 2: the rat was already in the cook of both. The third rat, made in `Subway_MoPu_Spt` of
  chapter 4, goes the same way and nobody has looked at it yet.
- A made actor whose mesh the cook does not know is reported by `Sp01VitaCharacters::undrawn`, like any other.
- `loose_meshes.py` runs for Flight in the recipe. For another chapter the recipe of that chapter has to call it.
- Which side of a contact the library calls the first is not known. It turns the sparks only.
