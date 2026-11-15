# Directional lightmaps: bounded diffuse reconstruction

BN implements the two-coefficient **flat tangent-normal** static diffuse path.
The cost follow-up at the end records the current batching/transfer path.
It fixes the bright colour-only approximation; it does not certify the full
original material/post-process pipeline or hardware appearance/performance.

## Evidence and constants

The owned-disc cook's `FLightMap2D` has normalized RGB colour in slot 0,
three **unsigned** maximum-component basis intensities in slot 1, an empty
slot 2, two scale vectors, and CoordinateScale/CoordinateBias. Both atlases
have SRGB=false; diffuse textures such as IntSmallProps_DM have SRGB=true.
The serialized values, not texture-name guesses, supply the renderer scales.
The UV affine transform remains baked per component, once (AU).

A private run of the original recompiled Mac executable dumped its executed
Xenos shaders under `mac-run/bn/shaders`. In shader 0D3D13D29EA43BAF,
instructions 10/21–24 scale both atlas samples, square the clamped tangent
basis projections, and take their dot product. Shader 13AB4BBDDE5BB96F has
the same sequence at 15/24–31. These observations establish the combination,
not which material/draw uses each program; draw constants were not captured.
No recompiled C++ or proprietary shader code is included here.

The RNM basis has z=1/sqrt(3) for all three vectors. For the existing renderer's
implicit tangent normal (0,0,1), each squared projection is exactly 1/3:

    irradiance.rgb = colour.rgb * colourScale.rgb
                   * dot(direction.rgb, directionalScale.rgb / 3)

This is the flat-normal specialization, not a world-normal dot product and
not signed `direction * 2 - 1`. The basis is documented by the original
[Valve shading presentation](https://cdn.steamstatic.com/apps/valve/2004/GDC2004_Half-Life2_Shading.pdf).
Epic's [FLightSample coefficient description](https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Engine/FLightSample)
also documents normalized average colour and per-basis maximum components.
No arbitrary exposure, ambient floor, fog or display brightness is added.

Xbox PWL transfer breakpoints/slopes/offsets come from the recompiled build's
local `rexglue-sdk/src/graphics/xenos.cpp` functions PWLGammaToLinear and
LinearToPWLGamma, which cite the public
[Valve Xbox colour conversion](https://github.com/ValveSoftware/source-sdk-2013/blob/master/src/mathlib/color_conversion.cpp).
The 8/10-bit denominators are 255/1023; the 1024 divisor and floor correction
implement the integer approximation. The output truncation follows that SDK's
Direct3D-disassembly model. `lightmap_math.h` is the host reference; Cg uses
an algebraically equivalent vector form. This is **transfer**, not tonemapping.
GXM's A8B8G8R8 surface stays GAMMA_NONE: the lit fragment explicitly decodes
SRGB-tagged diffuse RGB, lights in linear space, then encodes its output.
Alpha is never gamma converted. Audit diffuse-only/white phases bypass transfer.

## Converter and rendering

Colour-only deduplication discarded 75 distinct directional scale states.
Batch identity now includes both textures and both exact float scale vectors,
without rounded decimal keys. This level has 77 lightmap entries / 150 draws
(previously 2 / 69); all 242 component scales survive. Geometry, triangles,
per-component chart UVs, material tiling and bindings are preserved. The file
still uses VSC v3; no reader/layout migration is necessary. Regenerate the VSC
as well as deploying the paired executable and regenerated tex_lit_f.gxp.

Both atlas samplers are bilinear. The diffuse remains bilinear, mip 0;
the shader samples three textures, one pass. The default host preview now uses
these same lighting/transfer equations and half-precision stored UVs, replacing
its unrelated face light, fog, exposure, clamp and ambient offsets.
`amr_meshes --lighting-before` explicitly restores the old colour-only batch
key and old Vita lighting math (including point lightmap sampling) for controls.
It reproduces the retained BJ scene byte-for-byte; it is not the old host preview.
Software raster culling, blend sorting/alpha approximations and absent characters
still mean this is a lighting diagnostic, not a GXM pixel-equivalence test.

## Boundaries

* The cook's five ModelComponents are placeholders with Model=None and zero
  elements/nodes (see SCENE.md); no verified BSP atlas bindings were recovered.
  BSP and seven unbound components retain the neutral white-lightmap path.
  No nearest-neighbour atlas assignment or invented ambient SH is applied.
* The original has SH/light-environment shader variants and post-processing.
  Their live constants, per-draw policy, film/tone/LUT/bloom and display gamma
  settings were not recovered. The output currently clamps to the display
  range; no generic UE3 tone curve is substituted for Alice's unknown curve.
* Normal/specular material graphs are still absent. Flat-normal reconstruction
  supplies the correct scalar for that explicit restriction, not normal-map
  directionality. Diffuse gamma conversion is after the hardware filtered
  sample, whereas an exact Xenos fetch may linearize taps before filtering;
  that ordering and DXT/half precision remain GPU qualification work.
* The original Mac reference has turquoise artifacts and unequal cameras.
  The comparison is appearance evidence, not an exact fidelity acceptance.

## Cost and validation

Source estimate: 3 bilinear TEX instructions (up from 2; 12 vs 5 logical taps,
because the old atlas was point sampled), about 40–60 vector/scalar ALU operations with both PWL conversions, versus
roughly 5–8 previously; branch/predicate lowering is compiler dependent.
No per-pixel normal normalization or extra pass, no new texture bytes (both
atlases were already uploaded), one additional float4 uniform. The compiled
fragment grows 568 -> 1296 bytes (first scalar draft was 3280). The atlas-scale
batch split adds 81 draws; no hardware frame-time acceptance is implied.
The firmware compiler succeeded in a private Vita3K copy; the VPK links.

Host tests cover all component scales, geometry/material vertex and triangle
multisets despite batch reorder, chart UV placement, unsigned directional
weights, Xbox transfer anchors/monotonicity, third sampler and scale uniforms,
and unchanged audit phase boundaries. See REPORT-BN.md for artifact paths,
commands, region metrics and before/after gameplay identity.

## Cost follow-up from ff8b4f3

This section supersedes the initial uniform-scale batch and integer-transfer
implementation above. The on-disk VSC and VTEX files stay byte-identical.
`batch_lit_scene` expands both float32 cooked scale vectors into a second
24-byte vertex stream at upload, folds direction / 3 once, and combines
compatible opaque/masked draws. Atlas pages, material flags, live bindings and
uint16 index limits remain boundaries. Translucent draws retain their original
vertex/index ranges and centroids for sorting: 150 -> **83** submitted draws,
64 opaque/masked plus 19 translucent, rather than 69 with unsafe alpha merging.
The 106,318 vertices and all 108,887 triangles plus scale values pass a canonical
bitwise comparison. The scale stream adds 2,551,632 bytes (about 2.44 MiB).
Varyings are float32 (`texcoord_pack_format=0`), not half or byte scale indices.

Lighting still uses three native bilinear DXT texture reads, unchanged texture
bytes and unchanged filtering order. Predecoding diffuse texels was deliberately
avoided: decode-before-bilinear differs from BN's decode-after-bilinear at edges.
The cost path instead replaces expensive integer PWL operations with four-piece
max/min expressions. Decode interpolates the exact 0,64,96,192,255 input anchors,
using 515/1023 at 192 (midpoint of the original discontinuity); its dense float32
sweep bound is 2.01/1023. Encode removes explicit floor and lets the UNORM display
quantize; its pre-quantization difference from the reference is <1.01/255.
These are explicit bounded approximations, not a new exposure or tone curve.
The exact original transfer functions remain as test/reference functions.

Compiled firmware GXP counts (not estimates from Cg source): fragment primary
79 -> **59**, secondary 5 -> **0**; vertex stays **12** primary / 0 secondary.
Fragment size 1296 -> 1080 B; vertex 396 -> 448 B. Both have three texture reads:
one nondependent prefetch plus two explicit USSE SMP instructions. Three bilinear
reads still mean 12 logical taps. `tools/gxp_cost.py` reproduces the counts;
header offsets/opcode provenance is the public Vita3K `gxm/types.h` and
`usse_translator_entry.cpp`. Instruction counts are not cycle measurements.

Host proof at the four original BN viewpoints has max **1/255 per RGB channel**,
mean absolute error 0.0298–0.0523 byte values. Batching with the exact transfer
also has max 1, from interpolation/operation-order rounding near integer output
steps. No triangle or scale is dropped. The preview now draws opaque first and
sorts translucent draws without writing depth, matching production ordering;
both reference and candidate use this fix. The previous preview interleaved
glass and opaque draws and produced an artificial 84-byte window discrepancy.
That diagnostic failure is not used as a fidelity result. Host raster/quantizer
checks do not certify a hardware pixel bound; output rounding on GXM remains a
qualification limit. Rebuild both lit GXPs with the executable; no data rebuild
is required. See REPORT-BN.md / amr-data/bn-cost-proof for the measured artifacts.

Calibration from the supplied 31.95 ms frame / 11.39 ms wait: a planning estimate
is **25–28 ms/frame**, **4–8 ms GPU wait** (about 10–13 ms of the former 16 ms
increment remaining). This extrapolates reduced fragment work and batching;
texture/interpolator/bandwidth cost is not linear in instruction count. The
same paced hardware route must measure the actual saving; no device was used.
