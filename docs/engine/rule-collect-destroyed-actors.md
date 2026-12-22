---
title: A destroyed actor is freed at the next collection
kind: rule
scope: engine
status: host-proven
commits: [2f902002]
files: [src/core/dead_actors.cpp, src/core/world.h, src/core/vm.cpp, src/core/vm.h, src/core/props.h, src/core/props.cpp, src/core/streaming.cpp, src/core/streaming.h, src/core/me_sp01.cpp, src/core/me_sp01.h, src/core/me_parkour.h, src/core/kismet.cpp, src/core/kismet.h, src/core/matinee.cpp, src/core/matinee.h, src/core/audio_runtime.cpp, src/core/audio_runtime.h, src/core/player.h]
games: [Mirror's Edge]
---
## Problem
A story played from its start to the Avenue lift stopped with `std::bad_alloc`. At the Plaza, 23 MB of the host heap
belonged to 29 policemen that were destroyed long before. Each death also kept the old player: 435 objects, 0.2 MB, and
one more loop of wind that played until the end of the chapter.

## Cause
The collection of a level frees what leaves with that level. A policeman and the player are spawned in the persistent
level, so nothing ever freed their pawn, controller, weapon and animation trees. The audio runtime held the old player:
`TdPlayerPawn.WindSound` loops for ever and no script stops it.

## Change
When levels have left, `World::collect_dead_actors` reads all objects once. Each reference to a destroyed actor made by
script becomes None. The actor is then freed with all the objects it owns.

First the endless sounds of these actors stop. A sound that ends by itself goes on, and its actor waits for the next
collection.

An actor also stays when a part of it that is not an actor is still referred to, or when native code uses it: a latent
move, a subtitle, the player, the pawn of a checkpoint.

`Streaming::set_unloaded_hook` calls it after the collection of the levels and before anything arrives. The game stands
still there already.

## Why it is safe
Script can see one difference: a reference to a destroyed actor reads None after a level left. The original does that
at the same moment. Only actors with `bDeleteMe` are concerned, so a body on the ground or a weapon that was taken stays.
The listeners of the level unload run first, so native tables forget the objects as they do for a level.

## Proof
PC, collection at 0x01130fc0:
- 0x011310a1 asks every object `IsPendingKill` (virtual, offset 0x44) and marks those that answer yes with 0x20000000 in
  the high half of the flags. For an actor the answer is `bDeleteMe` (0x00b5f580).
- 0x01131298 writes None into a property that refers to a marked object, 0x011313c0 into an entry of an array,
  0x0113165e into a delegate. A marked object is no root (0x011310da), so nothing keeps it.
- The removal of a level asks for this collection at 0x00b8c28d.

PC, the sound of a destroyed actor. `Detach` of the component (0x00b707a0) lets it play when `bStopWhenOwnerDestroyed`
is off. The component then counts as destroyed through its `Outer` (0x010f4350), and its end stops the voice
(0x00b70790, 0x00b6f130).

Host, each test fails without its part of the change:
- `me_flight_destroyed_actors_go_with_the_next_level`: a property, an array, a delegate, and a part still in use.
- `me_flight_ten_deaths_keep_nothing`: the script objects stay at 0.70 MB. They grew to 2.61 MB with the wind.
- `me_flight_three_passes_keep_nothing`: all checkpoints three times in one session.

On the Flight route the objects made by script take 1.0 MB in zone 7 and 6.3 MB in zone 8. They took 24.0 and 35.2 MB.
The route takes the same path, with the same orders, enemies and doors.

## Limits and reuse
The original also collects at intervals of its own. Here a destroyed actor waits for the next level that leaves.

A one-shot sound of a destroyed actor plays to its end here. The original cuts it at the collection: the component of a
destroyed actor counts as destroyed (0x010f4350) and its voice is stopped (0x00b70790, 0x00b6f130). Kept on purpose.

Nobody destroys the slide emitter of a pawn that ended, in the original script either: 2.6 KB for each death. The AI
teams made by Kismet stay too, about 0.1 MB for each pass through Flight with the emitters.

Without the holder list the pass reads all objects again after the level collection, 6 to 15 ms on the Mac host.
[With the list](perf-dead-actors-from-holders.md) it takes less. It has not been measured on the console.
