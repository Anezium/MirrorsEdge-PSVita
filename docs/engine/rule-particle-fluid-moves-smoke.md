---
title: Smoke, steam and flying paper are moved by a fluid, in steps of at most 0.02 s
kind: rule
scope: engine
status: proposed
commits: []
files: [src/core/particle_program.h, src/core/particle_program.cpp, src/core/particle_life.cpp, src/core/particle_visual.cpp, src/vita/scene_app.cpp, src/vita/me_main.cpp, tools/particle_cost.h, tests/unit/test_particle_visual.cpp, tests/unit/test_particle_tape.cpp]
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
    if |speed| * h > MaxMotionDistance: speed is cut to that way (0x00e86690: motionLimitMultiplier). A birth is not cut
    age += h / life

## Change
`Lod::fluid` holds the pull and the damping of the `PhysXParticleSystem`. Three parts, each with a switch (`ME_FLUID_OFF="clock move
push"` on the host, `no_fluid_clock.flag`, `no_fluid_move.flag`, `no_fluid_push.flag` on the console):
- clock: the emitter gets the smaller of the tick and .02 s for all: its clock, births, age and modules. `fluid_steps`, 1, is the
  number of such steps in a tick.
- move: `Fluid::move`, before the modules see the particles. A new particle waits for the next step.
- push: `VisualSimulator::pushed_by` takes the list of `MeForceFields`, `push_at` asks `MeForceField::push` for each particle in the
  box of a field and multiplies the sum by 50.

An effect that comes back into sight catches up in steps of .1 s. Levels of other games have no `fluid`.

## Why it is safe
RESULTS

## Proof
`particle_tape_fluid_moves_as_on_the_pc` compares the last step of each particle on the tapes, with the values of the packages.
MEASURED on the tapes. The age of every row is a whole number of steps of .02. The step of the place, compared with this rule:

| Effect | Damping, sum of the accelerations | Rows | Median error | Largest |
|---|---|---|---|---|
| `PX_Smoke_SP01_VentHeliSmoke_01` | 0, +10 | 30 | .0009 | .0023 |
| `PX_SteamSmoke_Sp05_Mall_Mall_Creep_01` | .25, -25 | 10 | .0015 | .0027 |
| `PX_FlyingTrash_Sp04_FanP_Air_01` | .01, -40 | 2 | .0009 | .0009 |

A place of the tape is a float of about 40,000, so .004 is its last digit there. With the acceleration one step earlier the
errors are three to eighteen times as large. The two orders of push and damping differ by less than the tape can show.

`PX_Smoke_SP04_VentHeliSmoke_02` has a `MaxMotionDistance` of 4. MEASURED: from its second step on, every step of the tape is 4.000
long; the first is 7.155, its speed at the birth times .02. It also slides along the walls of its duct, which ours does not know, so
for this effect the length of a step is compared and not its direction.

## Limits and reuse
- The births use the short step too, so the number of particles alive stays the rate times the life. MEASURED: `VentHeliSmoke_01` has a
  rate of 50 and gets one particle in each tick of 1/30 s.
- None of the 759 PhysX levels of the packages has a module that changes the speed after the birth (READ), so what the PC does with
  one is not known.
- Particles do not meet walls or the floor. Debris falls through. The turning of a `MeshPhysX` piece by the fluid (`PhysXRotationMethod`,
  `FluidRotationCoefficient`) is not done either.
- `ESM_SPH`: particles push each other. The first effect of the table uses it, with few particles, and nothing of it shows. A dense
  cloud was not measured.
- No tape has a funnel. The strength of its push is read, not measured.
- At 60 ticks a second the PC moves the same smoke 1.67 times as fast as at 30.
