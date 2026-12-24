---
title: A blend of clips inside another blend makes its own pose first
kind: rule
scope: engine
status: host-proven
commits: [a39f616a]
files: [src/core/animtree.cpp, src/core/pose_plan.cpp, src/core/pose_plan.h, tools/pc_function_bench/cases_anim.py]
games: [Mirror's Edge]
---
## Problem
While two changes of animation play at the same time, a bone could be turned a little wrong, for as long as they last. With
clips up to 60 degrees apart the error is 0.05 degrees in the middle and 1.6 at worst, up to 120 degrees apart it reaches 18
(computed on random turns). Nobody reported it.

## Cause
`UAnimNodeBlendBase::GetBoneAtoms` (0x00cfd770) mixes its children and makes each turn a unit again before its parent mixes
that result. Ours multiplied the weights down the tree and mixed all the clips at once, which gives a shorter turn less weight.

## Change
- A node with two or more children in play, itself inside another blend, gets a pose of its own (`PosePlan::Do::Blend`).
- A child from 0.99999 on is taken alone, as it is. One up to 0.00001 is left out; ours left out up to 0.0001.
- The movement of the root follows the same way: an inner blend gives it whole to its parent, even when only one of its two
  clips moves the root. Ours gave the share of that clip alone.

## Why it is safe
- Nothing changes for one blend at a time, and no pose is added for it.
- Cost, computed and not measured: about 25 microseconds on the console for each inner blend of a character of 80 bones, and
  only while both blends are under way.
- Only Mirror's Edge takes this way. Another game keeps the old sum.

## Proof
Bench case `blend_pose`: three children, the second a blend of two, both levels run for real on the PC side, 2,500 inputs.
Turns within 3e-7, the root within 1e-6. Before, 2,188 of 2,500 differed, up to 1.3 on a number of a turn. `aim_pose`,
`clip_pose` and `rest_bones` did not change.

## Limits and reuse
- A place differs by up to 0.0006 units when a child of 0.00001 is left out: ours divides by the weights that remain.
- A blend whose child is missing takes the pose of the skeleton on the PC, ours shares its weight. Not compared.
