---
title: A loose piece that a level makes is drawn where it lies
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [COMMITS]
files: [src/core/scene_binding.cpp, src/core/scene_binding.h, src/core/me_level_factories.h, src/core/me_factories.cpp, tools/me_sp01_cook.cpp, tools/me_path_view.cpp, tools/presence_check/loose_meshes.py, tests/unit/test_me_loose_bodies.cpp]
games: [Mirror's Edge]
---
## Problem
The counterweights of the lift (chapter 6), the wreck of the vents (7), the cover plate that falls (4 and 9) existed, fell and pushed, but nothing drew them.
READ in the packages: 11 pieces in chapters 4, 6, 7 and 9.

## Cause
A scene holds what the packages place. A piece made in play stands in no package, and its mesh is often used by nothing else.

## Change
The way of the cars (rule-kismet-gives-cars-their-body) serves here too, there is no second one:
- The scene cook adds the mesh that a factory of the level names, once for the level, at the place where the action makes it, with the scale of the factory and
  the light of that place. It says `piece ... at x y z`, or `piece left out`.
- `SetStaticMesh` already put each made piece on the list of the actors that wear another mesh. The binding now accepts an actor without a package. It takes the
  mesh from any level of the scene, since the piece stands in the persistent level, which is always shown.
- `me_made_class` says for the game and the cook alike which factories make something. The one of a still mesh makes nothing, so no mesh is asked for it.

## Why it is safe
A scene without such a mesh and a world without a made piece take the same way as before. A scene cooked before leaves the piece unseen, as it was.

## Proof
PROOF

## Gain
Eleven pieces are seen.

## Limits and reuse
- Cook the scenes of chapters 4, 6, 7 and 9 again, else nothing changes in the picture.
- The piece keeps the light of the place where it was made while it falls. The PC gives it the light of where it is.
- Not played.
