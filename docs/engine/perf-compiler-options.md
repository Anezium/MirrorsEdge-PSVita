---
title: Compiler options that keep every bit of the game
kind: perf
scope: engine
status: host-proven
commits: [800f19b5]
files: [CMakeLists.txt, src/core/detmath.h, src/core/detmath.cpp, tools/deploy/quick.py]
games: [Mirror's Edge, Alice]
---
## Problem

The slow frames wait for a tick spread over thousands of small functions, with no single one to repair.

## Cause

- `std::sqrt` must set `errno` for a negative number, so the compiler keeps a test and a call to the library beside the instruction.
- `detmath::sqrt` sits in its own file: a square root is a call, in 337 places of the Vita program.
- The compiler sees one file at a time, so a short function of another file is never inlined.

## Change

Three build options, all off:

| Option | Effect |
| --- | --- |
| `AMR_NO_MATH_ERRNO` | `-fno-math-errno` |
| `AMR_INLINE_SQRT` | the same definition of `detmath::sqrt`, in the header |
| `AMR_LTO` | optimisation across the files, at the link |

With `AMR_LTO` the link repeats `-ffp-contract=off`, `-fno-math-errno` and the processor, because the code is made there. One link runs at a time. `skin_kernel.cpp` stays out of it: [its loop](perf-skin-lines.md) depends on its own option.

`quick.sh prepare --option AMR_LTO=ON` builds a trial with them.

## Why it is safe

No fast-math. A square root is rounded the same way as an instruction or as a call, and nobody reads `errno` after one. Multiply and add stay two roundings.

## Proof

- With the three options the actor hashes of Flight, Start to Plaza, seeds 1 to 3, equal those of 974c8d35 (x86, GCC 13).
- The host player and the Vita program have no fused multiply-add. The Vita one has no call left to a square root, and its pthread symbols are all strong ([why](platform-threads-and-tls.md)).
- The recook of the collision with these options equals the installed files.

The hashes come from the PC compiler. For the Vita one, only the console can show the same route.

## Gain

| Scene | Host | Vita |
| --- | --- | --- |
| Office fight | not measured | not measured |

The code of `me_vita` goes from 5,611,548 to 5,175,172 bytes, its call instructions from 109,800 to 98,356.

## Limits and reuse

The link takes minutes and gigabytes: use it for trials and releases, not for daily work. A crash address is harder to read, since functions are merged into their callers.
