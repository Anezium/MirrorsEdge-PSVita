---
title: Advance streamed levels after sequence visits
kind: rule
scope: engine
status: proposed
commits: []
files: [src/core/streaming.cpp, src/core/streaming.h, src/core/world.cpp, src/core/kismet.cpp]
games: [Mirror's Edge]
---
## Problem
A group of levels can disappear before the next sequence visit, making a successor run too early.

## Cause
The synchronous path applies all hide and drop pairs before the actor walk and polls membership without a completion counter.

## Change
Opt in with a nonzero work allowance. Replan in descriptor order after the world tick. Separate hide from clear, then arm a shared counter on the first ready unload visit. Dispatch a completed streaming action's own output before leaving the tick.

## Why it is safe
A clear runs with the actor and sequence walks closed. Only unload visits consume the five counts. The zero setting keeps the previous order. Checkpoint setup and explicit drains remain synchronous.

## Proof
The [PC traces](../ME_FLIGHT_PC_ORDER.md) show one tick from hide to ordinary clear, eleven ticks between consecutive hides, then five visits from arming through completion. See streaming_departures_follow_descriptor_visits and the staged lift replay.

## Gain
Host evidence is for ordering. Vita timing is pending.

## Limits and reuse
Use only with profiles that share the observed cadence. A single clear retains the full existing collection call. The traces do not establish two simultaneous unload actions.
