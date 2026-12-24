---
title: Distant sounds lose their high tones
kind: rule
scope: engine
status: host-proven
commits: [d903879c]
files: [src/core/sound_nodes.cpp, src/core/sound_nodes.h, src/core/audio_data.cpp, src/core/audio_data.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/vita/me_main.cpp, tests/unit/test_audio_runtime.cpp, tools/pc_function_bench/cases_nodes.py, tools/pc_function_bench/host_sound.cpp]
games: [Mirror's Edge]
---
## Problem
Steps, shots, sirens and trains far away were as clear as near ones, only not as loud. 623 of the 686 attenuation nodes of the
prologue and chapter 1 ask for less.

## Cause
The radii of the filter were read and never used. The mixer only had the filter of the mix groups.

## Change
- Between two distances the level of the high tones falls in a straight line from 1 to 0 (`0x00b7dd60`). It multiplies with
  the mix group, and the filter gets at least 0.01 (`0x010d71b0`, `0x010dbcb0`).
- Several attenuation nodes above one wave multiply, in level and in high tones. Before, only the last one counted.
- The four radii of a node are drawn for each play when they have a range.
- `sound_far_tones_off.flag` in the data folder of the console leaves the high tones as they were.

## Why it is safe
A voice nearer than the first distance has the level 1 and skips the filter. Sounds without a place skip the whole node, as on
the PC. Nodes of the other game of this engine do not set the filter.

## Proof
- Function bench, case `sound_attenuation`: level and high tones, the same bits as the PC on 4,000 inputs, five curves.
  Before, 335 inputs differed in the level, by 0.0009 at most.
- `audio_mixer_a_distant_sound_loses_its_high_tones`: a tone of 5 kHz at 1,300 and 3,100 units from the listener, with a mix
  group, with two nodes, past the end, and with the switch.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| A wave with one channel, per sample (MEASURED) | 34.6 to 37.5 ns | not measured |
| A wave with two channels, per sample (MEASURED) | 44.2 to 55.7 ns | not measured |
| Most sounds at once (READ), the limit of the mixer | 32 | not measured |

## Limits and reuse
The slope of the filter is ours. The game only gives the level at 5 kHz to the OpenAL library, and that library is not in our
data. COMPUTED for one pole (ours) and for two poles with the same level at 5 kHz, in dB:

| High tones left | 500 Hz | 1 kHz | 2 kHz | 5 kHz | 10 kHz |
| --- | --- | --- | --- | --- | --- |
| 0.5 | -0.1 / -0.1 | -0.5 / -0.4 | -1.7 / -1.3 | -6 / -6 | -10.7 / -13.2 |
| 0.1 | -3.1 / -0.8 | -7.1 / -2.8 | -12.4 / -7.9 | -20 / -20 | -25.5 / -30.4 |
| 0.01 | -20.2 / -6.1 | -26.2 / -14.1 | -32.2 / -24.8 | -40 / -40 | -45.5 / -51 |

So a sound past the end of the range can be much softer here than on the PC. This is heard where the sound is still loud
there: the sirens, the echoes of the shots, some voices of policemen. A recording of one siren on the PC would settle it.
