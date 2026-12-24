---
title: The menus of the packages are drawn by the console with few draws and a pack of pictures
kind: platform
scope: engine
status: host-proven
commits: [66d1d0fd, 4bf29d89]
files: [src/core/ui/picture_pack.h, src/core/ui/picture_pack.cpp, src/vita/me_ui_gxm.h, src/vita/me_ui_gxm.cpp, src/vita/render.cpp, src/vita/render.h, src/core/ui/widget_column.cpp, src/core/ui/base_scene.cpp, src/core/ui/widget_objects.cpp, tools/me_cook_menus.cpp, shaders/ui_column_f.cg, shaders/ui_veil_f.cg, src/host/ui_picture.cpp, tests/unit/test_me_ui_gxm.cpp]
games: [Mirror's Edge]
---
## Problem
The scenes gave a list of rectangles, but nothing on the console could draw it: no pictures, no programs, no memory plan.

## Cause
The present HUD draws its own small pack with one colour per draw. The menus of the packages use a colour per vertex, pages of
fonts that change with the scene, the moving columns, and the pale game behind the pause.

## Change
- `me_cook_menus`, in the player's converter: the pictures of the packages of the interface in one file. Every level is already in the
  memory order of the GPU and in the format of the game. The larger ones start at 1024, the screen is 960 wide. The masks of
  materials are written without their sRGB curve, so that the program of a pixel has no power to compute.
- `MeUiGxm`: `stage` puts the rectangles together (`UiBatches`), `flush` waits for the end of the previous frame, reads the pictures that
  are new and copies the vertices, `draw_frame` draws. Pictures live in pieces of 256 KB, the smallest that the system gives in video
  memory. A piece without a picture of the present page goes when room lacks; when the wanted ones are spread out they are read
  again one against the other; only what is still too much goes to main memory. `close` gives everything back.
- `Renderer`: `me_ui`, null today. The programs are `tex_vc_v` and `tex_f`, mixed with the frame, over a stream of 20 bytes. They are
  made when the first menu asks for them.
- The column (M_MainMenuStick_01) and the veil (SaturationFilter) have a small program each. The veil reads the pixel of the frame, so
  there is no copy of the picture. `background_pale` says when it is on (0x011e6c00).

- `menu_fade`: the opacity of the whole interface while a scene comes or goes (TdUIBlurEffect, 0x012ce1d0). `forget_drawn` frees the
  texts of a scene that closes, and the fonts with the last one: 11, 24, 37, 24, 11 texts while pages open and close.

## Why it is safe
Nothing sets `Renderer::me_ui` yet: no memory, no program and no draw is added to the game, and the present menus stay.

## Proof
MEASURED on the host with the pack made from the player's files, 960x544, the picture drawn again from the memory and the vertices
that the GPU gets, against the same list drawn with the rule of the PC (0x01047e30):

| page | draws | rectangles | video memory | mean difference, of 255 |
| --- | --- | --- | --- | --- |
| pause, with the veil | 11 | 137 | 512 KB | 0.07 |
| options from the pause | 6 and the veil | 157 | 512 KB | 0.07 |
| main menu | 9 | 94 | 512 KB | 0.21 |
| audio, video, game | 7 to 10 | 185 to 233 | 512 KB | 0.02 |
| controls | 14 | 684 | 512 KB | 0.10 |
| objectives, bonuses | 14 and 9 | 274 and 84 | 1 MB | 0.20 |

The pause over the capture of the game without its menu, at 640x360, is the capture of the PC pause: median difference 0. What differs
is the helicopter that flew on, the name of the chapter and the buttons, which are the ones of the PlayStation here.
`test_me_ui_gxm.cpp`: the five formats come back texel for texel, a damaged pack is refused, 300 random pages in a small memory each
show their own pictures.
The compiler of the console accepts the files; no build was made.

## Gain
COMPUTED from the counts above: the pause needs 512 KB of the 2 MB of video memory that are free in a chapter, 120 KB of main memory for
the vertices, and 26 KB for the index of the pack. No figure from the console yet.

## Limits and reuse
Any game of the engine: the pack is keyed by the path of the texture, the list of packages is the only part of this game.
- `ui_column_f` and `ui_veil_f` are not compiled to GXP: that needs a run of `shaders/tool`. Until then columns and veil are not drawn.
- Nothing was seen on the console. To watch there: the time of the first page (10 reads, 0.5 MB) and the cost of the two programs.
- The PC also blurs the menu during the first eighth of a second of that fade. That is left out: it needs a copy of the picture.
- TdStartScreen gives no rectangle on the host, before and after this work: not looked at yet.
- The game does not open the scenes yet.
