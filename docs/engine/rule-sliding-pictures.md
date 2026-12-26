---
title: A surface whose picture slides or turns is drawn as it stands still
kind: rule
scope: engine
status: proposed
commits: [c958eeccb, 7cd1574ca, cede2fd55]
files: [tools/me_sp01_cook.cpp, tools/me_diffuse_material.h, tools/cook_check/known.tsv]
games: [Mirror's Edge]
---
## Problem
In the round exit shaft of chapter 2 a tall flat grey surface stood in front of the player. It is a waterfall.

## Cause
1. The cook of a scene refuses a material graph that holds a Panner or a Rotator: the value depends on the clock and a
   stored picture has none. The fallback takes the first texture of the graph, or white where it finds none, with an
   opacity of 1. Only a decal was allowed to use the graph at time 0.
2. The waterfall is one mesh of 9 sheets that lie on each other in the texture chart, and its opacity reads two charts. The
   bake gave up on such a mesh and the surface stayed grey.
3. Waves of water cover almost nothing at time 0 (mean opacity .0045), so a picture of that moment shows no water.
4. A soft edge (DepthBiasedAlpha) and a fade by the distance to the eye (ScreenPosition) have no stored value either.

## Change
A graph that is refused is compiled a second time with `Settings.still`. If this form is complete it is used for every kind
of surface, with its opacity, its looks and its highlight. `material-graph.tsv` then says `diagnostic=still-picture`. If it
is not complete, the fallback is the one of before.
- Blended and sliding: colour and opacity are the mean of 32 moments, .618034 s apart (`add_moments`).
- Sheets on each other in the chart: each is baked, and the picture is their mean (`averaged=sheets-of-one-chart`).
- A soft edge has the opacity that the surface has away from the edge.
- A fade by distance is compiled at 10 and at 1000 units, and the form that covers most is kept (`fullest`). Litter that
  disappears far away stays full, and a light shaft that disappears near the eye keeps its strength.
- An additive beam or wave is still recognised from the graph with its clock, since the runtime can move those.

## Why it is safe
Only materials that were refused, or that are blended and read the eye, can change. No level and no material is named. The
format of the files is the same.

## Proof
- `me_material_graph_a_surface_that_slides_has_a_still_picture`, `me_material_graph_sheets_on_each_other_keep_their_outline`
  (both need `ME_MATERIAL_CAMPAIGN_PLAIN`), and the soft edge and the two fades in
  `me_material_graph_additive_light_is_emission_times_opacity`.
- Chapters 0 to 9: 109 materials were refused, 73 of them have a complete still form. The other 36 read the clock by
  another node: Time 20, Sine 14, Cosine 1, LensFlareRadialDistance 1.
- Zone E7 of chapters 1 and 2, cooked with the options of the release with and without the change, host pictures:
- Chapter 1: 3 materials change. Four of five views are the same to .02 % of the pixels. The fifth looks over far water and
  changes in 1.04 % of the pixels; that water had its first texture before.
- Chapter 2: the grey walls of the shaft are gone, and so is a white blob that was a light shaft.
- Far water beside PC pictures from the same two places, mean colour of one box: chapter 1 PC 103 90 135, now 99 90 151,
  before 238 239 245; chapter 2 PC 140 221 255, now 117 205 255, before 41 42 41. The PC water also has waves and
  reflects the sky and the sun; ours is flat.
- The water of the shaft is weaker than in the PC game: it adds 55 to 65 % of the PC's green and blue, 80 % of the red. The ribbons are
  wider and softer, without glints.
- `tools/cook_check/known.tsv`: 41 rows said "unsupported Panner" or "unsupported Rotator". They are replaced one
  for one, with the same number of draws, so no new surface is allowed. 35 now say `still-picture`: these are the surfaces this
  rule repairs. The other 6 are `M_ACRooftop_14_Fan` and say `cutout-by-texture-only`: its graph is complete now, but it is a
  cutout material with no mask connected, and the older rule for those keeps the plain texture. It is drawn as before: same
  flags, same texture, and that texture has no transparent texel (0 of 16384), so nothing is cut that the PC draws.

## Limits and reuse
- NOT FINISHED: the water stands still in g20, and the belts and fans too. The movement is planned for g21. The waterfall
  of chapter 2 mixes six layers with six speeds, so one offset for each material is not enough. About 3 of the 73 have a
  single speed.
- 1000 units is a choice. A surface that is only ever seen from farther and grows with the distance is too weak: the water
  at the bottom of the shaft is.
- Cost: the sheets were blended before, with the same program, so the repair adds nothing there. Computed with rays in the
  shaft: 4 to 5 sheets of water on each pixel, over 55 to 71 % of the picture.
- The scenes must be cooked again.
- Colour of the far water, compared with pictures of the PC at the same places (MEASURED, one box each, red green blue):
  chapter 1 PC 103 90 135, ours 99 90 151, before 238 239 245; chapter 2 PC 140 221 255, ours 117 205 255, before 41 42 41.
- Open: the far water is flat, no waves and no reflection of the sun. In a second box of each view the PC is brighter for that reason.
