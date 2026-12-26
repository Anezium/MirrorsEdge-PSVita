---
title: Reuse distortion fields and reflection programs across consecutive draws
kind: perf
scope: engine
status: host-proven
commits: [44bad6953986f6bdd1f117ce09d0bedfbe3c2a8d]
files: [src/vita/render.cpp, src/vita/render.h, src/vita/render_surfaces.cpp, src/vita/render_surfaces.h, src/vita/render_mirror.cpp, src/vita/render_second.cpp, src/vita/render_reflections.cpp, src/vita/render_pipeline.cpp, tests/render/surfaces.cpp, tests/render/test_surfaces.py, tests/render/replay_surfaces.cpp]
games: [Mirror's Edge]
---
## Problem
Four draws on Avenue bound the same displacement field four times and shared one set of buffers with the preceding frame.
At the checkpoint, moving UVs accounted for one draw of 14 triangles. The plastic dividers added four distortion draws
of 4,692 triangles in total, a full-screen clear and a full-screen resolve.

## Cause
The two divider materials have identical field bytes and sampling parameters. The renderer keyed uploads by material
identity and bound the field for each draw. With the [GPU pipeline](perf-gpu-pipeline.md), reusing the same scratch
buffers could stall submission until the previous frame finished. The accumulation pass also inherited the forced
depth store from the opaque pass. Elsewhere, the planar mirror rebound both programs for every ordinary material draw.

## Change
- Test the entire streamed group against the current frustum, applying the mover transform. Skip the two extra scenes
  when no field survives. Apply the same visibility test to the surface that displays a planar mirror.
- Share adjacent fields when their bytes, scale, tiling and pan agree. Remember immutable uploads per bank with weak
  references. Reuse unchanged matrices and moving UV uniforms within the same program and projection.
- Allocate a second bank of two colours and 64 fields in `USER_RW_UNCACHE` only when the first still has a reader.
  Track the last fragment submission for each bank. On allocation failure, wait for the single bank's reader.
- Disable forced depth storage only on the accumulation pass. Both accumulation and translucency load opaque depth.
- In the mirror view, bind only changed vertex and fragment programs. In the main view, skip repeated opaque
  reflection selection for consecutive static draws of the same material and lightmap, excluding lamps and decals.

## Why it is safe
Accumulation disables depth writes and keeps stencil. The original depth store policy still applies to translucency
and post-processing. Lists longer than 64 draws keep the original admission order and field identity rules so clipping
cannot admit a previously excluded field. Reflection runs retain draw order. People, haze and added light invalidate
the mirror program cache. The changes leave the shaders and feature switches intact.

## Proof
Run `python3 -B tests/render/test_surfaces.py` for bank retirement, field equality and lifetime, program transitions
and compiled shader budgets. The private probe in `tests/render/replay_surfaces.cpp` uses streamed scene cooks with
shared textures and mirrors. It checks each rejected field against its published indices and compares the ordered
opaque reflection draws and programs with and without the shortcut, under both reflection settings.

## Gain
Host replay used 960 by 544 pixels, a 90 degree horizontal field of view and baked transforms. The eight headings
at each checkpoint were 45 degrees apart. The mirror probe faced the plane from 120 units away.

| Work counted | Host, before → after | Vita |
|---|---|---|
| Avenue, checkpoint | Field binds 4 → 1, matrix uploads 4 → 1, resolves 1 → 1 | Unmeasured |
| Boat, CarDeck, eight headings | Field draws 64 → 9, resolves 8 → 4 | Unmeasured |
| Factory, Arena, 150 static opaque mirror draws | Vertex binds 150 → 2, fragment binds 150 → 8 | Unmeasured |
| Factory, Pursuit, 141 static opaque mirror draws | Vertex binds 141 → 2, fragment binds 141 → 8 | Unmeasured |

The opaque selector skipped 256 repeated selections at CarDeck and 70 in the Scraper lobby, or 168 and 65 with
`reflections_strong`. Host selector timings varied by scene. These counts do not establish a frame-time gain.

## Limits and reuse
At 960 by 544 the optional bank needs 4,308,992 bytes of main memory. A visible field still requires two extra
scenes and a resolve. The replay omits gameplay visibility, material replacements, lamps and characters. For a device
comparison, run the same route with moving UVs and distortion separately and together. Compare frame times with
the renderer's field uploads, waits, resolves, program binds and CPU submission times.
