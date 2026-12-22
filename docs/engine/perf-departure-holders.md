---
title: Clear references to a leaving zone from a list of holders
kind: perf
scope: engine
status: proposed
commits: []
files: [src/core/departures.h, src/core/linker.cpp, src/core/linker.h, src/core/props.cpp, src/core/vm.cpp, src/core/streaming.cpp, src/core/instance.cpp, tests/unit/test_streaming.cpp]
games: [Mirror's Edge]
---
## Problem
On the console the unload before the arrival in E3 stops the game thread for 802 ms, 717 ms of them in the collection
(686 ms in the linker). A drop of 23 objects still takes 411 ms.

## Cause
Every reference to a departing object has to be cleared, and nothing recorded where those references are. The
collection therefore read all 156,407 survivors. They held 0 to 38 references to what left.

## Change
- `kMayLeave` marks what can leave: exports of a streamed level, and VM objects that go with their outer, their
  archetype or their pawn.
- Every store of a reference to a marked object puts the owner on the holder list of the linker, unless both belong
  to one package. The VM reports its assignments and every reference it lends to native code. Native code that writes
  a property buffer calls `store_reference`, `note_reference`, `note_store` or `remember_references` (`departures.h`).
- A drop has two steps. `Linker::clear_departed` clears the references in the holders, removes paths, slots and table
  rows, and is complete when it returns. `Linker::purge_departed` gives the slots back in the old order.
- The memory of the departed objects is freed by `Linker::reclaim`, about 1 ms per tick. Nothing refers to it.
- A package lists the packages that can leave and that it imports from, so other import tables are not read.

## Why it is safe
The references are cleared in the same call as before, so script sees the same values on the same tick. Slots return
in the same order, so later objects get the same numbers. When something cannot be described (an unmarked object in
the drop, a package linked before tracking, a script struct default) the drop uses the full walk. A game other than
Mirror's Edge always does, because its native code was not run through the check.

## Proof
- `ME_GC=check` runs the full walk behind the list and throws when it clears anything. It also walks everything every
  60 ticks and compares with the list.
- `streaming_departure_check_catches_one_unreported_reference` stores one reference without a report: check mode fails.
- `streaming_departure_clears_in_one_step_and_purges_later`: nothing is reachable after the first call, and no slot is
  reused before the second.
- The 15 staged checkpoints give the same graph, dispatch and actor digests as before. The three staged replays pass in
  check mode with no unreported reference.

## Gain
Host: a drop reads 18 to 209 holders instead of 97,000 to 170,000 survivors in the staged replays. Instruction counts
follow. Vita: not measured.

## Limits and reuse
UE3 reaches a similar cost by never visiting the objects loaded at boot. This goes further: zones that stay are not
visited either, for the price of one test per stored reference. A pointer that native code keeps outside of reflected
properties is still not found: use an unload listener. `gc_full.flag` in `ux0:data/me` brings the old walk back for a
measurement, `gc_check.flag` logs what the list missed.
