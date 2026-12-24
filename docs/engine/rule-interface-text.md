---
title: Text of the interface is measured, cut and placed as on the PC
kind: rule
scope: engine
status: host-proven
commits: [a0b371c0]
files: [src/core/ui/widget_text.h, src/core/ui/widget_text.cpp, tools/ui_text_bench/bench.py]
games: [Mirror's Edge]
---
## Problem
The real menus run in our VM. Their labels, buttons and lists take their size from the text, so one
wrong width moves every widget that is docked to it.

## Cause
We had only the premade menus, with positions computed by the converter for a few fixed texts.

## Change
`widget_text` does what these functions of the PC do: default size 0xCAC030, measure 0xCAC1F0, next word
0x01049140, wrap 0xCAC9F0, clip 0xCAC530, format 0xCAD8A0 with its automatic scale 0xCA87E0 and 0xC59730,
place 0xCAFEA0 and 0xCA8BB0, and glyph rectangles 0xC3D510.
Three facts that a guess would have missed: the text height is the viewport width x 0.56249994, words
break after `iswpunct` characters, and an empty line has the width of the end mark, not zero.
No font of the game has kerning pairs, so they are not written.

## Why it is safe
Nothing calls it yet: the present menus do not change. It keeps no state and takes memory only for its answer.

## Proof
MEASURED with `tools/ui_text_bench`: the functions of the PC program run whole beside ours, on random texts
from the player's own localisation files, with the 17 fonts of the player. Results are compared bit for bit:
3,056 of 3,056 wrapped, formatted or placed texts and 1,500 of 1,500 measured, clipped or drawn ones are the same.
44 other texts end the PC program itself (a column narrower than one character, then two line breaks);
ours goes on with the next word there.

## Limits and reuse
The word breaks know the punctuation of the first 256 characters only, as many as the fonts of this game have.
The pieces of markup (names of keys, values of settings) and the shadow are not here: they come with the widgets.
A game with kerning pairs needs them added to `measure`, `wrap` and `draw_text`.
