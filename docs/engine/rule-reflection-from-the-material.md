---
title: Use the material graph to cook the reflection and highlight for each view
kind: rule
scope: engine
status: host-proven
commits: [bf7cc2eb3, 4494c76b6, 5dd4d6739, 3b950742d, 6e29fd741]
files: [tools/me_diffuse_material.h, tools/me_mirror_cook.h, tools/me_mirror_pack.cpp, tools/me_sp01_cook.cpp, tools/me_mirror_rows.h, tools/me_stream_cook.cpp, src/vita/mirror_file.h, src/vita/level_resident.cpp, src/vita/render_reflections.cpp, shaders/tex_reflection_v.cg, shaders/tex_reflection_f.cg, tests/unit/test_me_reflections.cpp]
games: [Mirror's Edge]
---
## Problem
Glass, wet surfaces and metal keep the same highlight as the eye moves. The Office lobby floor, railings
and brushed metal lose the bright reflection of the windows.

## Cause
The base cook stores the [average of the cube](rule-sky-reflection-colour.md) and the
[average highlight](rule-highlight-of-the-light-map.md). The PC evaluates the graph with the
reflected eye direction in the tangent frame. The cube can enter through SpecularColor alone.
A floor can also have a highlight without any cube.

## Change
With `me_sp01_cook --mirrors`, evaluate the graph at 64 positions for each of 64 × 64 directions on
the front hemisphere. Each cube node uses its own six faces. Fresnel uses the cosine of the view angle.
The highlight uses the sum of `max(0, R dot D) ^ (SpecularPower + 1)` for the three light map directions.
A scalar opacity following one Fresnel power has its own facing value, change and exponent.

The additional BC1 image stores the square root of the normalized directional response. A fit per colour
channel replaces the baked contribution with `base + (at + by * base) * (sample² - mean)`.
The catalog keys each response by the final material and image names. Each vertex has a tangent frame
encoded in four signed bytes. The sign of the quaternion's last component records handedness.

After `me_stream_cook` and `me_stream_pack`, run
`me_mirror_pack levels.vlp chunks chapter-directory levels.mirror`. The deployment packer does this
when it finds a reflection table. It repeats the pack's vertex weld and writes the frames in that order.
`cook.sh` and `chapter-cook.sh` cook with `--mirrors`, so each streamed chapter of a release has the file.
The VMR4 file holds the source digests, material tables, swizzled images and a frame stream per participating
level. A level read fills the corresponding span of a second vertex stream.

## Why it is safe
The feature is off by default. Only `reflections.flag` enables the optional file beside the streamed pack.
The planar mirror switch remains independent. Missing resources, a different cook identity, invalid ranges
or a failed frame read leave the original shader in use. The optional shader replaces the existing opaque
or alpha draw. It creates no extra scene or draw. Both vertex and atlas lighting keep their original data.

## Proof
A zero-filled vertex frame selects the identity quaternion before normalization.
`me_mirror_zero_turn_has_the_identity_frame` checks the resulting direction.
The Vita shader compiler produced a 656-byte vertex program with this guard.

The Office E2 cook with shared textures reproduced all 528 g21 files byte for byte with and without
`--mirrors`. The one-zone packing fixture reproduced the 76,292,660-byte VLP3. Its 3,905,704-byte sidecar
covers 4,554 source draws, 369 material and texture pairs and 209 images in nine levels.
The 571,816 image bytes include alignment. The runtime frame pool needs four bytes per vertex of capacity.

`me_mirror_` tests check the graph, BC1 reconstruction, scalar glass opacity, frame axes, bad files and
the disabled selector. Set `ME_REFLECTION_SCENE` to an Office E2 scene with the optional tables. For the
single-zone streaming check, point `ME_REFLECTION_BASE` and `ME_REFLECTION_PACK` at the matching g21
and new VLP3 files. Keep the optional file beside the latter.

## Limits and reuse
The fit, BC1 quantization and flat mesh normals are approximations. Welded vertices share one frame.
Patterned opacity stays baked. The three lobes share the existing irradiance, so independently coloured
directional light maps and normal-map perturbations remain outside this path. Movers, decals, masked,
additive and lamp-lit draws and material replacements retain their existing handling.
The measurements above describe source data before visibility and LOD selection. No matched PC frame
comparison or hardware frame-time measurement has been made for this feature.
