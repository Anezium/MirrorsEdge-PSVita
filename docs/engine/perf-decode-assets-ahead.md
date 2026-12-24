---
title: Decode clips and guard meshes on a reader thread before their first use
kind: perf
scope: engine
status: host-proven
commits: [bb5cbffa, a6189c86, 7b7ec5ba, 95280318, 98abe95e]
files: [src/core/decode_ahead.cpp, src/core/decode_ahead.h, src/core/animtree.cpp, src/core/streaming.cpp, src/core/me_sp01.cpp, src/core/me_matinee.cpp, src/core/matinee.cpp, src/core/package.cpp, src/core/skelmesh.cpp, src/core/anim.cpp, src/core/me_sp01.h, src/core/thread_layout.cpp, src/vita/me_main.cpp, tests/unit/test_decode_ahead.cpp, tests/unit/test_me_campaign.cpp]
games: [Mirror's Edge]
---
## Problem
Three pictures of Flight stood still on the Vita (trial 12): 546 ms in the lift, 116 ms in the chase, 99 ms on the
avenue.

## Cause
A package that is closed keeps its clips and meshes as compressed native bytes, and the first use decodes them on the
game thread.

- Lift: the start of `Escape_Off_CS` prepares the cast of the scene, which needs two long clips, one for the arms of
  Faith and one for Kate. On the host they are 12.31 ms of the 12.65 ms of that step. BeginPlay itself is almost nothing.
- Chase: the machine gun of the first gunner (`SK_FNMinimi`). It is not the helicopter.
- Avenue: the body of a patrol guard (`SK_TKY_Cop_Patrol_PK`).

A guard needs his body in the tick in which his factory runs, and his weapon ten ticks later. Flight has nine of these
meshes.

## Change
`DecodeReader` is a thread that decodes kept clips and meshes. The game thread collects all that a decode reads: the
bytes, shared with the package, and the description of the clip or the place where the data of the mesh begins. So the
thread sees no object, no package and no name. The first use takes the result, gives a mesh its names, bones and
materials, and frees the kept bytes.

- What to ask for: nobody searches for it. The bind already reads every object of a level, in steps against the clock.
  On its way it now writes down the Matinee actions and the meshes of the guards that the Kismet can make.
- When to ask: in the ticks after the bind, in the same steps. A step is one scene, one track or one mesh, and then the
  game looks at the clock. When the time of the tick is over, the next tick goes on.
- Clips: the start of the level waits for them. It waits between two visits, and then at most two seconds.
- Meshes: nothing waits for them.

A package that keeps a mesh also keeps the place where the native data of that mesh begins. So the question about a mesh
decompresses nothing on the game thread.

`Matinee::skeletal_targets` now finds the Matinee actions of a level by the class number in the export table. Before, it
read every object of the level.

## Why it is safe
- The thread runs the same code on the same bytes with the same rounding. The game checks again that the description of a
  clip is still the one that the thread was told.
- The order of all script effects is the same. Only the start of a level can come some ticks later on the console, and
  no part of the level has begun before it.
- The first use never waits. If the result is not there, the request goes away and the game thread decodes as before.
- A level that leaves takes its requests with it. A decode that still runs then keeps its own bytes until it ends.

## Proof
- `decode_ahead_every_asset_of_the_tutorial`, `_of_edge` and `_of_flight`: 4,574 clips and 149 meshes, each one decoded
  both ways and compared bit by bit. The first one also tests a late thread and a level that leaves.
- `decode_ahead_asks_about_a_level_in_steps`: with a clock that is always over, `Escape_St1_Spt` takes 115 steps, and
  the thread gets the same 13 requests as in one step.
- `me_campaign_start_*`: the questions go on tick after tick, the start waits between two visits, gives up after two
  seconds, and stays in its visit when nothing limits the time of a tick.
- Whole Flight on seeds 1 to 3 and the route with deaths: the same state every tick, also with
  `ME_DECODE_AHEAD_CHECK`, `ME_DECODE_AHEAD_SLOW` and `ME_DECODE_AHEAD_LATE`. All nine meshes came from the thread.
- Eight wrong programs fail before 98abe95e: one wrong bit in a clip, one in a mesh, a mesh without names, a start that
  does not wait, a start that waits for ever, a start before its visit, a request for a mesh whose level left, and a wrong
  list of Matinee actions.

## Gain
| Part | Host | Vita |
| --- | --- | --- |
| Lift, start of the level | 12.65 ms before, 0.8 ms after | 546 ms before, not measured after |
| Chase, first machine gun | 2.78 ms before, 0.13 ms after | 116 ms before, not measured after |
| Avenue, first patrol guard | 2.46 ms before, 0.25 ms after | 99 ms before, not measured after |
| Peak of the heap in Flight | 246.87 MB before, 247.05 MB after | not measured |

Asking for all meshes of a level when it is bound costs 1.68 MB at the same peak, so the game asks only for the guards
that the level can make.

## Limits and reuse
- `decode_ahead_slow.flag` on the Vita and `ME_DECODE_AHEAD_SLOW` on the host bring back the decode at the first use.
- The thread and `ArrivalHooks::ready` know no game. Another game gives its own list of clips and meshes.
- One step of the questions, a scene, a track or a mesh, cannot be cut.
- The first use of a mesh still reads its first 16 KB on the game thread, 0.1 to 0.3 ms on the host.
- `ME_STREAM_CONSOLE` takes no time for the wait.
- Meshes of characters that no factory of a level makes are not asked for.
