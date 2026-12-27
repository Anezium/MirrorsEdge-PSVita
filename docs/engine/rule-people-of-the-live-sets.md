---
title: The people of a chapter come from its zones and its live sets
kind: rule
scope: engine
status: host-proven
commits: [ee47d857]
files: [tools/deploy/recipes/chapter-cook.sh, tools/deploy/recipes/chapter-presence.sh, tools/me_cook_characters.cpp, tools/presence_check/loose_meshes.py]
games: [Mirror's Edge]
---
## Problem
MEASURED on the Vita on 27 December 2026 in chapter 3: the room where Ropeburn is on the phone is empty for the whole scene. The log says
`cast not drawn: CH_TKY_Crim_RB.SK_TKY_Crim_RB Cranes_Off_Ropeburn_CS #745: no cooked mesh`, and the same for his phone. In chapter 9
it says `no cooked weapon` for `WP_G36C.SK_G36C`.

## Cause
READ: `chapter-cook.sh` cooked the people, the weapons and the marks of the restore zones only. It said that everybody in a live set
also stands in a zone. `Cranes_Off_Ropeburn_CS` is in no zone, only in live set L0.
A weapon is cooked under the package that gives its mesh. Zone 2 of chapter 9 has the rifle twice, and the cook takes the one of
`Scraper_Lobby-Shaft_Spt`. In live set L3 that level is not there yet, so the game takes the one of `Scraper_Lobby_Spt`.

## Change
- `chapter-cook.sh` gives the live sets after the zones to `--bots`, `--cast`, `--check-weapons`, `--marks` and `--crowd`. The first table that
  names an actor is kept, so the rows of the zones stay.
- `boot_cast` starts a session only for a restore zone. It opens a live set as plain packages, which it already did for chapters
  3 to 9. Without this, chapter 2 stops with `invalid restore set for Stormdrain_p`.
- `loose_meshes.py` is red for each actor with a skeleton that no table of the cook names. It now runs for every chapter package.

## Why it is safe
Nothing changes in `src`. The base release cooks its people in `cook.sh`, which is not touched.

## Proof
The people part of the recipe, run on the zones of the g28 packages and compared with them file by file (host, 27 December 2026):

| Chapter | Sets, before and now | What changes, besides the reports |
|---|---|---|
| 2 | 11, 20 | no new person; a live set can hold more men than a zone, so the room grows from 2 to 4 men with the machine gun and from 8 to 10 patrolmen |
| 3 | 6, 7 | Ropeburn and two phones in `cast.list`, 2 meshes, 3 pictures |
| 7 | 7, 7 | nothing |
| 8 | 7, 15 | nothing |
| 9 | 8, 14 | the G36C of `Scraper_Lobby_Spt` with 2 pictures; the picture of the ammunition has 256 x 256 as in the other chapters, not 128 x 256 |

The new check on the packages of before: 4 red in chapter 3, all in `Cranes_Off_Ropeburn_CS`, and none in Flight and chapters 2, 7, 8, 9.

## Gain
The scene of Ropeburn has its people.

## Limits and reuse
The rifle of chapter 9 has the file that the log asked for only if the game took the mesh of `Scraper_Lobby_Spt`: SUSPECT until a play on the Vita.
`Scraper_Shaft_Spt` has a third copy of it that no set gives alone, so it is not cooked.
Any UE3 game that streams levels in play needs this: the cook must see every set of levels that can be in memory, not only those where a game starts.
