---
title: Scripted sounds play on every target, go down behind a wall and end with their longest wave
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [bfaccf5a, 3fa70189]
files: [src/core/scripted_sound.cpp, src/core/scripted_sound.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/kismet.cpp, src/core/natives_engine.cpp, src/core/natives_engine.h, CMakeLists.txt, tests/unit/test_me_audio.cpp]
games: [Mirror's Edge]
---
## Problem
A helicopter or a radio behind a wall was as loud as in the open. A sound with several targets, as the wheels of the
metro, played on the first one only. The next line of a dialogue came too late.

## Cause
`SeqAct_TdPlaySound` (PC `0x0125c030`) was only written in part: first target, no test for a wall, and a wait of the
`Duration` of the cue, which counts its delays and clicks.

## Change
- The cue plays once on each target. A controller stands for his pawn. The sound follows its target.
- `SoundOcclusion` (`0x00b65860`): at the interval of the action, a line from the sound to the listener. When it is cut the
  volume goes to the level of the action (0.3) in its fade time, and comes back the same way (`0x00b65c20`).
- `longest_wave` (`0x0125be60`): the action waits for the longest single wave of the cue.

## Why it is safe
An action without an interval is never tested. The volume goes through the gain that the mixer already has for sounds that
change with speed.

## Proof
- Function bench, cases `sound_occlusion`, `sound_ramp`, `longest_wave`: the same bits as the PC on 4,000 inputs each.
- `me_audio_sp01_sound_interrupts_and_moving_sources`: two targets give two sounds. A voice under the floor goes to 0.3
  of its volume, in the open it does not change.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| Line tests, for each sound that asks | 1 per interval (0.2 s or more) | not measured |

## Limits and reuse
- The PC also takes the high tones away behind a wall (`OcclusionFilterDuckLevel`). Our mixer has no such filter.
- `SoundOffset` and `LowPassMultiplier` are not read. A stop still goes by action, not by cue and target.
- Lines chained on `Finished` come earlier than before, and so does what they start.
