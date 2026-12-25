---
title: A mesh particle wears the material that its module names
kind: rule
scope: engine
status: proposed
commits: [SHA]
files: [src/core/particle_source.h, src/host/particle_cook.cpp, tools/me_cook_particles.cpp]
games: [Mirror's Edge]
---
## Problem
Steam shafts, bullet tracers and other mesh particles had the material of the mesh file, often a plain grey one.

## Cause
The cook read the material of the mesh and never `ParticleModuleMeshMaterial`.

## Change
For each part of the mesh, in this order: the material of the level when `bOverrideMaterial` is set, the one that an enabled
`ParticleModuleMeshMaterial` names for this part, the one of the mesh.

## Why it is safe
An emitter without the module gets what it had.

## Proof
RESULTS

## Limits and reuse
Only the first part of a mesh is drawn. How many meshes have a second one is not counted.
