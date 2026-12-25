---
title: Smoke, steam and flying paper are moved by a fluid, in steps of at most 0.02 s
kind: rule
scope: engine
status: proposed
commits: []
files: []
games: [Mirror's Edge]
---
## Problem
Ours moves the particles of `TypeDataPhysX` and `TypeDataMeshPhysX` like plain sprites. At 30 ticks a second they go 1.67
times too far each tick, live too short, do not slow down, and no wind funnel turns them.

## Cause
On the PC a PhysX fluid moves them, also with PhysX off, then in software. READ in the PC program and in the packages:
- The step of the fluid is `PhysicsTimings.CompartmentTimingFluid` of the class `WorldInfo`: `TimeStep` .02, `MaxSubSteps` 1, not
  fixed. So a tick of 1/30 s moves the fluid by .02 s only. A tick of 1/60 s moves it by its whole length.
- 0x00e86690 fills the fluid from the `PhysXParticleSystem` of the emitter: `ExternalAcceleration`, `Damping`, `bDisableGravity`,
  `MaxMotionDistance`, restitution and friction for static shapes, `SimulationMethod`. The gravity of the scene is that of the world, -800.
- 0x00e84a50 asks each force field for a push at each particle of a packet that touches the box of the field, and adds them
  up. The place and the speed go in with a factor of 50, so in world units. The push comes out with a factor of 1, and
  0x00e82e30 hands it over with the kind 5 of `NxForceMode`, an acceleration. The units of the fluid are metres, 50 world units
  each. So a push of 1 is 50 world units per second squared.

The rule, fitted to tapes of the PC with PhysX off. They have 30 ticks a second. h is the smaller of the tick and .02 s.

    birth: speed = the speed that the modules gave
    each later tick: place += speed * h
                     speed = (speed + (gravity + ExternalAcceleration) * h) * (1 - Damping * h)
    age += h / life

## Change
None yet. Planned, each with its own switch: the step and the two accelerations with the damping, then the push of the funnels with
`MeForceField::push` of me/force-fields, then the walls if a picture asks for them.

## Why it is safe
Nothing is changed yet. With each switch off the particles have to give the same bytes as before.

## Proof
MEASURED on the tapes. The age of every row is a whole number of steps of .02. The step of the place, compared with this rule:

| Effect | Damping, sum of the accelerations | Rows | Median error | Largest |
|---|---|---|---|---|
| `PX_Smoke_SP01_VentHeliSmoke_01` | 0, +10 | 30 | .0009 | .0023 |
| `PX_SteamSmoke_Sp05_Mall_Mall_Creep_01` | .25, -25 | 10 | .0015 | .0027 |
| `PX_FlyingTrash_Sp04_FanP_Air_01` | .01, -40 | 2 | .0009 | .0009 |

A place of the tape is a float of about 40,000, so .004 is its last digit there. With the acceleration one step earlier the
errors are three to eighteen times as large. The two orders of push and damping differ by less than the tape can show.

`PX_Smoke_SP04_VentHeliSmoke_02` does not follow the rule: along y it stands still and along x it is held back. It has the
same fluid values but for `MaxMotionDistance`, so these are walls or that limit. Not looked at.

## Limits and reuse
- How births, the clock of the emitter and the modules over life use the shorter step was not looked at. The module calls in the
  tapes get .02 too.
- `ESM_SPH`: particles push each other. The first effect of the table uses it, with few particles, and nothing of it shows. A dense
  cloud was not measured.
- No tape has a funnel. The strength of its push is read, not measured.
- At 60 ticks a second the PC moves the same smoke 1.67 times as fast as at 30.
- The three programs that made the numbers: fl.py, fl5.py and pxs.py in the work folder of the lane. They become a test with the change.
