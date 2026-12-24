---
title: The menus read and write settings, choose chapters and start a game with the operations of the PC
kind: rule
scope: engine
status: host-proven
commits: [6cb41be4]
files: [src/core/ui/base_actions.cpp, src/core/ui/base_scene.cpp, tools/ui_tree_bench/actions.py, tools/ui_tree_bench/stack.py]
games: [Mirror's Edge]
---
## Problem
Eight operations of the menus had no code: the chapter page could not say which chapter it starts, and the sliders of the
options could not publish their value.

## Cause
Not written yet. The bench also found that a scene saved its widgets in another order than the PC: we went down into each
widget at once, the PC takes a whole row, then what is under each of its widgets (0x00C62E30).

## Change
Get, set and publish a value (0x00E6DC00, 0x00E6D9F0, 0x00E6D580), the data of a map and of a checkpoint (0x0127FDD0,
0x0127FC60), the choice of an option button (0x012800B0, 0x01280C80) and the start of a game (0x0127F020, 0x0127F220).
The last one closes the scenes and gives the command of the PC to `Runtime::command`, which the game must provide.
Saving, reading and leaving the values of a scene follow the order of the PC.

## Why it is safe
No scene is open in the present game.

## Proof
MEASURED: `amr_me_ui <dir> actions` and `tools/ui_tree_bench/actions.py`, 4 seeds, 1,200 operations, 7,781 values, 0
different. The start of a game is in `tools/ui_tree_bench/stack.py`: 3 seeds, 180 starts, 17,344 values, 0 different.

## Limits and reuse
Not compared: the cut of a markup, and the markup of a cell, which we do not write because no package of the game uses it.
The store of the gamma saves its file when it is published; ours does nothing there.
