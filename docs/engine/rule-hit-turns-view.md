---
title: A hit turns Faith's view
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [421836b7, 67f7955f]
files: [src/core/me_parkour.cpp, src/core/me_world.h]
games: [Mirror's Edge]
---
## Problem
- When a bullet, a blow or a taser hit Faith, only the screen changed. On the PC her view also jerks to the side of the hit,
  up to 8.4 degrees.

## Cause
- `TdHudEffectManager.DisplayHit` (0x01264410) wrote the time of the hit for the screen and did nothing else.

## Change
- Damage kinds 0, 1, 3 and 4 play one of `gethitfront`, `gethitright`, `gethitback`, `gethitleft`, `gethittaser` in the camera
  slot (0x012B0D60). The side is the direction of the hit in her plane (0x01262930), four quarters around her.
- Kinds 0 and 1 share the throttle `SpazzThrottle`: bullets that follow each other do not start the clip again.
- `play_custom_anim` is split, so this code can use the same slot function as the scripts.

## Why it is safe
- The clip and its fade are the game's own. Nothing else reads the new time.
- **It moves the game, as on the PC**: a shot fired during the jerk leaves with the turned view.
- It needs me/arms-follow-view: without the flag of the camera slot the clip does not turn the view.

## Proof
- Recording of the PC with a pistol (ticks 182 to 204): the roll of her view is 1.14, 4.04, 6.50, 8.31, 8.40, 7.23, 6.16 ... -1.82.
  Our clip gives 1.32, 4.20, 6.63, 8.41, 8.49, 7.32, 6.25 ... -1.73: the same curve with the constant 0.09 of her rest pose, within
  0.1 degree after the first four ticks.
- `me_flight_a_hit_turns_her_view`: red on the parent branch (no clip, no turn), green here.

## Limits and reuse
- The hits were not replayed in our engine at the ticks of the recording: the policemen shoot at random. The curve is compared,
  not a whole fight.
- Front, left, right and the taser follow the machine code. The recording shows the clip of the back only.
- Seen in a recording while she hangs from a ledge too; not replayed.
