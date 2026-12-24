---
title: The functions of the pawn, compared with the PC program
kind: rule
scope: game
status: host-proven
commits: []
files: [src/core/me_parkour.cpp, src/core/me_player.cpp]
games: [Mirror's Edge]
---
## Problem
TdPawn and TdPlayerPawn have a native half on the PC. We wrote ours from a reading of that code, and nobody had run the
two on the same inputs.

## Cause
A reading misses what looks like a mistake in the PC code, and those are the places where two copies differ.

## Change

| Function | PC | Ours before | In the game |
|---|---|---|---|
| `GetCustomAnimation` for a clip of the lower body | no answer, 012b1760 | the clip | no script asks for that kind |

## Proof
`python bench.py NAME` in [tools/pc_function_bench](../../tools/pc_function_bench/README.md), the cases of
`cases_pawn.py`. Each repair was red there before the change.
