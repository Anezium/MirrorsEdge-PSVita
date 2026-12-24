---
title: The sound nodes of Mirror's Edge, the mix groups and the muffled sounds
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [16b79213, 78461ed7]
files: [src/core/sound_nodes.cpp, src/core/sound_nodes.h, src/core/audio_data.cpp, src/core/audio_data.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/scripted_sound.cpp, src/core/scripted_sound.h, src/core/audio_prefetch.cpp, src/core/kismet.cpp]
games: [Mirror's Edge]
---
## Problem
The `TdSoundNode*` nodes of a cue passed their wave on unchanged. A shot kept its pitch in slow motion, a gun sounded
the same in a room and in a street, and a fight did not lower the city behind it. A sound behind a wall went down in
volume but kept its high tones. This changes the game and nobody has played it yet.

## Cause
What these nodes do is only in native code. The import kept their class name and nothing else.

## Change
- **Slow motion** (0x01229060). Volume or pitch follows the speed of the world on one of four curves (0x01227F40).
- **Mix groups** (0x012292A0, tick 0x011C8620). A cue names its groups. The volume, pitch and high tones of each group
  apply to it, and a group marked `SloMo` goes down in pitch with the world. A name without a group is silent.
- **Duck trigger** (0x0122B2A0). A cue that starts lowers some groups, or all but some, for a time. A lower level
  replaces the one that runs, a higher one does not count. The last second climbs back.
- **Envelope** (0x0122A810). Attack, decay, sustain and release over the life of the sound.
- **Relative position** (0x0122B8F0). The sound is beside its actor or beside the eyes of its actor.
- **Velocity** (0x0122BE20). Volume and pitch follow the speed of the actor, of the listener, or a number that the pawn
  gives.
- **Attenuation** (0x0122AE80). The distance at the start sets the level.
- **Inside, outside** (0x0122B7D0). Only the room branch or the street branch of the cue plays.
- **High tones** (ramp 0x00B65D20 and 0x00B65F00, limits 0.01 to 1 at 0x010D724F). The groups, the sound mode and a wall
  give one number. The mixer applies it with a low-pass of one pole at 5 kHz.
- **Scripted sounds**. A linked `SoundOffset` moves the sound. A stop goes by cue, so an action also ends the sound that
  another action started. While someone speaks through Kismet the sound mode for speech runs.

## Why it is safe
A leaf without such nodes gives the same numbers as before, and a voice whose high tones are at 1 does not enter the
filter. Other games have no such nodes.

## Proof
Function bench, 4,000 random inputs each, bit for bit the same as the PC: `sound_velocity`, `sound_envelope`, `sound_slow`,
`sound_far`, `sound_side`, `sound_high`, `mix_tick`, `mix_fade`, `mix_fade_high`, `mix_node`, `mix_duck`. `sound_place` is
within 0.0005 units: the PC reads the sine from a table.

Unit cases: `audio_mixer_muffled_voice_loses_its_high_tones`, `me_audio_sp01_sound_interrupts_and_moving_sources`.

## Gain
| Case | Cost, computed and not measured |
| --- | --- |
| Voices | none added; a gun tail plays one branch of two, so one voice less |
| Muffled voice, mono | about 10 cycles per sample, 0.1 % of a core |
| 32 muffled voices | about 3.5 % of a core |

## Limits and reuse
- The slope of the filter is not proven. The PC hands the number to OpenAL, which applies it at 5 kHz with its own filter.
- The place where the PC chooses between room and street was read, not run.
- The distance low-pass of an attenuation node is not done. One node of the game uses it.
- `LowPassMultiplier` of a scripted sound stays unread: every action of the game holds 1.
- The echo is not done.
