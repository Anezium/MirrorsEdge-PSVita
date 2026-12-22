---
title: Give a large array a kernel block when the heap has no hole for it
kind: platform
scope: engine
status: vita-measured
commits: [7d795aca, 8512f677, 29e81220]
files: [src/vita/scene_storage.h, src/vita/scene_file.cpp, src/vita/scene_lod.cpp, src/vita/scene_prefetch.h, src/vita/scene_app.cpp, src/vita/me_main.cpp]
games: [Mirror's Edge]
---
## Problem
After a long session the change from zone E2 to E3 of Flight ended the game with `std::bad_alloc`, with 88,265,408
bytes free in the heap.

## Cause
The free bytes were in pieces. The vertices of E3 need 21,633,024 bytes in one piece, 63,792 more than those of E2, so
the hole that E2 left was too small. The log does not name the allocation that failed; this is the largest one. The
checks before the read compare totals and cannot see it. The worker failed, then the normal load failed the same way
and nothing caught it.

## Change
- Vertices, indices and LOD indices use `SceneArray`, a `std::vector` with its own allocator: the heap first, then a
  physically contiguous block (`USER_MAIN_PHYCONT_RW`, whole MiB), then a user block (`USER_RW`, 4 KiB).
- The contiguous pool comes before the user pool because the application uses its 27,262,976 bytes for nothing else.
  The user pool must also hold the next renderer.
- A table of 16 entries gives the owner of an address, so moves, swaps and frees on another thread are safe.
- A read during play passes `SceneFallback::None` and never takes a block.
- A zone that cannot load goes back to the menu with a reason in the log. Before, only a resumed game did this.
- New log lines: `swap_heap` (used, arena, largest block that `malloc` gives, free user memory), `swap_retained` (sounds
  and animations kept), `scene_storage` (owner and size of each array) and `play_heap` every 60 s of play.
- `ux0:data/me/scene_blocks.flag` makes every array of 1 MiB or more act as if the heap had no hole, to test the blocks on
  the console without a long session.

## Why it is safe
When the heap has room, the allocation is the same as before. At a zone change the old renderer has stopped, with
84,934,656 bytes of user memory free. In the worst case no large array fits in the heap. The vertices then use the
contiguous pool and the two other arrays the user pool. For E4, the largest zone, the user pool keeps 60.4 MB, and its
renderer took 39.8 MB. If the console refuses contiguous blocks, everything uses the user pool: E3 still fits, with
about 6 MB left, but E4 and E5 fit only if one large array finds a hole in the heap.

## Proof
Unit tests `me_scene_storage_moves_and_frees_with_the_right_owner`, `me_scene_load_survives_a_fragmented_heap`,
`me_scene_failed_swap_load_goes_back_to_the_menu`, `me_scene_largest_heap_block_is_measured`, and with game data
`me_scene_flight_swaps_fit_without_a_heap_hole` (E3 to E8). The storage, load and Flight tests fail when the fallback is
removed.

On the console, build c7990c4d, one recorded office run across E2 -> E3, 4,348 frames, with and without
`scene_blocks.flag`. With the flag, vertices and indices of both zones were in contiguous blocks and the LOD indices in a
user block. Same path, draws and triangles, 29.79 FPS both times. The reads of E3 took 2,329 + 2,018 ms into blocks and
2,325 + 2,152 ms into the heap. All 27,262,976 bytes of the contiguous pool were free again at the end. The probe of the
largest hole took 14 to 15 ms. Not proven: a long session that fragments the heap by itself, zones after E3, and the
return to the menu on the console.

## Gain
Not a speed gain.

## Limits and reuse
The used heap grows from zone to zone: 175.9 MB before E4, 186.7 before E5, 194.9 before E6, although E5 keeps only
levels that E4 already had. The code keeps, until the end of the chapter:
- every actor created by a script, with its components and its copy of the animation tree. `World::destroy` marks it, but
  its outer is the persistent level, so no level unload frees it (`Vm::unload_candidates`);
- every sound played or warmed (`AudioMixer::add_asset`); all zones of a chapter share one bank;
- every decoded clip of a package that stays loaded (`AnimCache::sequences`).

The share of each one is not measured. `swap_retained` gives the last two; the rest is game objects. The probe of the
largest block holds that block for a moment, so use it only at a zone change.
