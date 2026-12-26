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

`known-sp07.tsv` is the package of chapter 7: 154 entries in 7 scenes, the first cook of 2026-12-26. No reason is new. The second
layer of the harbour front is a flat tint and the sea stands still. Its pictures were not compared with the PC yet.

`known-sp08.tsv` is the package of chapter 8: 180 entries in 7 scenes, the first cook of 2026-12-26. No reason is new. The coloured
scaffolding lacks its `MaterialExpressionCeil`, road lines and asphalt are flat tints. Not compared with the PC yet either.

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
