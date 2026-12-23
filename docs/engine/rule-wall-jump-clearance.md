---
title: A wall jump checks headroom on the free side of the wall
kind: rule
scope: game
status: host-proven
commits: [e155b987]
files: [src/core/me_parkour.cpp, tests/unit/test_me_phase1_parity.cpp]
games: [Mirror's Edge]
---
## Problem
A jump off a wall run can lose all upward speed beside a thin wall in Flight.
The case that exposed it was `Escape_St1.StaticMeshActor_29`.

## Cause
The upward box sweep can start inside the wall. A hit on the back face
points the normal into the wall. The centre probe then looks for the wall
on the free side and the overlap consumes the clearance above the pawn.

## Change
For an immediate side hit, trace from the centre against the normal for
twice the horizontal extent. If that ray misses, reverse the normal.
Use the confirmed wall distance to move the clearance sweep sideways.

## Why it is safe
Only a vertical sweep upwards in movement states 4, 5 or 12 takes this path.
The centre trace still has to find a wall before the sweep can move.
The second box sweep retains the original extent and checks for a ceiling.

## Proof
Case 2b of `me_parkour_phase1a_natives_and_crouch_parity` supplies the
initial overlap and a missed probe, then puts the opposite wall 30 units
away. The final sweep has clear headroom and returns unblocked.

## Limits and reuse
This is a correction to the game's movement query. General collision
queries retain their existing handling of rays that start inside solids.
