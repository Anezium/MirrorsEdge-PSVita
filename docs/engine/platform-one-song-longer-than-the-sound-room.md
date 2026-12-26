---
title: A song longer than the room for sounds
kind: platform
scope: engine
status: host-proven
commits: [8ca8dea4]
files: [src/core/audio_data.cpp, tests/unit/test_audio_stream.cpp]
games: [Mirror's Edge]
---
## Problem
The song at the end of the Shard could not go in the sound bank, so its chapter could not be made: `invalid VAP1 index or size`.

## Cause
A sound bank refused every wave over 16 MiB. The song (`A_M_SP09.RAW.end_01`) lasts 440.9 s in stereo at 44.1 kHz: 19,745,960
bytes. It is the only one of the 6,504 waves of that chapter over the limit. Chapters 1, 2, 7 and 8 have none.

The limit was older than the reading of sounds while they play. It kept one wave from filling the 16 MiB that all the sounds share.

## Change
- A wave may have up to 32 MiB.
- Over 16 MiB it must be one that plays from the ring of a stream (`AudioStream::streams`): longer than six chunks, and without a
  loop too short for the ring. Any other one is refused when the bank opens, at the cook and in the game.

## Why it is safe
[The thread that reads sounds](perf-sound-read-thread.md) keeps the first chunk of such a wave, 33,280 bytes in stereo, and a ring of
four chunks for each voice that plays it, 133,120 bytes. The size of the wave changes nothing there. The rule holds for a bad
file too: a wave that would have to sit whole in memory still has the old limit.

A program without that thread reads the wave whole. These are tools of the PC only. The game starts the thread with its sound.

## Proof
`audio_stream_plays_a_song_longer_than_the_room_for_sounds`: a song of the same length and size plays for 20 s with the samples of
the same song in memory. Then the mixer holds 33,280 bytes and nothing of the rest. Its last chunk is read from its place.
The same song with a short loop, and a wave over 32 MiB, are refused. Without the change the bank does not open.

## Gain
Chapter 9 has its song. The other chapters have the same bytes and the same reads as before.

## Limits and reuse
A song may last 12 minutes in stereo at 44.1 kHz. The bank itself still ends at 2 GiB.
