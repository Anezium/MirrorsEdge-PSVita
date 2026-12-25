---
title: A loose prop of a level has a body, asleep until something asks
kind: rule
scope: engine
status: host-proven
commits: [d48ad23f]
files: [src/core/me_rigid_body.cpp, src/core/me_rigid_body.h, src/core/natives_engine.cpp, src/core/kismet.cpp, src/core/world.cpp, src/vita/me_main.cpp, tests/unit/me_one_map.h, tests/unit/test_me_loose_bodies.cpp, tools/pc_function_bench/cases_bodies.py, tools/pc_function_bench/host_bodies.cpp]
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
   A prop that hangs on an `RB_ConstraintActor` gets none, because joints are not simulated and it would fall.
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

Switch: `ME_LOOSE_OLD=1`, on the console the file `loose_old.flag`, gives the behaviour before.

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
| `me_loose_prop_a_factory_throws_a_rat` | the second rat starts at (2141.4, -21318.5, -5352) with (400, -100, -200) and rests 106 units further after 30 ticks |

Ten wrong programs, one fault each, turned a unit case or a bench case red. 35 cases that touch grenades, dropped weapons, the door, the rat and the
factories pass. Two of them were red first: `KActor.Reset`, which a checkpoint calls, turned the sleeping door by one unit of rotation.

Whole chapters played by the host with the switch off and on, one program, one seed:

| Chapter | Ticks | Result |
|---|---|---|
| Edge | 9,169 | state, skin and aircraft the same |
| Flight | 16,316 | state, skin and aircraft the same |
| Jacknife | 30,599 | skin and aircraft the same; the state differs from tick 11,036, when the factory makes the rat (one actor more). Place of the player the same in every row |

Both Jacknife runs stop at `jk_lastjump` at the same tick, as the run of the merge lane without this change does.

Not run: the full unit suite, the check modes, the link for the Vita, the console.

## Limits and reuse
- A body meets the level alone: no other body, no pawn. The PC has no push by a pawn either.
- `RB_RadialForceActor` and `RB_CylindricalForceActor` do nothing.
- The material of a contact is that of the component or of its mesh. Of the two sounds of a prop the first plays first, then they take turns.
- The rat is one stiff box, as in the sheet of the grenade.
- The rat of chapter 2 exists in the world, but the cook of the characters of chapter 2 holds no `SK_Rat` (that of chapter 1 does). It is
  probably not drawn on the console until the cook adds the mesh of a factory. Not looked at on a console.
- Which side of a contact the library calls the first is not known. It turns the sparks only.
