---
title: The camera shake action and the streaming zone action
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [acdbb444]
files: [src/core/kismet.cpp, src/core/me_player.cpp, src/core/me_world.h, tests/unit/test_me_sp01_kismet_ai.cpp]
games: [Mirror's Edge]
---
## Problem
A run of Jacknife from its first checkpoint to its end counted two actions that nothing handles:
`SeqAct_StreamingZone` at a checkpoint and `SeqAct_TdCameraShake` in a chute. The campaign has 118 of the
first and 29 of the second.

## Cause
Both reached the last branch of `run_native_activated`, which reports the action and does nothing.

## Change
`SeqAct_TdCameraShake` (GOG 01259EE0) takes the first object of its `Target` link, a player pawn or its
controller, and keeps it in `PlayerPawn`. Input 0 writes the limits of `CameraNoiseControlRoll1p` and
`CameraNoiseControlPitch1p` to plus and minus `Amplitude`, cut to an integer, and their frequency to `Frequency`,
times 1.1 for the pitch. It then asks both controls for full strength over `BlendIn`. Any other input asks for none over
`BlendOut`. Nothing reads `Duration`.

`SeqAct_StreamingZone` does not replace `Activated` in its native table, no script has a handler of that name,
and no other code of the executable looks for the class. It takes the path of a stock action: only its output fires.

`me_set_control_strength` is `SetSkelControlStrength` (GOG 00D10650), shared with `SetRootOffset`.

## Why it is safe
Neither action moves an actor. The two controls belong to the first person mesh.

## Proof
`me_campaign_camera_shake_drives_the_noise_controls` fails before the change and passes after it, for a pawn and for
a controller.

## Limits and reuse
The angles are not drawn yet: `UTdSkelControlRandom` (tick at GOG 01223560) has no counterpart in `animtree.cpp`, so the
view keeps still where the PC shakes. See KNOWN_DIVERGENCES.
