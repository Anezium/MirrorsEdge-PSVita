---
title: Do no mixing work for silent voices and decode music ahead
kind: perf
scope: engine
status: host-proven
commits: [41d16647, cb498839, b38a7c84]
files: [src/core/audio_runtime.cpp, src/core/audio_data.cpp, src/core/audio_pcm.h]
games: [Alice, Mirror's Edge]
---
## Problem
The software mixer was 6.161 ms of a 16.04 ms tick on the Vita (Alice L1, console run att12, cb498839).

## Cause
Levels place many looping ambient sounds, and most are too far to be heard: 5,913 of 6,529 voice-ticks had zero volume.
They were still decoded and resampled. For the others, the code checked the codec name for each sample.

## Change
- A voice whose two gains are exactly zero only moves its position, with the loop rule.
- ADPCM blocks are decoded once and read directly.
- Vorbis music is decoded by its own thread, four blocks of 4,096 frames ahead. The mixer decodes itself only if the
  queue is empty.

## Why it is safe
The position, the number of frames played and the finish event do not depend on the volume, so script sees the same
thing. Vorbis is not skipped, because moving its position consumes the decoder. The block order does not depend on
thread timing.

## Proof
20,000 ticks of mixed sound are identical byte for byte (cb498839); the 30 s and 100 s files of b38a7c84 too, with a
one-block stress build.

## Gain
Alice L1.

| Scene | Host | Vita |
|---|---|---|
| Direct ADPCM blocks, 9,000 ticks | 1,105.8 -> 463.6 ms | not measured |
| Silent voices, per tick | 0.0667 -> 0.0479 ms | not measured (author's estimate: 2.5 to 3.6 ms) |
| Music decoded ahead, 900 ticks | 148.9 -> 96.7 ms | not measured |

## Limits and reuse
Generic. A voice fading in from zero must start its real work on the first non-zero gain.
