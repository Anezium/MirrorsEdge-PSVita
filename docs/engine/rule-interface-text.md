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
Facts that a guess would have missed: the text height is the viewport width x 0.56249994, words
break after `iswpunct` characters, and an empty line has the width of the end mark, not zero.
The fonts have kerning pairs (933 to 6,362 each, none in Chinese, Japanese and Korean). The flag that turns them on
is not in the packages: the PC sets it after the load (0xE75940, 0xE759A0). The first version of this work,
a0b371c0, missed them: its bench read the fonts without the pairs, so both sides agreed on a wrong number.
The reader of the bench now refuses a font with a byte that it did not read.
Eight languages have fonts of their own, with a table from character to picture. Above 0xFF, `iswpunct` asks Windows.

## Why it is safe
Nothing calls it yet: the present menus do not change. It keeps no state and takes memory only for its answer.

## Proof
MEASURED with `tools/ui_text_bench`: the functions of the PC program run whole beside ours, on random texts from the
player's own localisation files, with the 17 fonts of the player, then with the fonts and texts of each of the eight
other languages. Results are compared bit for bit: 11,538 of 11,538 answers are the same (5,960 in the western
languages, 5,578 in the others). 62 other texts end the PC program itself (a column narrower than one character, then
two line breaks); ours goes on with the next word there.
Check of the check: without the pairs on our side, 43 of 300 texts differ.

## Limits and reuse
The pieces of markup (names of keys, values of settings) and the shadow are not here: they come with the widgets.
The table of punctuation above 0xFF holds only characters that a font of this game has.
