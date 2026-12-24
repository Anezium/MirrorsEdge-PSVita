---
title: The gun of a guard is drawn red while she can take it
kind: rule
scope: game
status: host-proven
commits: [b5b8f43d]
files: [src/core/material.cpp, src/core/material.h, src/core/me_weapon_tick.cpp, src/core/me_weapon_tick.h, src/vita/alice_file.cpp, src/vita/alice_file.h, src/vita/me_characters.cpp, src/vita/me_characters.h, src/vita/me_sp01_vita.cpp, src/vita/me_sp01_vita.h, src/vita/render.cpp, src/vita/render.h, src/vita/scene_app.cpp, tools/me_cook_characters.cpp]
games: [Mirror's Edge]
---
## Problem
On the PC the gun of a policeman turns red during the part of his blow in which Faith can take it. Here it stayed
black, so the player had to guess the moment.

## Cause
The game state had the red ([rule-weapon-tick.md](rule-weapon-tick.md)): `LOILastUpdateEffectAmount` of the weapon is 1 at
`LOINotify(true)` (`0x0120c630`) and fades with the cube of the time gone (`0x0120c770`). The renderer did not read it, and
the cooked weapon had only its paint.

On the PC the same number is the parameter `LOI_Strength` of the weapon's materials. Read in the packages, the emission of
all twelve weapon materials that have it is the same graph:

    red light = 2 x k x specular map x clamp(LOI_Strength, 0, 1)

| k | Weapons |
| --- | --- |
| 1 | M95 |
| 3 | Colt 1911, Beretta M93R |
| 4 | FN Minimi, Neostead, G36C, Taser |
| 5 | Glock 18, FN SCAR, Remington 870, MP5K |

The Colt of Miller, the sight of the M95 and the ammunition do not have the parameter.

## Change
- `me_loi_glow` reads that graph: the map, the colour, and that the map lies on the coordinates of the paint. Another
  graph gives no light.
- The weapon cook writes the map at half the size of the paint, and one more material row (`kMeLoiGlow`) with the name of
  its material and the colour. No section draws that row.
- `me_weapon_red` gives the number of a weapon, and `draw_red` that of a drawn row.
- `Renderer::draw_loi_glow` draws the triangles of the weapon a second time with `tex_add_f`, the program of the lamps. It
  adds the light in linear space, as the PC does.

## Why it is safe
At 0 the renderer makes one comparison for each drawn row. Only weapons get another value. A weapon cooked before this
change has no row and stays as it was. The second draw passes the depth test on the same triangles: `tex_v` and `tex_char_v`
compute the position with the same five instructions in the same order (read in the compiled programs).

## Proof
- `me_sp01_vita_factory_npcs_*`, on the retail data: the script event `WeaponLOINotifyON` with half a second gives the
  renderer 1 for that gun and 0 for every other row, .875 after a quarter of a second, 0 at the end, and 0 after
  `WeaponLOINotifyOFF`. The first version of the change failed here, because it waited for material instances that the
  script does not make in our runtime.
- `me_material_loi_glow_reads_the_red_of_a_weapon` and `me_loi_glow_row_belongs_to_the_material_of_its_name`.
- Host pictures of the Colt and the SCAR at 0, .5, .875 and 1, with the arithmetic of `tex_add_f.cg`.
- The half size map against the full one, on a weapon 600 pixels wide: the mean red differs by less than 1 of 255, a pixel by
  7 to 8 on average.

- Against three pictures of the PC (Edge_p, a policeman with the Colt, `LOI_Strength` held at 0, .5 and 1, 25 December). The exposure
  was still moving, so it was taken from the wall behind the gun, after the tone curve in force was undone. In linear light the red
  of the PC is 1.92 (slide) and 1.98 (grip) times stronger at 1 than at .5; the graph says 2. With the lowest exposure that the
  volume allowed at that moment (.655 squared) our light gives these medians of the red channel:

  | | PC | Ours |
  | --- | --- | --- |
  | Slide, .5 and 1 | 123, 203 | 122, 205 |
  | Grip, .5 and 1 | 55, 98 | 59, 109 |

  The exposure itself cannot be read on the PC. That it stood at its lower limit is COMPUTED from the slide, so the pictures prove the
  form and the doubling of the red, not its absolute strength.

## Gain
| Case | Host | Vita |
| --- | --- | --- |
| Texture memory, Colt | 22 KB | not measured |
| Texture memory, SCAR | 44 KB | not measured |
| Draw calls of a red gun | 1 for each material with the parameter | not measured |
| Draw calls at 0 | 0 | not measured |

## Limits and reuse
- The weapons must be cooked again. No game was played with this change, and no Vita build was made.
- `LOILastUpdateEffectAmount` stands for the material instances. If the script makes them one day (`GetNumElements`,
  `0x00d196f0`), the number stays the same.
- The other red objects are the ones of Runner Vision in the levels. They were drawn already, from `ActualLOILevel`, with the
  materials of the level ([rule-material-looks.md](rule-material-looks.md)). They do not use this path.
