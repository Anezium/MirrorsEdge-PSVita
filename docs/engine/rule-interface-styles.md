---
title: A widget takes its font, colours and images from the skin as on the PC
kind: rule
scope: engine
status: host-proven
commits: [3d0541c3]
files: [src/core/ui/data_styles.cpp, src/core/ui/data.h, src/host/amr_me_ui_data.cpp]
games: [Mirror's Edge]
---
## Problem
Every widget of the real menus names a style of the skin and looks different in each of its states. Nothing here
could read a skin.

## Cause
The table of a UIStyle, one UIStyle_Data for each state, is not a property. It follows the properties in the package.

## Change
`Runtime::style` does what four PC functions do in turn: find the style of the reference, by its number, then by its
tag, then the default of its kind (0x00C49D70, 0x00C48950); find the data for the state, up the states, then up the
styles that this one is made from (0x00C4FE80); take each half of a combined style (0x00C50620); put text and image
together (0x00C50840). A missing half is black, without a font or a picture, its alignment one past the last.

## Why it is safe
Only the real menus call it. A pair of style and state is worked out once and kept: a style never changes in the game.

## Proof
MEASURED: `amr_me_ui_data styles` lists every style that a widget of the packages names, for every state. The PC
functions run on the same objects, laid out in the memory of the PC program, and fill the tables of the skin
themselves (0x00C4ED10). 28,464 values from 624 pairs of reference and state: 0 different.

## Limits and reuse
Ten styles of the game's skin are made from those of DefaultUISkin. That package must be loaded before UI_Skins, or
they lose their number, their tag and their data without an error. The list of states in the package is read by our
own reader, which the comparison does not cover. Any UE3 game of this age has the same classes.
