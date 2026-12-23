---
title: A hard-attached pawn that blocks actors moves as any other rider
kind: rule
scope: engine
status: proposed
commits: []
files: [src/core/matinee.cpp, src/core/kismet.cpp, tests/unit/test_matinee.cpp]
games: [Mirror's Edge]
---
## Problem
After a film that attaches the player to a mover (`bHardAttach`), a walking player who later stood on another moving
floor was no longer carried by it as the PC carries her.

## Cause
We gave every hard attachment a rigid copy of the motion of its base, and `LockedFloor` in Kismet did the same for the
player.

On the PC the code that moves the actors based on a mover reads two flags at 0x00c127bd to 0x00c127cb. `bHardAttach`
alone selects the rigid move. With `bBlockActors` set as well, the actor is swept as the others are. A player always
blocks actors.

## Change
- `Matinee::move_based_actors` takes a walking pawn that is hard attached and blocks actors through the swept path.
- `LockedFloor` leaves every walking pawn to Matinee. Without this second part she is moved twice.

## Why it is safe
Pawns that do not walk, and hard attachments that do not block actors, keep the rigid move.

## Proof
`matinee_me_carries_walking_pawns_with_a_rotating_and_descending_base` has a hard-attached rider beside the ordinary one.
Both must end at the same place on a base that turns and goes down. The test fails without the change.

Not yet through the full suite: the status stays `proposed` until then.

## Limits and reuse
The two parts belong together: `me_campaign_traverse_30` and `me_campaign_traverse_60` failed with the first one alone.
