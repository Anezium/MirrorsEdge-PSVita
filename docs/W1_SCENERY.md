# W1 scenery checks

The W1 combat cook uses the owner's edition throughout. Follow [the PS3 and
Xenon setup](COOKED_PS3.md) to prepare the packages, texture cache and host
build. Keep each output directory outside the checkout. Install the VSC, its
VSL and the generated textures together. The texture table and the scene
digest both change.

## Material choices

Seven light cards use the instance override `FalloffTexture03`. Six reference
`SunLightBeam_Mask` and one references `SunLightBeam_Mask_test`. The previous
sample, `DustPanner_01`, is the moving overlay in the parent shader. Using it
alone illuminated the edges of the entire trapezoid. The single-sample Vita
material keeps the authored silhouette and the existing additive blend.
The moving dust overlay is omitted.

The two river planes in VoT_04 inherit `TilingPaper_Mat` from their mesh.
Their component slots specify `BloodAndWater_Mat`. The expression list
exposes a detail normal and a cube. The compiled texture table includes
`TER_Queen.QMeatGround_DM`, which supplies the surface color. The Vita proxy
is static and opaque. It omits refraction and ripples. This override only
applies to the observed paper/river pair.

The PS3 and Xenon scene censuses matched byte for byte after conversion.
Compared with the earlier cook, only those nine rows changed. Both editions
resolved 187/187 materials and loaded 87/87 preview textures. The PS3 log
still reports the same seven package link errors, one missing mesh instance
and one section without a material as the earlier cook.

## Combat terrain

The 36×32 combat grid previously used a 2048×1024 BC1 texture. The bake took
the 256×256 source mips for all three layers. The new 2048×2048 chain takes
the 512×512 sources and keeps a minimum of 32 texels per quad on Y. The
additional 1024 rows follow the integral of the two painted layers over the
base moss. X, lighting UVs, world positions, collision and material count
stay unchanged.

Each four-quad component band uses a constant texel density so simplified
triangles can skip internal rows without changing the mapping. Ordered by
increasing Y, the measured densities were 44, 64, 100, 128, 56, 32, 40 and
48 texels per quad. A trial that varied the density inside a component had
up to 28 texels of interpolation error in LOD2 and was discarded.

## Reproduce the checks

Run the following on a POSIX host from the checkout. Set `BUILD` to an
absolute directory containing the host build and `OUT` to a new private
directory. `PS3_PACKAGES` and `PS3_TFC` point to the unpacked packages and
the disc's COOKEDPS3 directory. The optional row check links the same scene
and LOD readers as the game.

```bash
cmake --build "$BUILD" -j3 --target amr_meshes amr_textures \
    amr_scene_lod_build amr_scene_lod_proof amr_scene_qualify
python3 -B tools/cook_w1_combat_scene.py --ps3 --build "$BUILD" \
    --packages "$PS3_PACKAGES" --tfc "$PS3_TFC" --out "$OUT"
c++ -std=c++17 -O1 -Isrc tools/check_w1_terrain_lods.cpp \
    src/vita/scene_lod.cpp src/vita/scene_file.cpp src/vita/camera.cpp \
    "$BUILD/libamr_core.a" -lz -llz4 -lzstd -o "$BUILD/check_w1_terrain_lods"
scene="$OUT/scene/W1Combat.vsc"
"$BUILD/check_w1_terrain_lods" "$scene"
while read -r view x y z yaw pitch fov; do
    "$BUILD/amr_scene_lod_proof" "$scene" "$OUT/scene/vita-textures" \
        "$OUT/$view" "$x" "$y" "$z" "$yaw" "$pitch" "$fov" \
        0 0 1 1 0 --render-cull positive
done <<'VIEWS'
f899 -155449.66 -88573.03 -131581.64 21.30 0 90
f1619 -152083.45 -87916.59 -131321.53 -111.59 0 90
f1979 -149681.95 -87910.14 -130944.27 0.02 0 90
f2339 -149085.25 -88315.85 -130964.95 87.38 0 90
f2609 -148802.52 -87966.27 -130962.80 -158.14 0 90
f3149 -148915.00 -89283.18 -130906.95 119.64 0 90
ground -150560.00 -88014.94 -130960.00 0 -35 75
f1049 -152865.08 -87902.08 -131398.11 0.0165 0 90
f3479 -149189.52 -88847.82 -130929.08 -29.124 0 90
VIEWS
```

Compare `on.png` at f899 for the river, at f1979 for beam edges and at
`ground` for the path. Use the same proof executable on the earlier VSC
and VSL pair to hold the W1 post-processing constant. The row check
examines all three LODs, including clusters outside these camera views.
Both editions measured zero row interpolation error on 1856, 961 and
630 terrain triangles respectively.

## Host measurements

The PS3 comparison used the earlier disc cook and the updated scenery.
The seven standard views end at `ground`. The two additional views come
from the Vita replay. The numbers below exclude characters, effects and
UI. Hardware frame time still requires a console run.

| PS3 scenery | Earlier | Updated |
| --- | ---: | ---: |
| Estimated texture upload, bytes | 52,808,208 | 54,239,088 |
| Estimated geometry, bytes | 54,931,566 | 54,931,566 |
| VSC bytes | 55,126,668 | 55,126,684 |
| VSL bytes | 45,394,387 | 45,394,327 |
| Batches across seven views | 921 | 921 |
| Selected triangles across seven views | 2,139,487 | 2,139,480 |

For a separate detail check, a temporary host-only 4096×4096 uniform bake
of this actor used the same three 512×512 layer inputs. The 960×544
software renders used the same W1 grading and LOD options. The rasterizer
identified 1,845,744 pixels owned by the combat terrain across all nine
views, with matching coverage before and after. Their mean absolute RGB
difference from that high-resolution bake fell from 6.26 to 3.69 on a
0–255 scale. This measures agreement with the denser bake. An original
UE3 capture would be needed to assess accuracy against the game itself.
