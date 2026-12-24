---
title: A thrown grenade and a dropped weapon are moved by one rigid body
kind: rule
scope: engine
status: host-proven
commits: [3c6cb2e3, 7ceece6c, 4b395524, b9589a8a, 8dd1ddc8, d5c47809, 42a52a32, 423731ed, 9d0c57e8, b803766e, 213fbf4b]
files: [src/core/me_rigid_body.cpp, src/core/me_rigid_body.h, src/core/natives_engine.cpp, src/core/world.cpp, tests/unit/test_me_sp01_vita.cpp]
games: [Mirror's Edge]
---
## Problem
A grenade thrown by a policeman went off in his hand. A dropped weapon hung in the air, at the height of the hand.

## Cause
On the PC the physics library moves both (`PHYS_RigidBody`, number 10). `SetRBLinearVelocity`, `SetRBAngularVelocity` and
`SetRBRotation` did nothing in ours, and no code moved an actor of physics 10 that is not a pawn.

## Change
1. `MeRigidBodies` holds one body for each such actor: shapes, centre of mass, inertia, speed, spin. The scene steps once a frame, after
   the actors, in steps of at most 0.02 s. The body meets the level through two rays of our own collision: down, and along its speed.
2. A pickup shows the place of the frame before, a grenade that of the frame: they tick before and after the scene on the PC.
3. `RigidBodyIsAwake` answers no when the body rests, which lets the script of the pickup go on.
4. `Controller.CanSeeByPoints` (0x00FA52A0) asks the sight radius and the field of view. The flashbang uses it to know who looks at it. Its ray is
   the one of the PC: the pawn asks, with the flags 0x22286, so a volume that stops other traces only does not hide her (`me_can_see_by_points`).
5. `PrimitiveComponent.AddRadialImpulse` (0x00D45C80) and `StaticMeshComponent.DisableRBCollisionWithSMC` (0x00D437E0) exist. A blast
   that reached a prop stopped the script of the prop.

6. A weapon whose physics asset is not on the console gets the box of its drawn mesh. A shape deeper in the ground than its skin (0.025 m) is
   pushed out by a fifth of the rest at each step, but not in the step of a bounce (9d0c57e8, not read on the PC).
7. A blast skips a component with `bIgnoreRadialImpulse`, and the length of its way is taken in double, as the PC does (213fbf4b).

The same work was done on two branches, and both came into the game. d5c47809 is the first form of 3c6cb2e3, 9d0c57e8 of 4b395524, b803766e of
b9589a8a, 213fbf4b of 8dd1ddc8. 42a52a32 and 423731ed are the sight of 7ceece6c: before it, `CanSeeByPoints` was one ray, and a man saw a point at
any distance and behind his back.

## Why it is safe
- `drives()` names the two classes that move: `TdProj_Grenade` and `TdPickup`. Any other actor stays as it was.
- A level without such a body costs one test a frame, a body at rest one more.
- COMPUTED: a moving body at 30 frames a second asks 4 rays a frame. The time on the console was not measured.

## Proof
| | Old | New |
|---|---|---|
| Grenade of a policeman, distance from the hand to the blast | 0 | 256 units |
| Life left at the blast (PC, two recordings: 9.2333 s) | 9.233 s | 9.233 s |
| A blast on the prop of chapter 1 | the script stops | it ends |
| 0x00FA52A0, 4,000 inputs | not compared | same bits |
| 0x00FA52A0 past a `TdAIBlockingVolume`, whose own rule 0x0122CCB0 runs on the PC, 4,000 inputs | 2,772 other answers | same bits |
| the same past a `TdAIPawnBlockingVolume` (0x0122D1B0) | 1,684 other answers | same bits |
| 0x00D45C80, 4,000 inputs | missing | same bits |

- Two grenades recorded on the PC. The first is within 0.001 unit for its 21 ticks, bounce included. The second is within 0.001 until its
  bounce, then up to 0.573 off at the blast.
- The dropped shotgun rests on the ground after 43 ticks, and she picks it up.
- Cases of the player, against the branch below: 324 cases, none changed, 16 red with both. The two new ones pass.

## Limits and reuse
- The second grenade loses a little more speed in its bounce on the PC. Cause unknown.
- The packages of the weapons are not on the console, so a dropped weapon has the box of its drawn mesh instead of its own shapes. Its
  fall was not compared with the PC. The second body of the Minimi is left out.
- A body meets the level alone: no other body, no pawn.
- GUESS: the sound of a bounce is asked above 2 m/s. The PC compares a force with a threshold.
- A body has no mass, so `AddRadialImpulse` moves it only when it asks for a change of speed.
- A KActor still needs its shapes (`StaticMesh.BodySetup`), a mass, a wake by a touch, an impulse or a damage, its name in `drives()`, and a
  drawn mesh that follows it.
- The blast of a flashbang does not pass walls: `HurtRadius` takes `CollidingActors` (native 321), and the script then asks `CanSeeByPoints` or `LineOfSightTo`. Test `me_flight_a_flash_does_not_pass_a_wall`: 40 damage in view, 12 with her back turned, 0 behind a wall.
- `VisibleCollidingActors` (native 312) still has no sight test in ours. The flashbang does not use it.
