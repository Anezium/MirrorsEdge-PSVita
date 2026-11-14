# Shaders

Two Cg program pairs draw the level:

| file | stage | interface |
| --- | --- | --- |
| `tex_v.cg` | vertex | `aPosition` (F32x3), `aTexcoord` (F16x2), `wvp` (F32x4x4) |
| `tex_lit_v.cg` | vertex | the same plus `aLightmap` (F16x2) |
| `tex_vc_v.cg` | vertex | `tex_v` plus `aColor` (U8Nx4), used by the optional vertex-colour path |
| `tex_f.cg` | fragment | `vTexcoord`, `vColor`, `tex` (sampler2D), `uTint` (F32x4), alpha test at 0.5 |
| `tex_lit_f.cg` | fragment | the same plus `vLightmap`, `texLm` (sampler2D) and `uLmTint` (F32x4) |

The lit pair samples the diffuse texture and the cooked lightmap atlas in one
draw: `c = diffuse * uTint; c.rgb *= lightmap.rgb * uLmTint.rgb`. An unlit draw
(the BSP and the additive light shafts) binds the white texel at the second
sampler, so the factor is 1. `uLmTint` carries the cooked `FLightMap2D`
ScaleVector times the renderer's exposure. The alpha test is inside the
fragment program, so masked materials cut out in both program variants.

## The GXP files

`tex_v.gxp`, `tex_vc_v.gxp`, `tex_f.gxp`, `tex_lit_v.gxp` and `tex_lit_f.gxp`
are the compiled programs the app loads (packed into the VPK under `shaders/`,
also accepted from `ux0:data/amr/shaders/`). They are not built by `psp2cgc`:
that compiler is not installed on the build machine and is not redistributed
here. They are compiled **offline, once**, with the PS Vita firmware's own Cg
compiler (`SceShaccCg`, version SDK 3.0.0, shacc r13225, sys r85995) through
VitaShaRK, using `shaders/tool/`:

    VITASDK=/Users/anezium/vitasdk
    cmake -S shaders/tool -B /tmp/amr-shadertool -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build /tmp/amr-shadertool
    # install /tmp/amr-shadertool/amr_shadertool.vpk as AMRV00002 in Vita3K and run it
    # then copy ux0:data/amr/shaders/*.gxp back into this folder

The tool is a normal Vita app: it loads `libshacccg.suprx`, calls
`shark_compile_shader` for each `.cg` file shipped in the VPK under
`shaders/`, and writes the resulting GXP images to `ux0:data/amr/shaders/`. The
same tool runs on a console that has `libshacccg.suprx` installed. It is a
development tool only; the level app never compiles shaders at runtime.

Provenance: the GXP images were produced from the `.cg` sources in this folder
by that tool on 2026-11-14. Building the tool again with the same compiler
reproduces the same bytes (checked twice; the compile is deterministic). No
third-party shader binary is included.

## Regenerating

Changing a `.cg` file requires running the tool again and replacing the GXP
files. The app logs the size of each program and whether discard is used, so a
stale image is visible in `amr.log`:

    render: shader tex_v      360 B, discard no
    render: shader tex_f      428 B, discard yes
    render: shader tex_lit_v  396 B, discard no
    render: shader tex_lit_f  520 B, discard yes
    render: shader tex_vc_v   384 B, discard no

The fragment programs are patched into variants at start-up: blending disabled
(opaque and masked), source-alpha blending (translucent), additive and
modulate. The alpha test is inside the program, so masked materials cut out in
every variant.

## Material alpha contract (renderer audit)

`uAlphaCutoff` is 0.5 for masked materials and the font, -1 for opaque and
blended materials. Diffuse alpha can carry non-opacity data on opaque surfaces;
it must not punch holes in those draws. Both fragment GXP files were regenerated
with the existing firmware compiler in a private emulator copy; new sizes are
456 (`tex_f`) and 568 (`tex_lit_f`) bytes. Deploy both together with the binary;
a stale shader now fails parameter validation instead of silently running.
