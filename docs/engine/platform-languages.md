---
title: Ten languages, each from the texts, the voices and the letters of the PC game
kind: platform
scope: engine
status: host-proven
commits: [d53de6fb, 9c9c4c37, c5172b11, f377977d]
files: [src/core/me_language.h, src/core/me_language.cpp, src/core/me_texts.h, src/core/me_texts.cpp, src/core/ui/picture_pack.cpp, src/core/audio_runtime.cpp, tools/me_languages.py, tools/me_cook_captions.cpp, tools/me_cook_menus.cpp, tools/me_cook_audio.cpp]
games: [Mirror's Edge]
---
## Problem
The PC game has ten languages in our reach. The port had two, chosen in ten places of the code by one byte of the save.

## Cause
- `profile.sav` refuses any byte but French or English, so a new value would make the save invalid for an older build.
- A string of a package is read as Latin-1: a caption of Polish or Russian came out as question marks.
- The fonts of Polish, Russian, Czech and Hungarian are a package `UI_Fonts_Final_<CODE>` that the PC loads in the place of the western one.

## Change
1. `me_languages.py choose`: what the player asks for, else `Language=` of the PC game, else English.
2. `languages.txt` on the card lists the languages, the first one first. The start takes the name that the player chose in our own options, else the language of the console, else the first of the list. The menus of the PC get no new line.
3. The chosen name is one more text setting of `settings.sav`, with a number that the game does not use. `profile.sav` keeps its byte: 0 for French, 1 for all others.
4. `me_cook_captions` writes `audio.vst` from the texts of the game, as the PC fills `Subtitles` of a SoundNodeWave. The voices and the captions may come from two folders: Czech, Hungarian and Portuguese speak English.
5. `menus.meup` holds the letters of a language under `<CODE>:<path>`. The scripts read `menus/<CODE>/UI_Fonts_Final.upk`.
6. `me_texts.cpp` has every text that is ours, in ten languages. Its last column names the languages that a native reader has to check.

## Why it is safe
A language that is not on the card, a list that says nothing, a card from before the list and an unknown console all give a language that is there. Each step has a test in `test_me_language.cpp`.

An older build passes over the name in `settings.sav`, and drops it when it saves: the console decides again.

## Proof
@PROOF@

## Limits and reuse
The console has no Czech and no Hungarian in its settings: these two start when they are first in the list, or alone. Japanese, Korean and Chinese are open: 900 to 1500 letters each need a measure of memory. The menus of ours, which the real ones replace, stay French or English.
