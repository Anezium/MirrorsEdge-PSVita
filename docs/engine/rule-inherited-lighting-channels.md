---
title: A lighting channel that is not written comes from the class
kind: rule
scope: engine
status: host-proven
commits: [3a3f2750]
files: [src/core/instance.cpp]
games: [Mirror's Edge]
---
## Problem
Security cameras, police cars and lift buttons came out black in the shade: no sky light reached them.

## Cause
A package stores only the fields of a struct that differ from the class or the archetype. Our loader first reset the
struct to the defaults of its type, then read the fields. The sky light of Flight writes `BSP`, `Static` and
`Dynamic` = false and nothing else. On the PC it keeps `CompositeDynamic` = true from `LightComponent`, the channel that
lights a moving mesh. In our copy that field became false.

## Change
`keeps_inherited_fields()` in the loader names the structs that are read over the inherited value. Lighting channels join
the particle spawn rates, which had the same defect (5056ad3c).

## Why it is safe
Only lights, meshes and particles hold this struct. In our runtime nothing reads it but the copy to spawned particles.

## Proof
Unit test `instance_lighting_channels_keep_the_channels_of_the_class`. PC captures of three cameras, a police car and
three shutters: black before, with the shade of the PC after.

## Limits and reuse
The rule of the original engine holds for every struct that is not `immutable`. We apply it by name because the whole
runtime was tuned with the reset. A wrong default in a struct with few written fields is a reason to look here.
