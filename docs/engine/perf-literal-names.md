---
title: Find names and fields of a literal by its address
kind: perf
scope: engine
status: vita-measured
commits: [904c1c24, d7b4e702]
files: [src/core/literal.h, src/core/names.h, src/core/particle_source.h, src/core/world.cpp, src/core/world.h, src/core/linker.cpp, src/core/linker.h]
games: [Mirror's Edge, Alice]
---
## Problem
Natives read fields by name, about 3,800 times per tick in the Office fight of Flight. A read
that hit the cache still cost about 130 ARM instructions, and a name about 200.

## Cause
A caller may pass a buffer whose text has changed, so each hit compared the text again. The two
name memos also divided by the number of their buckets, and the Cortex-A9 has no divide
instruction.

## Change
`is_literal` tells whether a text lies in the read-only data of the program. Such text cannot
change and its address is not used again. For a literal, one table maps the address and the class
to the field, and another maps the address to the name. A hit is two comparisons.

## Why it is safe
Any other text takes the former path, which compares it. Both tables sit in front of the former
ones and are filled from them, so a name enters the name table at the same moment as before. A
new linker or binding revision empties the field table. On the console the test stays inside the
first segment, because the system loads the writable data elsewhere.

## Proof
`tools/vm_compare.py` ran the previous program on the original script path against this one. It
found no difference on Flight from Start to Plaza (seeds 1, 2 and 3), on the Office fight (three
seeds), and on the starts of chapters 2 to 9.
Unit cases: `literal_is_told_from_a_buffer`,
`world_property_cache_rechecks_both_colliding_spellings`.

## Gain
### Host measurements
ARM instructions per tick, counted under QEMU on one seed, before and after:

| Route | Whole tick, median | Whole tick, p95 |
|---|---|---|
| Office fight | 6.506 M to 5.856 M | 9.974 M to 8.972 M |
| Plaza | 4.699 M to 4.242 M | 6.781 M to 6.245 M |

### Vita
Timed together with the [decoded scripts](perf-vm-decoded-code.md): -4.27 ms on the median tick of the Office, spread
0.40 ms. The share of the names alone is not known.

## Limits and reuse
The tables take 40 KB on the console. A platform without the section marks gets `false` from
`is_literal` and keeps the former cost. So does `ME_LITERALS_SLOW=1` on the host and
`literals_slow.flag` on the console.
