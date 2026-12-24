---
title: Bake the reflection of the sky with its own mean colour
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [6673d389]
files: [tools/me_diffuse_material.h]
games: [Mirror's Edge]
---
## Problem
City towers, the plaza and outdoor metal were too grey and too dark beside the PC.

## Cause
A baked image has no view direction, so the cook puts one flat colour in place of each reflection: grey .18. The cube picture of the
sky, `CM_GenericOutdoors`, is blue and lighter.

## Change
For that cube only, the flat colour is its mean over the half in front of the surface: .293 .357 .583. All other cubes keep grey .18.

## Why it is safe
A baked colour only: same meshes, same draws, same image sizes, no work at run time. A drawn reflection was tried and dropped: it was no
nearer to the PC than this colour (branch me/reflection-measure).

## Proof
36 views beside the PC, gap of 255 on the pixels that change: E0 35.62 to 34.93, E2 56.03 to 53.41, E6 30.88 to 29.78. In the Office
only the city behind the windows moves. Cooked before and after: 143 of 637 material lines change in E0, 140 of 768 in E2, geometry the same.
Test `me_material_graph_only_the_outdoor_reflection_is_blue`.

## Limits and reuse
Not seen on a console yet. Four small views in E0 get worse by .3 to 3.5 on less than 2 % of the picture. Indoors three objects use the
sky cube and turn a little bluer: the frosted glass of the Office doors, one desk part, the steel bin. Another game gives its own cube and mean.
