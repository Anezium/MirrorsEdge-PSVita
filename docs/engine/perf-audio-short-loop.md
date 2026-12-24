---
title: A short loop for the voices that only play
kind: perf
scope: engine
status: host-proven
commits: [aac989d4, 29250dbd, d5a004ef]
files: [src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/audio_data.cpp, tests/unit/test_audio_runtime.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
At the worst places of the first Edge and Flight zones the mixer runs 7 to 9 million instructions per tick on an Apple M5, for 32 heard
voices. COMPUTED for the console at 0.8 instruction per cycle and 444 MHz: 25 ms of core 2 per tick.

## Cause
For each output sample the loop asked again if the voice is silent, fades, is muffled, is watched, which block it reads, and if
the wave ends. Nearly every voice answers the same each time. A voice too far to be heard went through it too.

## Change
- A voice with one or two channels that neither fades nor loses its high tones takes a short loop, as far as the next sample is in the same decoded
  block and the loop of the wave does not end. The old loop does the samples in between.
- The short loop works on 32 samples: first the place in the wave and the pair of samples of each, then the mix, four at a time with NEON.
  Its memory is 384 bytes on the stack, none per voice.
- A silent voice only adds its steps.
- ADPCM: one table gives the change of the value and the next index for each index and nibble (5.6 KB, once).
- A loop of a wave that is shorter than one step of the voice read past the end of the wave. It goes back to its start now.

## Why it is safe
The operations and their order are those of the old loop, and the place in the wave stays a double that grows by the same addition.
NEON takes a denormal as zero on the console: smaller than 1e-38, where one step of the output is 3e-5.

## Proof
MEASURED on x86: `audio_mixer_short_loop_gives_the_same_bits` plays the same voices through both loops (one and two channels, block edges,
loops of 1 sample and more, pitch 0.1 to 4, the end of the wave): 78,910,462 samples, 25,998,502 not zero, 0 different; 1,996 waves with a loop,
2,350 that ended. `audio_ima_decode_is_the_plain_algorithm` compares the table with the plain algorithm. 36 audio tests passed, 0 failed.
MEASURED on the code of the console compiler, NEON path, in an ARM emulator: 250 voices, 1,600,000 samples, 1,442,745 not zero, 0 different. The same
250 voices give 0 different in each of the three denormal modes of the processor that were tried. The place in the wave at the end is the same too. Not yet run on the console.

## Gain
Host: MEASURED instructions per voice sample at pitch 1, decoding included (x86 by the processor counter; the code of the console compiler
counted in the emulator):

| voice | console before | console after | x86 before | x86 after |
|---|---|---|---|---|
| one channel | 143.1 | 34.5 | 148.0 | 48.5 |
| two channels | 175.8 | 54.4 | 194.7 | 74.2 |
| silent | 50.7 | 4.8 | 34.4 | 2.9 |

Vita: not measured on the console yet. COMPUTED for 32 heard voices, 1,600 samples per tick, 444 MHz, 0.8 instruction per cycle (a guess, the console decides): one channel
7.3 to 1.8 million instructions, 20.6 to 5.0 ms of 33.3; two channels 9.0 to 2.8 million, 25.3 to 7.8 ms.

## Trial
With `mixer_slow.flag` beside the data, the console takes the voice loop and the decoder of before from its start, and writes `ME mixer_slow=1`.
It goes when the console has decided.

## Limits and reuse
Generic. Voices that fade, are muffled, have 3 or more channels, or play Vorbis take the old loop. `amr::mixer_slow` sends
every voice through the old loop.
