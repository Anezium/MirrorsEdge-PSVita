---
title: Filter teleport contacts in snapshot order
kind: perf
scope: engine-in-game-file
status: vita-measured
commits: [142071ed, 19f576b7, 68094aa0]
files: [src/core/actor_collision.h, src/core/actor_collision.cpp, src/vita/me_main.cpp, tools/me_pad_bench.cpp, tests/unit/test_actor_collision.cpp]
games: [Mirror's Edge]
---
## Problem

Teleporting bots pay for two passes over the level, including thousands of actors without usable collision bounds.

## Cause

The touch grid omits world geometry and some primary components. It can also retain an old volume shape. Using it alone would lose contacts.

## Change

Keep a sorted list of potential destination slots alongside the touch index. Never use the touch grid's bounds. Track two exclusions by their decisive live word. One has a clear collision bit. The other has a non-null primary component of an unsupported type and no actor-level radius, height or brush field. Reinsert any changed gate in slot order before the next scan. Keep the original live filter for every candidate. teleport_full.flag restores the original snapshot scan.

## Why it is safe

The collision bit must be set for destination_pair. A non-null primary wins over both cylinder links in actor_shape. With no actor-level fallback, only cylinder, box and brush components can yield valid bounds. Streaming volumes never pass destination_pair. The index shares the touch index's actor and property lifetimes. Unload or linker replacement discards all bindings. A list edit preserves only the unchanged prefix.

The moved shape and original actor order stay fixed. After a callback recheck all remaining gates, even raw VM writes. If a callback edited the list, use the whole remaining snapshot instead. Each nested teleport owns its cursor. This preserves first veto, spawn exclusion, deferred EncroachedBy and old Touching cleanup.

## Proof

ME_CHECK_TELEPORT=1 runs the full contact test on every rejection. The randomized test compares callback order, vetoes and touch counts in 800 worlds. Rejecting box components on purpose failed 290 checks. Ignoring newly enabled collision bits in the index failed 161. Both mutations were confined to test builds. The synthetic callback test covers movement, collision enable, destruction, spawn, old touches and an EncroachingOn veto in both modes. All five tapes matched aeb0ff5f with ME_CHECK_BINDINGS=1 in check mode and with each fallback switch separately. Each configuration compared 3,930 frame records plus draw, trace and prop bytes. Address and thread sanitizers passed E3 and Plaza. The Vita build linked successfully.

The normal host suite passed 887 cases with two partial, 676 skipped and no failures. With archived London and partial W1 packages, 281 passes, four failures and 19 skips were common to both revisions across collision, Kismet, world, navigation and related filters. Five new tests passed. The archive lacks VoT_04, VoT_04_AL, VoT_05_NPC, VoT_06_S and a complete set of navigation graphs. The missing data prevents full W1 validation.

## Gain

Host medians of three alternating runs for the first filter. Destination µs on E3 frames 5, 18 and 24 fell from 1124, 754 and 482 to 881, 687 and 386. Independent review measured 1144 to 834, 609 to 529 and 374 to 343. Both scans still visited every slot.

Five alternating runs against 6e64211e with ME_TIMERS=1 on a shared host gave medians of 2649 to 427, 1704 to 372 and 1169 to 244 µs for E3 frames 5, 18 and 24. Another build was running during parts of the series. The absolute figures vary considerably with contention. A five-run repeat pinned to cores 4, 12 and 14 gave 1936 to 491, 1195 to 442 and 885 to 294 µs. Both frame 5 medians remain above 350 µs.

Vita, build c7990c4d, E3 replay, 240 frames, three passes each with and without `teleport_full.flag`, same path, draws and triangles in every pass. `destination` fell from 0.31 to 0.09 ms per frame. The intervals of frames 5, 18 and 24 fell from 82.9, 51.6 and 45.8 ms to 56.6, 37.0 and 36.5 ms. Frame 23 did not change (83.7 and 83.8 ms).

### Captured brushes during pursuit

Share the captured model lookup with the pawn point probe. Only reject a disjoint primary
brush box while both links and Location, Rotation, PrePivot, DrawScale3D and DrawScale match.
The encroachment pass can already exclude a primary brush as world geometry. Recheck the
remaining slots after each callback. Keep the full contact test for uncertain cases.

All 42 actor collision cases passed under AddressSanitizer with ME_CHECK_TELEPORT=1. Trusting
the initial box after raw changes failed seven checks. On one 3,580-tick host replay, the
aircraft and ammunition rows matched byte for byte with and without the filter.

Host, Avenue ticks 1200 through 2249, Apple silicon process instructions per tick on the same
input. The pawn geometry base 064ffcc5 used 20.837 million, pursuit used 21.761 million and
pursuit with this filter used 21.150 million. Touch checks on the calling thread fell from
617k to 105k. Peak live heap was 205.23, 204.98 and 205.04 MiB respectively.
Vita estimate at 26.8 FPS for pursuit including the filter is +0.56 ms by process instructions
and +0.64 ms by calling thread instructions. This addition has no console measurement.

## Limits and reuse

E3 had about 158 initial candidates across roughly 4,335 slots. The other actors still cost one flag or component read per pass. The vectors and one scan used about 74 KiB projected from E3 and Plaza capacities with 32-bit pointers, excluding allocator overhead. The amount depends on the map. Keep these tests in step with actor_shape. The timer includes callbacks and counts nested teleports twice.
