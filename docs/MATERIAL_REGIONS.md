# Offline material-region attribution

The scene converter batches components that share an atlas and colour scale.
That does not make their chart rectangles interchangeable. `lightmap_for` keeps
both the shared table index and the component's cooked `LightMapBinding`;
`add_mesh_section` bakes UV2 from that component binding. UV0, positions,
normals, indices and batching stay unchanged. The renderer and OBJ preview
consume already baked UV2 and must not apply a table UV transform again. Table
UV scale/bias fields remain readable for older scene compatibility; they are
not the source of per-component chart coordinates after batching.

The previous converter used the first component's table UV scale/bias for all
components sharing that table entry. A regenerated old scene matched the
hardware input byte for byte. Correcting the chart source changed only UV2
bytes, including real triangle samples that previously read unrelated black
atlas texels. This is a cooked-data contract correction, not a brightness or
original-game fidelity adjustment.

`amr_scene_lightmap_tests` includes production converter code and verifies two
synthetic chart rectangles in one batch, unlit/static/bound serialization, and
an end-to-end conversion using real cooked collection components
`StaticMeshActor_0_SMC` and `StaticMeshActor_110_SMC`. Their 16 and 400 source
vertices share an atlas and colour scale but require different chart transforms.
The test checks every matching emitted vertex and the unchanged geometry,
indices, diffuse UV, normals, draw count and binding assignments against the old
scene. It requires `AMR_PACKAGE_DIR`, `AMR_TEXTURE_DIR` and `AMR_BOUND_SCENE`.
`AMR_CONVERTED_SCENE` optionally checks an existing candidate instead of invoking
the converter; checking the old scene is a negative control and must fail.
Existing scene-binding tests separately cover V2/V3 readers and live door TRS.

`amr_scene_pixel_probe` attributes static geometric ray intersections to exact
scene draws/triangles, diffuse UV/RGBA, atlas UV/RGB and the current shader's
lightmap multiplier. Example (paths are private local inputs):

```sh
amr_scene_pixel_probe scene.vsc textures --camera 35918.30 1728.23 116849 -104.0625 0 70 \
  --pixel 900 450 --pixel 50 300 --pixel 700 200
```

Coordinates are pixel centers in the 960x544 viewport; near/far are 16/20000.
Diffuse uses base-mip linear repeat and lightmaps use base-mip point repeat,
matching the current submission settings. Both windings are retained and
masked alpha rejection is annotated. Bound draws are skipped because the file
alone does not determine live visibility or transforms. This tool does not
rasterize, render Alice, emulate GPU fetch/precision or evaluate a material graph.
An intersection is a candidate surface, not proof that hardware displayed it.

A dark diffuse can remain dark with correct lightmaps. `IntSmallProps` contains
very dark diffuse RGB and opaque consumers whose alpha is material data; do not
restore alpha rejection to remove those silhouettes. Wallpaper uses effective
material parameters beyond texture selection (`BasicTexCoord=32` is present on
`Short_IntWallSet_A_Mat_INST`). Its scalar alone does not prove enabled graph
switches or the final shader coordinates; cooked parent graph links are partly
absent. Specular/reflection/transmission, exact lightmap reconstruction, BSP
atlas recovery, and original-game material fidelity remain separate work.
Missing hair or unsimulated cloth likewise cannot be diagnosed from a black
pixel as a diffuse/lightmap failure.
