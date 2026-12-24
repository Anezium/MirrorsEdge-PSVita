---
title: Draw the pictures of a hit in the last pass, with one grid and one table
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [08e2a661]
files: [src/vita/hit_picture.h, src/vita/render_hit.cpp, src/core/me_fade.cpp, src/core/me_fade.h, shaders/grade_hit_f.cg, shaders/lens_gather_f.cg, tools/me_path_view.cpp]
games: [Mirror's Edge]
---
## Problem
When she is hit, the PC blurs what is far, takes the colours away as she loses blood, turns the side of a blow red, and turns a hard
landing dark red. The game on the console showed one red border for all of it. The values were ready in `MeHitPicture`
(rule-hud-hit-effects), nobody drew them.

## Cause
On the PC each of these is a full-screen pass of its own on a picture with a wide range. On the console one such pass costs about as much
as the whole last pass, and the scene is stored in 8 bits, already on its curve.

## Change
Key `hit_pictures.flag`, off by default. The materials of Startup_INT (`M_FX_FullScreenFX_*`) all come down to one thing: a part of the
light of each channel stays, and that part changes slowly over the screen. So:
- a grid of 16x8 squares holds that part, computed on the CPU for 153 corners in a frame with a hit;
- the colour table of the last pass gets it as its second side (`HitTable`), so the product is made in linear light, with the grade;
- the grey of a wound, the dark part of its contrast and the white of a flash grenade are three numbers in the pixel program;
- the lens is a blurred scene of 240x136 with its share in alpha, by depth. DOFAndBloomEffect of FX_PostProcess: focus 1600, sharp
  for 400 units around it (`FocusInnerRadius`), then with the square (`FalloffExponent` 2), both from the class `DOFEffect`.
One pass does it all, together with the fade or the death when they show. With the haze or the glare on, their light goes through the same
small picture. The red border goes when the key is on. The blur of a fast run waits while a hit shows.

## Why it is safe
Without the file nothing is read from the scripts, loaded or allocated, and the last pass is the old one. With the file, a frame without a
hit takes the old pass too. If a program or a picture is refused, boot.log says so and the red border stays.

## Proof
`me_path_view --hit` draws the materials of the PC with full precision, and what the console does with its 8 bits, grid and table.
MEASURED on four views (i01, i07, j09, j11), mean gap of 255, beside what the hit itself changes: wound at 45 of 100: 1.4 to 3.7 (13 to 21);
wound at 20: 1.5 to 3.7 (16 to 29); blow: .4 to 1.3 (16 to 49); hard landing: .4 to 1.6 (66 to 166); lens: 2.9 to 3.3 where something is far (5 to 6);
all together: 1.0 to 4.8. Test `me_transfer_hit_pictures_match_the_materials_of_the_pc`. Not compared with a capture of the PC game while hit.

## Cost
COMPUTED from the compiled programs: last pass 20 instructions and 5 reads instead of 13 and 4, about 1.0 ms; the lens 0.6 ms more while it
blurs; the depth of the scene is stored then (2 MB a frame). Only while a hit shows: a wound lasts until she has healed. 512 KB of video memory when the key is on (330 used, the block is a multiple of 256).

## Limits and reuse
Not seen on a console. A flash grenade is up to 10 of 255 off while it rises (no grenade in chapters 0 and 1). Written nowhere yet: the taser,
which needs three images of the PC (rule-hud-hit-effects), the pale picture behind a menu, and the blur of a run during a hit. Any effect
that only takes light away fits the grid and costs nothing more.
