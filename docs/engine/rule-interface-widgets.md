---
title: Labels, buttons and images of the menus make what to draw
kind: rule
scope: engine
status: host-proven
commits: [b300ee0b]
files: [src/core/ui/widget_objects.h, src/core/ui/widget_objects.cpp, src/core/ui/widget_controls.cpp, src/host/ui_picture.cpp, src/core/texture.cpp, src/core/ui/base_scene.cpp, src/core/ui/widget_values.cpp]
games: [Mirror's Edge]
---
## Problem
The scenes of the PC opened and were laid out, but no widget had a text or a picture, so nothing could be drawn and the
widgets that take their size from their text had none.

## Cause
The rules of texts, pictures and styles existed as functions on numbers. No object used them.

## Change
- `widget_objects`: one component of a widget. Its text 0xC99B90 with the style 0xC8D870 and the markups that change it,
  laid out again when a side moves (0xC8D6A0, 0xC90090, 0xC8FA20), docking 0xC92790, size of the widget 0xC931A0. Its picture
  0xC8F5D0, 0xC8F770.
- `widget_controls`: label, button, label button and image; the walk over the scenes 0x011E6EB0, 0xC230C0, 0xC55A80,
  0xC5F770 and over the widgets 0xC79A70, 0xC77ED0. `Runtime::draw` gives a list of rectangles with a texture.
- The scenes of the game get `OnPreTick` and `OnPostTick` around their update (0x0129EAE0), the main menu its `Tick` too
  (0x0129F070). Without it the four columns of the main menu stayed open together.
- `TdUtils.CosineInterp` 0x011B3B80. Its half turn is 3.14, not pi.
- The small pictures of the interface are packed inside their own package (mip flags 0x10): the texture reader takes them.

## Why it is safe
No scene opens in the game yet: the present menus do not change. The texture reader refused the packed pictures before, so
no texture that it read changes.

## Proof
MEASURED: the main menu opens on the host at 1280x720 and 960x544 with the texts, fonts and scripts of the player's files, and
after 60 updates shows one open column out of four. `amr_me_ui <packages> open` with `ME_PICTURE` writes the image.
The rules below are compared with the PC program, see rule-interface-text and rule-interface-image; `CosineInterp`: 300 of
300 the same bit for bit (`tools/ui_text_bench/image.py`).

## Limits and reuse
The rectangles of the whole scene are not yet compared with the PC functions. The backgrounds of the columns are a
material that reads the scene behind (M_MainMenu): not drawn. The lists, sliders, option buttons and the button bar do not
draw yet. Nothing was tried on the console.
