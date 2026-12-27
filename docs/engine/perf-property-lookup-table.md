---
title: Per-struct property table and memoised names
kind: perf
scope: engine
status: host-proven
commits: [e61d28a1, 4dcb2b03, 8565feae, 10b43b63, 79f09786]
files: [src/core/linker.cpp, src/core/names.h, src/core/world.cpp, src/core/vm.cpp]
games: [Alice]
---
## Problem
Native code asked for script properties by name on every tick, and that lookup was most of the world tick.
On the Alice route `amr_world`, 900 ticks, host Apple M5, `find_prop` took 67% of the samples
(`docs/PERFORMANCE.md`). The console run counted 5.5 million `find_prop` calls in 900 ticks (79f09786).

## Cause
`Struct::find_prop` walked every property list of every parent. Each call also built a `Name` from a C
string: lower-case copy, hash, table probe.

## Change
Three layers, from the lowest up.
1. `Struct::prop_index` (`src/core/linker.cpp`): when a struct has more than 16 properties, the link step
   builds an open-addressed table stored in the struct itself. The key is (name index, name number). The
   most derived declaration goes in first, so it hides a parent of the same name. Smaller structs keep the
   linear scan, which is as fast.
2. `NameTable::intern(const char*)` (`src/core/names.h`): a memo keyed by the pointer of the string
   literal. It compares the text again before use, so a reused buffer cannot return a wrong name.
3. `World::prop_of(object, "Name")` (`src/core/world.cpp`): a 256-slot cache keyed by the literal and the
   class, for native code that does not keep its own binding.

The properties read for every actor (`bDeleteMe`, `bTickIsDisabled`, `LifeSpan`, `Timers`, `bStatic`) are
resolved once in the `World` constructor.

Each world event owns a zeroed `ParmBuf` for one invocation. The VM leaves the function's local,
out and return properties in that buffer. Read results before the buffer leaves scope. Its destructor
walks the linked function's own properties and releases those that own memory, including the local
strings of a timer that ran several times in one tick or raised a script error.

## Why it is safe
A class layout never changes after linking, so a `Property*` stays right while its package is loaded.
Only layouts are cached, never values. `World::refresh_property_cache` clears the cache when
`linker_generation()` or `binding_revision()` moves, that is when a linker dies or a level changes the
bindings. Without that check, a class freed by a level unload could be reused at the same address.

## Proof
`amr_world`, 900 ticks: 3,784 script steps before and after, same log (`docs/PERFORMANCE.md`). 79f09786:
same output for three `amr_world` commands, 232 unit cases pass.

Run `me_timer_releases_string_locals` under LeakSanitizer to check timer ownership. On the old
path all three strings leaked. See the [Flight replay](../../reports/g30-gpu-gxm-strset/README.md)
for the retail check.

## Gain
Alice only. Mirror's Edge was first run on code that already had these tables.

| Scene | Host (Apple M5) | Vita |
|---|---|---|
| `amr_world`, 900 ticks | 1.263 -> 0.182 ms per tick | not measured in isolation |
| Same, with scripted input | 1.217 -> 0.183 ms per tick | not measured in isolation |
| Heap allocations per tick | 2,364 -> 949 | not measured |

The host figures cover the four first commits together. Source: `docs/PERFORMANCE.md`.

## Limits and reuse
Nothing here depends on a game. In new native code, resolve the property once per class and keep the
pointer; the caches are for code that cannot. The threshold of 16 was chosen on Alice's classes.
Detail: [PERFORMANCE.md](../PERFORMANCE.md).
