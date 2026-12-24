---
title: Events of the interface run their operations at the next step of time, as on the PC
kind: rule
scope: engine
status: host-proven
commits: [526df8f5]
files: [src/core/ui/base_sequence.cpp, src/core/ui/base_scene.cpp, tools/ui_tree_bench/sequences.py]
games: [Mirror's Edge]
---
## Problem
What hangs on a click ran inside the click. A script could then see the result one frame before the PC shows it.

## Cause
We ran every event at once. The PC program does so only for the event of a widget that has just been made, or when a
script asks for it (0x00C634B0, 0x00E6CA60).

## Change
The other events wait in the sequence of the widget until the next step of time. Four more differences went away: a
delayed operation goes behind the ones that wait, a sequence that turns on itself stops after 999 operations, the action
that gives the focus takes widgets only and the first player, and a sequence that is not enabled stands still.

## Why it is safe
No scene is open in the present game.

## Proof
MEASURED: `amr_me_ui <dir> sequences` makes random sequences with delays, closed links and loops, and
`tools/ui_tree_bench/sequences.py` runs the PC functions on them: 4 seeds, 240 sequences, 363,765 values, 0 different.

## Limits and reuse
READ, not run by the bench: links to variables, the enabled flag, the time between two turns of an event, and the
actions on real targets.
