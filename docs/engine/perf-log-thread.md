---
title: Write the log on another thread
kind: perf
scope: engine
status: host-proven
commits: [af3d4643]
files: [src/core/card_writer.cpp, src/core/card_writer.h, src/vita/me_main.cpp, tests/unit/test_me_save_hud.cpp]
games: [Mirror's Edge]
---
## Problem
Frame 1687 of the Office route spent 6.2 to 7.7 ms in its log lines (trial 8, runs A1 to A3, field `logging`).

## Cause
Every build opens `boot.log`, the release too. Its 16 KB buffer went to the card on the game thread when it was full, and
at some lines. In 1687 the line `SP01 live checkpoint` emptied it.

## Change
`open_card_log` returns an ordinary `FILE*`, so no caller changes. Its write function copies the line to memory. The
`CardWriter` thread writes all that has come since its last write.

A line that may be the last one waits for the card: those with "failed", up to one second, and those of `report`, which
are printed between stages and when an error ends the program. `fclose` waits for everything.

## Why it is safe
Lines keep their order: one lock orders the prints, one thread writes. If the card stops, the game waits once 1 MB is
pending, instead of filling the memory.

## Proof
`card_log_prints_without_the_card_and_loses_no_line`: 3,000 lines, one of 5,000 characters and one without an end are
printed while the card is held. Nothing is on the card then, and the whole text after.

## Gain
Host: not measured. Vita: not measured, COMPUTED from the record: up to 6 to 8 ms of frame 1687.

## Limits and reuse
`log_inline.flag` brings back the old way. If the console kills the program, the lines that the thread has not written are
lost. Before, up to 16 KB were. The table `flight.tsv` of an automatic run is still written on the game thread, by trial
builds only.
