# Shaders

One Cg program pair draws the level:

| file | stage | interface |
| --- | --- | --- |
| `tex_v.cg` | vertex | `aPosition` (F32x3), `aTexcoord` (F16x2), `wvp` (F32x4x4) |
| `tex_vc_v.cg` | vertex | the same plus `aColor` (U8Nx4), used by the optional vertex-colour path |
| `tex_f.cg` | fragment | `vTexcoord`, `vColor`, `tex` (sampler2D), `uTint` (F32x4), alpha test at 0.5 |

The vertex program transforms `float4(aPosition, 1)` by `wvp` with row-vector
multiplication and passes the diffuse UV and colour through. The fragment
program samples the texture, multiplies by the tint and the interpolated vertex
colour, discards fragments with alpha below 0.5, and returns the result. There
is no lighting and no fog.

## The GXP files

`tex_v.gxp`, `tex_vc_v.gxp` and `tex_f.gxp` are the compiled programs the app
loads (packed into the VPK under `shaders/`, also accepted from
`ux0:data/amr/shaders/`). They are not built by `psp2cgc`: that compiler is not
installed on the build machine and is not redistributed here. They are compiled
**offline, once**, with the PS Vita firmware's own Cg compiler
(`SceShaccCg`, version SDK 3.0.0, shacc r13225, sys r85995) through VitaShaRK,
using `shaders/tool/`:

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

Provenance: these three GXP images were produced from the `.cg` sources in this
folder by that tool on 2026-11-14. Building the tool again with the same
compiler reproduces the same bytes (checked twice; the compile is
deterministic). No third-party shader binary is included.

## Regenerating

Changing a `.cg` file requires running the tool again and replacing the three
GXP files. The app logs the size of each program and whether discard is used,
so a stale image is visible in `amr.log`:

    render: shader tex_v      360 B, discard no
    render: shader tex_f      428 B, discard yes
    render: shader tex_vc_v   384 B, discard no

The fragment program is patched into two variants at start-up: one with blending
disabled (opaque and masked materials) and one with source-alpha blending
(translucent materials). The alpha test is inside the program, so masked
materials cut out in both variants.
