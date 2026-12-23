---
title: Remove a level in one pass over the native tables
kind: perf
scope: engine
status: host-proven
commits: [7d357218]
files: [src/core/object_set.h, src/core/world.cpp, src/core/streaming.cpp, src/core/linker.cpp, src/core/vm.cpp]
games: [Mirror's Edge]
---
## Problem
Removing a level took up to 52.8 million host instructions on the Flight route.

## Cause
Each departing object needed a hash node. Every native table looked up the whole set of departing objects,
even when the table had only a few entries. Several tables did this twice.

## Change
`ObjectSet` keeps addresses in insertion order and uses a flat array of indices for membership tests.
`World::release_level` runs Kismet, collision and world cleanup together. Small tables check each key
against the set. The [holder list](perf-departure-holders.md) identifies survivors whose base, attachment
or component links need to change.

## Why it is safe
Between release and collection the set can only grow. If its size changed, the final pass repeats cleanup
with the complete set. Membership tests never dereference a key. The collector still clears references and
returns slots in the original order. Check mode also searches every survivor for missed links.

## Proof
The original host comparison of 31681c67 against a99d2216 covered 66,224,466 actor rows over 16,947 frames
and 848 property snapshots. All hashes matched.

## Gain
Host measurements from the original Flight runs on the Mac include the
[code check change](perf-departure-code-check.md). One clear of St1_Spt fell from 52.8 to 11.5 million
instructions and R1_Spt from 40.0 to 7.9 million. Counts include concurrent work in the process.
Vita frame times remain unmeasured.

## Limits and reuse
Use this shortcut only when no script can run between release and collection. A native subsystem that keeps
object pointers outside reflected storage must still register an unload listener.
