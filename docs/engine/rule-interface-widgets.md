---
title: Labels, buttons and images of the menus make what to draw
kind: rule
scope: engine
status: host-proven
commits: [b300ee0b, 7ba16eba, b0414e89, 0470237d, 5a0de269, 9093390f, faa4d22b]
files: [src/core/ui/widget_column.cpp, src/core/ui/widget_choice.cpp, src/core/instance.cpp, src/core/ui/widget_objects.h, src/core/ui/widget_objects.cpp, src/core/ui/widget_controls.cpp, src/host/ui_picture.cpp, src/core/texture.cpp, src/core/ui/base_scene.cpp, src/core/ui/widget_values.cpp, src/core/ui/runtime.cpp, tools/ui_text_bench/scene.py]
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
- The copy of a scene gives each widget its own components: a component that the class got after the scene was saved is
  still the one of the archetype. The six buttons of the button bar had one text for all.
- `TdUtils.CosineInterp` 0x011B3B80. Its half turn is 3.14, not pi.
- The small pictures of the interface are packed inside their own package (mip flags 0x10): the texture reader takes them.

- `widget_column`: the material behind the columns and the title bar (M_MainMenuStick_01), its four moving masks and its colour.
  `Quad.column` names it, `DrawList.columns` holds its parameters.
- `widget_choice`: the option button (rows 0x0126AA10, element 0x01270290, choice 0x01272C60 and 0x01273210, arrows 0x0126BEE0 and
  0x012681C0, keys 0x0126E060, save 0x01270530, refresh 0x01273140) and the slider (GetValue 0xC57100, SetValue 0xC5C3B0, refresh
  0xC6DA80, save 0xC688A0), with their natives.
- The picture of the host writes the colours as the PC does (0x01047E30): texel read as sRGB, times the colour, power 1/2.2.
- A structure of the interface that a package saves in part keeps the other members of its class (`keeps_inherited_fields`). The
  slider of the mouse had lost its step of 1 and did not move.

## Why it is safe
No scene opens in the game yet: the present menus do not change. The texture reader refused the packed pictures before, so
no texture that it read changes.

## Proof
MEASURED: the main menu opens on the host at 1280x720 and 960x544 with the texts, fonts and scripts of the player's files, and
after 60 updates shows one open column out of four. `amr_me_ui <packages> open` with `ME_PICTURE` writes the image.
The rules below are compared with the PC program, see rule-interface-text and rule-interface-image; `CosineInterp`: 300 of
300 the same bit for bit (`tools/ui_text_bench/image.py`).
MEASURED, whole main menu, at 1280x720 and at 960x544: `tools/ui_text_bench/scene.py` takes the settings of each of its 25
texts and runs box, layout, origin, shadow and characters again with the PC functions. 25 of 25 the same bit for bit in both,
260 characters. The 145 docked sides of its 43 widgets are where the editor of the PC left them (`amr_me_ui places`).
The style given to a text is the input here: rule-interface-styles proves that one.

MEASURED, columns: `tools/ui_text_bench/column.py`, 2,000 pixels against the three compiled programs of the material found in the
game's shader file: at most 1.6e-5 on the masks and 1e-7 on the colour.
MEASURED, option button and slider: `image.py`, 6,000 random cases, the same bit for bit for the rows, keys, arrows and values, GetCurrentValue (0x0126C330) and SetCurrentIndex (0x01273210) too.
Texts of the Options column, the Difficulty page and the Controls page: 25, 32 and 21, the same bit for bit (`scene.py`).

## Limits and reuse
READ, not run against the PC: 0x01270290, 0x01272C60, 0x01270530, 0x01273140, and the save and refresh of the slider.
The colours were never compared with a picture of the PC: none exists. UIEvent_SliderValueChanged does not get its value.
The lists do not draw yet. Nothing was tried on the console.
