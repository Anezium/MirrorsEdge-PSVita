---
title: Interface scenes open, close and run their events with the scripts of the game
kind: rule
scope: engine
status: proposed
commits: [f9d5c9b6, ccbee8d8, 25924312, a558402b, c01b2e1f]
files: [src/core/ui/base_scene.cpp, src/core/ui/base_sequence.cpp, src/core/ui/base_natives.cpp, src/host/amr_me_ui.cpp]
games: [Mirror's Edge]
---
## Problem
The menus of the game are scenes of packages with scripts and small sequences. The engine had nothing to open them.

## Cause
The premade menus replaced them.

## Change
The client keeps the stack of open scenes, copies a scene when it opens, initialises its widgets, activates it, covers
and uncovers the ones below, and saves its values when it closes. The events of the widgets run the operations of their
sequences, with delays and variables. The scripts find the native functions they call by name.

## Why it is safe
Nothing calls it yet outside the host tool: the present menus do not change.

## Proof
MEASURED on the host: `amr_me_ui <dir> press 1280 720 TdUI_FrontEnd.TdMainMenu <keys>` opens the main menu with its own
scripts. The four columns slide, New Game opens the page of the difficulty, Options opens Controls and B comes back to
the button it left. The pause opens, Quit asks, and the answer closes it. No script lacks a native function on these ways.
The functions of this entry are READ in the PC program, not yet compared with it by a bench.

## Limits and reuse
`TdMenuContent` must be loaded: the scripts look for the next scene in it. Operations of the sequences that wait for
their code are named by the tool (`unwritten`). There is no world on the host, so starting a level is not tested.
