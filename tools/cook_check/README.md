# Cook check

The cook keeps a simpler material when it cannot translate the original one,
and says why in `materials.tsv` (`diagnostic=...`). This check stops the build
when such a case is new, or touches more draws than before.

    python cook_check.py <cooked files> --known known.tsv

`<cooked files>` is the folder that holds every scene of the build. Exit code 1
names the scene, the material and the reason. Exit code 2 is an input error.

## The list

`known.tsv` holds the cases of the cook of 2026-12-22: 318
entries in 11 scenes, 93 of which the cook kept silent about until now. It is debt, not
approval: some entries may be visible bugs, and the image check still applies
to them. The list should only shrink. When the check prints `better`, write the
list again with `--freeze` in the same commit as the fix, so that the case
cannot come back.

## What it does not prove

* A material the cook translates without complaint can still look wrong. The
  black windows of wave 2 had no diagnostic: `tools/image_check` finds those.
* The tutorial cook (`me_cook_scene`) does not translate material graphs and
  writes no reason, so its materials are never reported.
