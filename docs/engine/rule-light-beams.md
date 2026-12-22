---
title: Compute beams of light per pixel and add them to the decoded frame
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [85b834f5]
files: [src/core/me_beam.h, tools/me_beam_material.h, tools/me_diffuse_material.h, tools/me_sp01_cook.cpp, src/vita/render.cpp, shaders/tex_beam_f.cg, shaders/tex_beam_noise_f.cg, shaders/tex_add_f.cg]
games: [Mirror's Edge]
---
## Problem
In the corridors and the office of Flight, pale wedges with hard diagonal edges hung in the air beside the lamps and
over the doors. They did not match the light on the walls. Every zone of Flight had them.

## Cause
A lamp has a cone of light in the air: a plain mesh with an additive material. The cook had no translation for additive
materials (`blend-not-compiled`). It drew the first texture of the graph with the UVs of the mesh, at 12% and without
exposure. The PC does not use those UVs. It computes the cone per pixel:

| Term, PC shader `0x3efd3b1` | |
|---|---|
| shape | two soft textures, read where the reflection of the eye points, so the rim is always soft |
| near a surface | fades over the last 250 to 500 units, from the depth of the scene |
| near the eye | fades below 200 units |
| sum | linear light, added before the colour curve |

Shafts through windows (`Godray_Generic_Animated`) use two moving layers of noise with the same two fades.

## Change
- **Recognition.** The cook evaluates the material graph and compares numbers with the three formulas (cone, shaft,
  card). No material name is involved. A value without an exact code is refused with a diagnostic, never rounded.
- **Depth.** A tile renderer cannot read the depth of the scene inside its own pass. The cook measures the free room
  along the three axes at each vertex, and the pixel program walks the eye ray to the nearest wall of that room.
- **Through a wall.** Half of a cone or more can be behind the wall that it lights. Rooms are measured from the side of
  the lamp, and a corner behind the wall gets a negative distance, so the light ends on the wall.
- **Sum.** The frame holds 8-bit encoded colour. The programs read the frame, decode, add, encode and write.
  The decode is the exact inverse of the encode: where no light falls no value changes.
- Other additive surfaces without view terms, such as lamp glass, are baked as emission times opacity and added the
  same way.

A program can read the frame only if it is compiled with `shark_init` (compiler extensions), an entry point marked
`__nativecolor` with a `__regformat` output and a `FRAGCOLOR` input, and is created with
`SCE_GXM_OUTPUT_REGISTER_FORMAT_DECLARED` and no blend info.

## Why it is safe
Only additive materials change. The vertex keeps its 24 bytes and its position; the last twelve bytes, light map UVs in
other draws, hold the frame and the room. Batching and levels of detail copy them as they are. **Any other level format
must copy bytes 12 to 23 of these vertices and the material flags without a change.**

## Proof
Eight unit tests `me_beam_`, `me_material_graph_additive_light_is_emission_times_opacity` and
`me_path_view_beam_fades_before_a_wall_that_its_room_knows`, all with made-up data.

Pictures of `me_path_view` on the pixels that additive light covers, through the grade, against the PC game at the same
cameras (E0). Mean distance, 0 to 1:

| Camera | Before | After |
|---|---:|---:|
| `i06` corridor | 0.082 | 0.059 |
| `i07` corridor | 0.132 | 0.081 |
| `i09` second corridor | 0.107 | 0.088 |
| `i10` door at the end | 0.049 | 0.025 |
| `i11` | 0.089 | 0.055 |
| `i14` back into the corridor | 0.127 | 0.064 |
| `i17` hall | 0.102 | 0.088 |

`i02` and `i13` are .008 and .015 further away: there the old haze hid a surface that is too dark. The measured room
against the exact depth of the same picture: a mean of .0005 to .005 in the corridors, .032 at the worst camera (`i14`).

## Limits and reuse
- Doors and lifts do not shorten a beam, and a room is a box: an open door in it gives an error of up to .2 on a few
  pixels.
- A cone that goes through a wall is not drawn in the room behind.
- The light that a lit additive glass reflects is left out (`additive-reflected-light-dropped`).
- The long shafts of the office are not visible from the path of the player, so their pictures are not compared.
- Not measured on a console yet.
