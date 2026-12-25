---
title: A chapter package of another build is played, slowly and without a word to the player
kind: platform
scope: engine
status: proposed
commits: []
files: [src/core/level_collision.cpp, src/core/body_blob.cpp, src/core/collision_revision.h.in, src/vita/me_main.cpp, tools/route_stage.h]
games: [Mirror's Edge]
---
## Problem
The chapters are separate packages. When the program and the first chapter are new and a later chapter is still the one of
the build before, the game starts that chapter. Nothing tells the player that it does not belong to the program.

## Cause
READ: no code of the game reads `build.receipt` or `<chapter>.receipt`. Only the installer does. The collision revision is a
hash of `src/core`, so nearly every build has another one. With another revision:
- `alc3.sources` of the chapter is refused as a whole, and `open_me_zones` writes one line that ends in `slow reads`;
- each `.amb` is refused, and the package itself is read;
- the `.alc` files are taken: their key is the algorithm, the configuration, the packages and the placed inputs;
- a list or a film that the old build did not cook is missing without an error.

The host player refuses such a stage (`tools/route_stage.h`) unless `ME_ROUTE_PART_STAGE=1` is set. The console has no such check.

## Change
Proposed, for the build after g19. The program compares the revision of each chapter with its own before the menu offers it, and shows
the chapter greyed out, with "install again". One small file for each chapter is enough: the first row of
`<chapter>/E0/alc3.sources` already carries the revision. The end of a chapter must make the same check before it opens the next one.
A trial build (`ME_TRIAL_REVISION`) keeps its one exception.

## Why it is safe
Not made yet. The check only refuses a package that was never tested with this program. The normal install brings both.

## Proof
Host, MEASURED on 25 December 2026: the player of dbd2f62f with the chapter 2 package of ed738631.
- Without the switch: `the stage is not complete: stale .../sp02/E0/alc3.sources`, no play.
- With `ME_ROUTE_PART_STAGE=1`: the chapter runs. 41 levels hash their packages while the game streams, 386.3 MB in all and
  78.0 MB for the largest one. With the
  route of that package she dies three times at `Exit_checkpoint2`: the route does not turn off the water, which is a wall in
  dbd2f62f. With the route of 092da0e9 the same program and the same old package reach the end: 30,153 frames, no death.

## Gain
None measured. On the Vita the cost of the extra reads was not measured.

## Limits and reuse
Until the check exists, whoever installs a program without its later chapters takes the old chapters off first
(`take-off-package.py`). See [what every cooked file must say about its origin](format-cooked-file-identity.md).
