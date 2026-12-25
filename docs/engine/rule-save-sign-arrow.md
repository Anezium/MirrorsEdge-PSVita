---
title: The arrow of the save sign
kind: rule
scope: game
status: host-proven
commits: [68b4134c]
files: [src/core/ui/save_sign.h, src/core/ui/widget_objects.cpp, tests/unit/test_save_sign.cpp, tests/test_me_menus_play.py]
games: [Mirror's Edge]
---

## Problem
At each save the sign of the real interface showed its word and no picture.

## Cause
The picture is a material, `AnimationSaving`, which our interface cannot run. It multiplies two pictures in one pixel (an arrow and a
disc), so it was put down as work for a GPU program of its own.

## Change
`save_sign` gives the picture as rectangles of one texture each: the ring and the arrow, first in blue at half opacity and moved by .04
of the picture, then in white. The arrow goes down by one picture a second of real time and its rectangle ends under the ring, where
the disc ends too. No GPU program, no texture and nothing new to cook: the pictures are in the pack as part of `TdUIResources`.
The other arrow, on the save message of our own menus, is our design and stays as it is.

## Why it is safe
The branch is taken for a material of that name only, and only when both of its pictures are there. Nothing runs while no sign is open.

## Proof
READ: the expressions of the material in the game package, and the sizes of its three pictures.
MEASURED on the host: `the_sign_of_a_save_is_the_picture_of_its_material` works the expressions out for each of 192 x 192 pixels at ten
moments and compares: mean difference under .0006 of 1, under 50 pixels off by more than .1. With the pictures of the game in place of the
ones of the test (run by hand, they are not in the repository): mean .00025 at most, 35 pixels at most. The test is red when the arrow is not cut
and when it goes up. `test_the_arrow_of_a_save_slides_inside_its_ring` opens the sign of the game for a save.

## Gain
The sign moves as on the PC. Cost, COMPUTED: four to six rectangles of about 38 pixels a side while a save sign is on the screen.

## Limits and reuse
On the soft edges, about half a pixel wide on the console, the material mixes the colours before the opacity and we do it after: the edge is
a little lighter or darker there. Same limit as the circle of the loading sign. No picture of the PC exists to compare. Not seen on the console.
A disc that only hides what lies under another part of the picture needs no program: check that before writing one.
