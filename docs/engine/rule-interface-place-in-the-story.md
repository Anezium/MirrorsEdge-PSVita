---
title: Continue and the chapters of the menus read the furthest checkpoint of the save
kind: rule
scope: game
status: host-proven
commits: [7b62d929, 275a61ef, 95a41057]
files: [src/core/ui/data_online.cpp, src/core/ui/data_profile.cpp, src/core/me_menus.cpp, src/core/me_sp01.cpp]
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

When a checkpoint is reached, its script runs too (`TdCheckpoint.OnTdCheckpoint`): it is the one that writes the
profile. We only noted the checkpoint, so nothing that was played with the real menus was kept.
A chapter without a checkpoint in `profile.sav` goes on at its first one. New game empties both places.

Continue passes by the start of the chapter before it goes to its checkpoint, where the PC opens the map at once. The
checkpoints of that way are not saved (`Session::resumes_at`): they put the save back to the start of the chapter.

## Why it is safe
A save made before the real menus is read as it is, and its format does not change.

## Proof
MEASURED, tests/test_me_menus_play.py: a save at News_Chopper gives the focus to Continue, which starts there.
MEASURED, the same file, one program from the title to the level and back: the second Continue starts where the first did.
MEASURED, tools/me_save_check.py: six ways between our own menus and the real ones, on saves made by the script: old to
new, a chapter without a checkpoint, never played, new to old, played on with the old ones, new game.

## Limits and reuse
None known beside the names of the maps, which the table of chapters holds.
