---
title: Widgets of the interface are docked and placed as on the PC
kind: rule
scope: engine
status: host-proven
commits: [95d5b85b, b474fcac, 72b1c438, b6077f61]
files: [src/core/ui/base.h, src/core/ui/base_position.cpp, src/core/ui/runtime.cpp, src/host/amr_me_ui.cpp, src/core/ui/base_binding.cpp]
games: [Mirror's Edge]
---
## Problem
The real menus have no list of positions: a widget says to which face of which other widget each of its four faces is
docked, with a padding, and the engine finds the pixels.

## Cause
We had only the premade menus, placed by the converter.

## Change
`base_position` follows the functions of the PC: the order of the faces (0x00C5AC40, 0x00C5FAE0), the value of each one
(0x00C241A0), what a moved face makes wrong again, a changed resolution, the panel that aligns its children, and the panel
of the safe region. The address stands beside each function. Tables by class path replace the virtual functions, and an
empty entry takes the one of the super class.
The script ties a widget with `SetDockTarget` (0x00adf290, 0x00c74ca0) and `SetDockPadding` (0x00adf460), which were missing. The
panel of the safe region takes no tie, because it lays itself out (0x00c62680, 0x00e9c400). A padding for an edge without a target
is now turned into pixels: ours kept it in the unit of the script.
The scene of the package is not touched: the client works on a copy with all the objects it holds (0x00C22C40).

## Why it is safe
Nothing calls it yet: the present menus do not change.

## Proof
MEASURED: the packages keep the pixels that the editor of the game had found for each docked face at 1280 x 720.
`amr_me_ui <dir> places 1280 720 <scenes>` compares them with ours: 14 scenes, 272 widgets, 0 different by more than
0.01 pixel.
MEASURED: `tools/ui_tree_bench/bench.py` gives random ties to the widgets of nine scenes, seeds 21 to 23, beside the PC functions:
0 different.

## Limits and reuse
Four labels of the option scenes keep a target without a face. The PC program reads past its table there; ours leaves
the face undocked, which gives the saved pixels.
Rotated widgets are not proven.
