---
title: A level opens and closes the scenes of the menus, and starts and ends with them
kind: rule
scope: engine
status: host-proven
commits: [6eb7bc7c, 344d908e, 045bc86c, 8dc02d99, 88a57898, a71111a7, 38108dae, b81367d2, 0f94588a, 416ebce4]
files: [src/core/kismet.cpp, src/core/me_menus.cpp, src/core/me_title.cpp, src/core/ui/base_scene.cpp, src/core/ui/base_sequence.cpp, src/core/ui/base_natives.cpp, src/core/me_menus.h, src/core/me_world.cpp, src/core/player.cpp, src/core/game.cpp]
games: [Mirror's Edge]
---
## Problem
The scenes ran beside the game. A map could not open one, nothing closed them when a level ended, and the orders of the
menus (start a map, go back to the main menu) went nowhere.

## Cause
The sequence of a map holds operations of the interface: TdMainMenu opens its start screen with UIAction_OpenScene. Our
Kismet did not know the class UIAction. The viewport of the player had no interface either, so the script of the pause
key found nothing to open.

## Change
Kismet gives every UIAction of a level to `Kismet::interface_action`, a function that only a session of menus sets.
`MeMenus` holds that session: it reads the menu packages, takes the keys, and turns `Runtime::command` into an order
(a chapter, a checkpoint, the options, or the main menu) that the loop of the program obeys. `MeTitle` runs the map of
the main menu. `leave_level` tells the scripts, then closes every scene from the top to the bottom.
UIDynamicDataProvider takes and frees one object, of the class that it names.

## Why it is safe
Without the option "real menus" nothing sets `interface_action`: a UIAction of a level is then handled as before.

## Proof
MEASURED, tools/ui_tree_bench/stack.py, 4 seeds, 27,520 values, 0 different from the PC program: close all the scenes
0x011e6da0, open and close by an operation 0x00e6d290 and 0x00e6d390, take and free an object 0x00cb13e0 and
0x00cb1470. The bench found two faults, repaired: opening a scene that is open already is a success, and the class of
the provider was never read, so it took any object.
MEASURED, tests/unit/test_me_menus.cpp: the words of an order of the menus and what each one asks for.
MEASURED, tests/test_me_menus_play.py: ten ways of a player, from the title to the end of a chapter.

## Limits and reuse
Films of the menus end at once (docs/KNOWN_DIVERGENCES.md). Where the PC calls 0x011e6da0 was not read: ours follows
the scripts of the end of a session. Any UE3 game with menus made of UIScene can use it.
