---
title: The picture of a zone holds the levels that arrive with it and that no checkpoint names
kind: rule
scope: engine-in-game-file
status: host-proven
commits: [422ff02d]
files: [src/core/me_campaign.cpp, src/core/me_campaign.h, src/core/scene_binding.cpp, src/core/scene_binding.h, tools/me_sp01_cook.cpp, tools/me_auto_player.cpp, tests/unit/test_scene_binding.cpp, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem

In chapter 2 the plaza far below the roof of the last fight, the houses behind the drain and the garage doors of its exit are in
memory and not in the picture. In later chapters whole rooms are missing: the arena of Factory, the loading bay and the roof of the
Mall, the train chase of Convoy.

## Cause

The cook makes one scene for the levels that a checkpoint restores. Kismet loads more: the action that brings the levels of a zone
also brings some that no checkpoint lists for it. The collision, the men and the scripts of such a level run, because they come from
the level itself. Only its picture comes from the scene of the zone.

## Change

`campaign::late_levels` finds them in the table of the chapter: if a load action brings at least two levels and half of them or more
belong to the zone, its other levels are late levels of that zone. `me_sp01_cook` adds them to the scene. All that stands still in one
gets one binding for the whole level (`SceneBinding::whole_level`), and its movers keep their own. The runtime shows the binding while
the level is loaded and visible, and it accepts that the movers of a late level are missing until then. Nothing else reads the late
levels: the choice of the zone, the boot images and the collision stay with the checkpoints.

`me_sp01_cook --no-late-levels` cooks the scenes as before. A scene without such a binding plays as before.

## Why it is safe

The rule reads only the packages and names no level. A backdrop cannot show before its level or after it. A mover without its actor
is still an error unless its level is late or belongs to the zone, and is not loaded.

## Proof

Chapter 2, host, full route with seed 2: the eleven levels that `ME_ROUTE_LEVELS=1` names as late are now all in the scene that is
drawn at that moment. The table of ticks and the hash of the skins stay byte-equal (30,600 frames), and those of the three Flight
routes too. The scene of zone E3 of chapter 1 is byte-equal: its written description has no load actions, so it has no late level.

`scene_binding_late_level_shows_while_it_is_loaded` is red with a binding that always shows.
`me_campaign_late_levels_follow_the_load_that_brings_a_zone` checks the rule on a made table.

## Gain

**Host**

What the late levels add to a zone of chapter 2, the same program with and without them:

| Zone | Late draws | Scene | Textures |
| --- | --- | --- | --- |
| E5 Waterfall | 124 | 33.1 + 2.1 MB | 26.4 + 4.5 MB |
| E7 exit of the drain | 11 | 30.0 + 0.2 MB | 26.4 + 0 MB |
| E8 roofs | 29 | 45.0 + 0.1 MB | 40.2 + 0.1 MB |
| E9, E10 roof of the last fight | 52 | 25.6 + 0.3 MB | 26.7 + 0.1 MB |

The largest textures of a zone stay 43.1 MB (E3, no late mesh). Zones of chapter 1 have up to 46.4 MB. The heap does not change: the
packages of these levels were in memory before.

**Vita**

Not measured.

## Limits and reuse

- The scenes of a chapter must be cooked again. Without that nothing changes and nothing fails.
- Not seen in a picture yet, and the draw cost of E5 (124 more draws) is not measured.
- During a change of zone the new levels still wait for the new scene: 15 ticks at the waterfall, the roofs and the last fight.
- Levels that stay from the zone before are not late levels: five cars of Stormdrain_Roof_LW during the last fight.
- The late levels of the other chapters come from the same rule. Their scenes are not cooked with it yet.
