---
title: How animation keys are packed and played
kind: format
scope: engine
status: host-proven
commits: [8d202d24, 1bbce7ac]
files: [src/core/anim.cpp, src/core/anim.h, src/core/anim_sampling.h, src/core/me_matinee.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Characters fold on themselves or slide by one key when a detail of the key format is wrong.

## Cause
`CompressedTrackOffsets` gives, for each track, the position and number of translation and rotation keys. The rest is a
convention of the native code.

## Change
- A rotation stores x, y, z; w is the positive root of what remains.
- With a package version under 761, a rotation track with more than one key starts with 24 bytes (minimum and range),
  even in formats that do not use them. A track with one key has no such header and stores three full floats.
- Alice: translation as three floats, rotation as three floats. Mirror's Edge: rotation in 32 bits (`Fixed32NoW`).
- Keys are equally spaced. A looping clip of N keys has N intervals, the last one going back to the first key. A clip that
  does not loop has N - 1 in Mirror's Edge, and N in the Alice rule.
- Between two keys, Mirror's Edge mixes linearly along the shortest way and normalizes. Alice's code uses a slerp.
- Stored rotations of child bones are the inverse of those of the skeleton. On PC the root is not inverted.
- Tracks are matched to bones **by name**, not by position.

## Why it is safe
The parser checks that offsets follow each other without a hole and end at the size of the stream.

## Proof
285 sequences of Alice decoded without error; one pose compared with the export of UE Viewer, 104 of 104 bones. PC rule for
the mix: 0x00d08092 in the executable.

## Limits and reuse
The other formats are decoded but were not met in these games. The slerp for Alice was not compared with the original.
Attached props: [child bone rule](rule-prop-child-bone-convention.md). Detail: [SKELETAL.md](../SKELETAL.md).
