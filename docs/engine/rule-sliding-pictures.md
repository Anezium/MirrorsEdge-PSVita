---
title: A surface whose picture slides or turns is drawn as it stands at time 0
kind: rule
scope: engine
status: proposed
commits: [c958eeccb]
files: [tools/me_sp01_cook.cpp]
games: [Mirror's Edge]
---
## Problem
In the round exit shaft of chapter 2 a tall flat grey surface stood in front of the player. It is a waterfall.

## Cause
The cook of a scene refuses a material graph that holds a Panner or a Rotator: the value depends on the clock and a stored
picture has none. The fallback takes the first texture of the graph, or white where it finds none, with an opacity of 1.
Only a decal was allowed to use the graph at time 0.

## Change
A graph that is refused is compiled a second time with `Settings.still`: the clock is 0. If this form is complete, it is
used for every kind of surface, with its opacity, its looks and its highlight. `material-graph.tsv` then says
`diagnostic=still-picture`. If it is not complete, the fallback is the one of before.
An additive beam or wave is still recognised from the graph with its clock, since the runtime can move those.

## Why it is safe
Only materials that were refused can change. No level and no material is named. The format of the files is the same.

## Proof
- `me_material_graph_a_surface_that_slides_has_a_still_picture` (needs `ME_MATERIAL_CAMPAIGN_PLAIN`).
- Chapters 0 to 9: 109 materials were refused, 73 of them have a complete still form. The other 36 read the clock by
  another node: Time 20, Sine 14, Cosine 1, LensFlareRadialDistance 1.

## Limits and reuse
- NOT FINISHED: the water stands still in g20, and the belts and fans too. The movement is planned for g21. The waterfall of chapter 2 mixes six layers with six speeds, so one offset for each material is not
  enough. About 3 of the 73 have a single speed.
- Cost: the sheets were blended before, with the same program, so the repair adds nothing there. Computed with rays in the
  shaft: 4 to 5 sheets of water on each pixel, over 55 to 71 % of the picture.
- The scenes must be cooked again.
