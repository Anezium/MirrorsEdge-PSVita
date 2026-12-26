# Cook check

The cook keeps a simpler material when it cannot translate the original one,
and says why in `materials.tsv` (`diagnostic=...`). This check stops the build
when such a case is new, or touches more draws than before.

    python cook_check.py <cooked files> --known known.tsv

`<cooked files>` is the folder that holds every scene of the build. Exit code 1
names the scene, the material and the reason. Exit code 2 is an input error.

## The list

`known.tsv` holds the cases of the cook of 2026-12-22: 323
entries in 10 scenes. It is debt, not approval: some entries may be visible bugs, and the image check still applies
to them. The list should only shrink. When the check prints `better`, write the
list again with `--freeze` in the same commit as the fix, so that the case
cannot come back.

`known-sp02.tsv` is the same for the package of chapter 2: 276 entries in 11 scenes, the first cook of 2026-12-25. Reasons that
chapter 1 does not have: the water of the storm drain and its foam stand still (`MaterialExpressionPanner`), fog, light
shafts and splashes (`runtime-view`), and lights that are drawn as a flat colour (`no-light emission=0 solid`).

`known-sp07.tsv` now has 147 entries across seven scenes, down from 154 on `d963ad136`.
`Ceil` restores the scaffolding tint in E5 and E6. In E0 and E3 through E6, the harbour
front now uses both the slow mask on UV0 and the tile pattern on UV1. Each scene still
has 124 draws for the material. The cook groups the 60 light-mapped faces and 64
vertex-lit faces into two BC1 atlases. Each cell has 56 × 56 texels plus four texels of
padding per side. The original lighting coordinates stay on the draw. The two textures
together occupy 349,536 bytes including aligned mips, up from 87,392 bytes.

`known-sp08.tsv` now has 163 entries across seven scenes, down from 180 on the same
base. Ten entries covered the scaffolding and its blue, orange, green and yellow
instances. Seven covered the sun flare. Its two period-2 sines use the centre of the
screen at bake time. The size of the halo stays fixed as the light moves off axis.

Both cooks used streamed scenes, shared textures, mirrors, 128-pixel diffuse inputs
and the screen film frames. The table gives deltas per scene. The texture arena counts
aligned mip data. The CDRAM estimate includes index data and rounds allocations up to
256 KiB. These are host measurements. Comparison with PC images and console memory
measurements remain open.

| Chapter | Scenes | Texture arena (bytes) | Texture and index CDRAM (KiB) |
|---|---|---:|---:|
| 7 | E0, E3, E4 | +262144 | +256 |
| 7 | E1, E2 | 0 | 0 |
| 7 | E5, E6 | +262112 | +256 |
| 8 | E0, E2 | +32720 | 0 |
| 8 | E3 | +10864 | 0 |
| 8 | E1, E4, E5, E6 | −32 | 0 |

`still-picture` remains on the two seas. The `moving_surfaces` marker in
`material-graph.tsv` identifies a stored UV transform. With `moving_surfaces.flag`
the renderer slides the whole baked tile in the existing pass. The scene files already
contained speeds of 0.02 and 0.02/9 tiles per second respectively on the base commit.
This cannot reproduce the individual layers moving in opposite directions. The lift
news screens have a stationary frame, so scrolling the entire texture would move the
frame as well. They retain their still picture.

Some reasons name a surface that is cooked, with a known loss:

| Reason | Meaning |
|---|---|
| `averaged-second-UV` | a layer on another UV is a flat tint, its pattern is lost |
| `averaged-slow-layer` | a large soft stain is a flat tint, so the detail stays sharp |
| `not-a-colour` | a normal map, a mask or an occlusion map is drawn as the colour |
| `additive-reflected-light-dropped` | additive glass only glows, the light it reflects is lost |
| `no-light` | a solid lit surface has no light, so it is drawn at full brightness |

## What it does not prove

* A material the cook translates without complaint can still look wrong. The
  black windows of wave 2 had no diagnostic: `tools/image_check` finds those.
* The tutorial cook (`me_cook_scene`) does not translate material graphs and
  writes no reason, so its materials are never reported.
