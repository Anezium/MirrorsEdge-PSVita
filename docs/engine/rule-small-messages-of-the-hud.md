---
title: The small messages of the display, bags found, scene to skip, zoom, lesson page
kind: rule
scope: game
status: proposed
commits: [e3a80a7e, 8afd9b12]
files: [src/core/me_popup.cpp, src/core/me_popup.h, src/core/me_hud.cpp, src/core/me_hud.h, src/core/me_world.cpp, src/vita/scene_app.cpp, src/vita/me_hud_gxm.cpp, tests/unit/test_me_kismet_graphs.cpp, tests/unit/test_me_fade.cpp]
games: [Mirror's Edge]
---
## Problem
After a bag the player did not see how many were found. During a scene nothing said which button skips it. The hint of the sniper rifle and the one
of the challenges never came.

## Cause
The scripts ran and gave the message to the display (`CallPopUp`, `ActivatePopUp`). The PC shows it in `TdSPHUD.DrawPopUp`, on a canvas. Our display
is drawn by `MeHud`, which did not read these fields.

## Change
- `me_pop_up` reads kind, text and strength, under the conditions of `PostRender`, `DrawHUD`, `DrawLivingHUD` and `DrawPopUp`: one second to come, one to
  go, times the fade of the display. It takes the message away when its time is over, or at the end of a scene, as the script does.
- `me_pop_up_place` gives the places of the PC, which counts in whole pixels: (96, 80) in 1280 x 720, an icon of 32, the button, the text.
- `MeHud` draws them with the letters, buttons and icons that the interface pack already has. The button is SELECT, as on the PS3. The zoom of the
  rifle has no picture for its arrow in the font: the name of the arrow stands before the text.

## Why it is safe
Nothing is drawn while no script asks for a message. The display is built again only when kind, text or strength changes. The scripts read
`PopUpType` nowhere else than in this drawing.

## Proof
PROOF

## Gain
The small messages of the PC, in all chapters and at each bag.

## Limits and reuse
- READ in the scripts and the maps: only the training calls the lesson page, and nothing calls the message of an objective. It is drawn if one comes.
- Not seen on a console yet.
