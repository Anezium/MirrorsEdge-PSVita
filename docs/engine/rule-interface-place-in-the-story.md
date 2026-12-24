---
title: Continue and the chapters of the menus read the furthest checkpoint of the save
kind: rule
scope: game
status: host-proven
commits: [7b62d929]
files: [src/core/ui/data_online.cpp, src/core/ui/data_profile.cpp, src/core/me_menus.cpp]
games: [Mirror's Edge]
---
## Problem
With a save in chapter 1 the main menu offered no Continue.

## Cause
The scripts ask two settings of the profile, 900 (map) and 901 (checkpoint). Our save keeps the place in the story in
`profile.sav`, as a chapter and a checkpoint, and nothing tied the two.

## Change
When the profile is read, 900 and 901 come from `profile.sav`. When the scripts write the profile, their map and
checkpoint go back to `profile.sav`. The furthest one wins, as CheckpointManager.SetNewCheckpoint does.

## Why it is safe
A save made before the real menus is read as it is, and its format does not change.

## Proof
MEASURED, tests/test_me_menus_play.py: a save at News_Chopper gives the focus to Continue, which starts there.

## Limits and reuse
None known beside the names of the maps, which the table of chapters holds.
