# GXM renderer and free camera on the Vita (M3)

Status: the level's converted geometry draws on Vita3K from a free camera. It has
not been run on a console. Vita3K frames are not console measurements.

`src/vita/render.{h,cpp}` is a small GXM renderer; `src/vita/scene_app.{h,cpp}`
runs the scene loop; `src/vita/scene_file.{h,cpp}` reads the converted level;
`src/vita/camera.{h,cpp}` is the camera and matrix math. The headless world run
in the same executable is unchanged when `run.cfg` does not ask for scene mode.

## Run mode

`ux0:data/amr/run.cfg` gains one key:

    mode=scene      # draw the level with the free camera
    mode=headless   # the existing world run (also the default)

`mode` is removed from the text handed to `parse_run_config`, so all existing
keys (`ticks`, `input`, `every`, `dt`) keep their meaning. Scene mode does not
load the packages, link or run the world; it reads the scene and texture files
and renders. A `autoexit` marker makes it run 300 frames and exit (the Vita3K
runner's functional check); without it the loop runs until START is pressed.

    scene ux0:data/amr/Chapter1_L1.vsc: 106610 vertices 326985 indices
      66 draws 66 materials 56 textures; baked yes, Z-up yes
    scene bounds (33174 1149 116442)..(37045 2745 117248), load 8.0 ms
    render: textures 56 loaded, 4202496 B base levels, 4456448 B arena
    render: scene upload vertices 2558640 B, indices 653970 B, draws 66,
      triangles 108995
    render totals: 56 textures, vertex 2558640 B, index 653970 B,
      cdram 8650752 B, user 10481664 B, shaders 1172 B, draws/frame 67,
      triangles 108995
    camera start (36633 2159 116786) yaw -104.06 deg pitch 0.00 deg
    scene frames 300 in 5.00 s, frame ms min 10.81 median 16.65 p99 20.81
      max 20.82, 60.0 fps

These numbers are from the final Vita3K run; the heap lines (`mallinfo`) are in
`amr.log`.

## Memory layout

All GXM-visible allocations are memblocks created with `sceKernelAllocMemBlock`,
mapped with `sceGxmMapMemory` (except the two USSE regions, which use
`sceGxmMapVertexUsseMemory` / `sceGxmMapFragmentUsseMemory`).

| block | type | bytes | use |
| --- | --- | ---: | --- |
| `amr_display` x2 | USER_CDRAM_RW | 2,097,152 each | 960x544 A8B8G8R8 color surfaces, double buffer |
| `amr_tex` | USER_CDRAM_RW | 4,456,448 | 56 DXT1/DXT5 base levels, 16-byte aligned |
| `amr_depth` | USER_RW_UNCACHE | 2,093,056 | S8D24 depth, tiled, 960 samples/row |
| `amr_stencil` | USER_RW_UNCACHE | 2,093,056 | S8D24 stencil |
| `amr_vertices` | USER_RW_UNCACHE | 2,560,000 | scene vertices, 24-byte stride |
| `amr_indices` | USER_RW_UNCACHE | 655,360 | 326,985 uint16 indices |
| `amr_ui` | USER_RW_UNCACHE | 122,880 | font atlas, UI vertices/indices, clear quad, white texel |
| `amr_vdm`, `amr_vring`, `amr_fring`, `amr_fusse` | USER_RW_UNCACHE | 65,536 each | GXM context rings |
| `amr_patch`, `amr_patch_v`, `amr_patch_f` | USER_RW_UNCACHE | 65,536 each | shader patcher buffer and USSE code |

CDRAM is 8,650,752 B; user RW uncached is 10,481,664 B. The scene file (3.2 MB)
and the `.vtex` reads use the newlib heap only while loading; the vertex/index
vectors are freed after the copy. Texture base levels are copied into the CDRAM
arena one at a time and the `TextureData` is released.

## Shaders

`shaders/tex_v.cg` (vertex) and `shaders/tex_f.cg` (fragment) are the level pass.
The vertex program takes `aPosition` (F32x3), `aTexcoord` (F16x2) and a
`wvp` F32x4x4, and writes `vPosition`, `vTexcoord` and `vColor` (white).
`tex_vc_v.cg` is the optional vertex-colour variant (aColor, U8Nx4, 40-byte
vertex); the converted level has no colour stream, so it is registered but not
drawn. The fragment program samples `tex`, multiplies by `uTint` and the
interpolated colour, discards fragments with alpha below 0.5, and returns the
result. No lighting, no fog.

Compilation: `psp2cgc` is not installed on the build machine. The three GXP
images are compiled offline, once, with the firmware's own Cg compiler
(`SceShaccCg`, SDK 3.0.0, shacc r13225) through VitaShaRK by the small Vita tool
in `shaders/tool/` (see `shaders/README.md`). The GXPs are packaged in the VPK
under `shaders/` and loaded from `app0:shaders` (fallback
`ux0:data/amr/shaders`). Start-up verifies each program with
`sceGxmProgramCheck`, logs its size and that the fragment program uses discard:

    render: shader tex_v      360 B, discard no
    render: shader tex_f      428 B, discard yes
    render: shader tex_vc_v   384 B, discard no

Two patched fragment programs are made from `tex_f`: blending disabled (opaque
and masked) and source-alpha blending (translucent). The alpha test is inside
the program, so masked materials cut out in both.

Default uniforms are reserved per draw with
`sceGxmReserveVertexDefaultUniformBuffer` / `...Fragment...`; the WVP matrix and
the 4-float tint are written into those buffers. A persistent CPU uniform buffer
is not used (GXM's `sceGxmSet*UniformBuffer` is for shader uniform buffers, not
the default block).

## Textures

`.vtex` containers (docs/TEXTURES.md) are read by `read_vita_texture` and only
the **base mip** is uploaded. GXM linear layout is used: DXT1 -> `UBC1`, DXT5 ->
`UBC3`, RGBA8 -> the matching channel-order format (`A8R8G8B8` word ->
`U8U8U8U8_BGRA`, `B8G8R8A8` -> `U8U8U8U8_ARGB`), G8 -> `L8`. Linear layout needs
no twiddle pass and accepts the 1024x512/512x128 sizes; swizzled GXM layout
requires power-of-two dimensions and is not used. Min/mag filters are linear,
mip filter disabled, U/V address mode repeat. The level's 56 used textures are
4,202,496 B of base levels (43 DXT1, 13 DXT5; no RGBA8 in this level).

Mipmaps are not uploaded: GXM's linear mip chain layout differs from the
container's level padding, and the base level is enough for the M3 check. The
cost is aliasing at distance; a later step can repack the chain or use swizzled
power-of-two textures.

## Camera

World is UE3: X forward, Y right, Z up, 1 unit = 1 cm. `Camera` starts at
`PlayerStart_0` from the level: location (36633, 2159, 116785.54), rotation
(pitch 0, yaw -18944, roll 0). Rotators convert with
`radians = rotator * pi / 32768` (65536 per turn). Yaw turns about +Z, pitch
about the horizontal right axis; roll is ignored (the level's start has none).

Input: left stick moves forward/strafe, right stick looks (yaw/pitch), L1/R1
move down/up. Speed 800 UE units/s, 2.4 rad/s look at full deflection, 18%
dead zone. Movement is free-fly: forward includes pitch, strafe stays
horizontal, up is world +Z.

Basis: `forward = (cos yaw cos pitch, sin yaw cos pitch, sin pitch)`,
`right = normalize(cross(world_up, forward))`, `up = cross(forward, right)`.
This is a right-handed camera basis over the UE world axes. The view matrix is
the transpose of the usual column-vector view matrix because points are row
vectors: `clip = world * view * projection`.

Clip space: GXM uses OpenGL-style NDC (`x,y` in [-1,1], `z` in [-1,1]); the
projection is the GL perspective, `fov_y = 60 deg`, near 16, far 20000 UE units.
This was checked on the host: a point 1000 units ahead maps to NDC (0,0,0.9696,
w=1000), 100 units right maps to x=0.0981, 100 units up to y=0.1732.

## Draw list

Each `.vsc` draw is one `sceGxmDraw` with a 16-bit index range and a vertex
stream based at `first_vertex`. The whole 2.56 MB vertex blob and 0.65 MB index
blob are uploaded once. Opaque and masked draws run first, translucent last
(depth write off, source-alpha blending). Material state:

* two-sided flag: cull none; single-sided: `CULL_CCW` (the converter's triangle
  order is clockwise seen from the normal side, so CCW culling drops back faces);
* masked: alpha test in the fragment program;
* translucent: blend variant, depth write disabled;
* `texture_index < 0`: 8x8 white texture with tint 0.55 (the five unresolved
  materials draw flat grey).

Draws are sorted by texture in the file, so texture changes are minimal. The
clear pass is a full-screen quad with the same shader pair, white texture and
the sky tint, drawn with depth test ALWAYS and depth write enabled at z=1; it
also initialises the depth buffer to 1.0.

## Frame loop

`sceGxmInitialize` uses double buffering and two display sync objects, a 960x544
`A8B8G8R8` linear color surface per buffer and the tiled depth surface above.
Each frame: wait for the previous display (`sceGxmDisplayQueueFinish`), begin the
scene, draw the clear/scene/overlay, end, queue the display entry, wait for
vblank in the display callback. The debug overlay uses a generated 128x32
5x7 font atlas and an orthographic WVP; it is submitted every frame, but it did
not appear in the Vita3K window capture (see Limits), so the frame times below
come from `amr.log`:

    scene frame 60 15.21 ms (interval 16.82 ms, 59.5 fps)
    ...
    scene frames 300 in 5.00 s, frame ms min 10.81 median 16.65 p99 20.81
      max 20.82, 60.0 fps

## Visual check

Vita3K run `20261114-scene` (window captures
`../amr-data/vita3k-runs/20261114-scene/start_0.png` and `moved_0.png`): the
camera stands at PlayerStart_0 looking down the orphanage hallway. The floor is
wide dark wooden planks with visible plank seams, lit flat by the unlit shader.
On the left a panelled door with a carved frame and a stone pillar; the near
wall is stained plaster/wallpaper with large damp patches. On the right the
wall carries paintings and a bed/bench silhouette; the far wall is pale plaster
with vertical damp streaks. Two long white streaks run across the floor toward
the lower right; they are the unresolved light-beam/unknown-material geometry
(the scene converter draws those sections with the default material), not a
z-buffer error. The scene ends at the open side of the loaded two-package
hallway, as in the scene preview.

Camera check: holding W (the left stick's forward axis in the isolated Vita3K
config) for 2 s moved the camera 16 m forward; `moved_0.png` shows the camera
outside the hallway, looking at the end of the box, which also shows where the
streamed next room would attach. The log's per-frame positions show y falling
from 2,159 to below 1,000 over the same interval.

Headless check in the same build: `run.cfg` without `mode`, 900 ticks, 3,808
steps per tick, 0 script errors, pawn final location (36470.95, 1512.07,
116782.99), rotation (0, -18944, 0); the Vita3K log matches the previous
Vita build's figures. The host `amr_world`/`amr_run` baselines and 174 unit
cases pass.

## Limits

* No lightmaps, fog or lighting: every texture is drawn unlit. The six lightmaps
  and `uv_lm` are in the scene file but not used yet.
* Base mip only; linear (non-swizzled) textures; no MSAA.
* The debug overlay is drawn but was not visible in the Vita3K window capture;
  frame times are logged instead.
* Translucent draws are ordered last but not sorted back-to-front.
* The five unresolved materials and `LightBeam_Window_Rain_Mat_INST` draw with a
  flat grey/white texture.
* No console run: CDRAM/heap figures and frame times are Vita3K only.
