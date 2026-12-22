---
title: Bind Kismet fields once and scan outputs only after a write
kind: perf
scope: engine
status: host-proven
commits: [fdf58581, f98d9ca0, c16585c0, 22260fed]
files: [src/core/kismet.cpp, src/core/kismet.h, src/core/vm.cpp, src/core/matinee.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Kismet has almost nothing to do on most ticks, yet it was the largest user of name lookups: 2,906,177 calls of
`find_prop` out of 3,402,517 over 900 ticks of Alice L1, 2,093,772 of them in Matinee (`docs/TICK_COST.md`).

## Cause
Each tick visits every sequence object, looks up `OutputLinks` by name, and reads `bHasImpulse` in every output.

## Change
1. Field layouts are bound once per class: `kprop(object, KField)` in `src/core/kismet.cpp`. Matinee binds curve
   and key fields once per play. Actions are dispatched on a small integer kind, not on a path string.
2. Each sequence keeps the list of its objects that have outputs, with offset and stride.
3. Two counters say if any output may have changed: `output_epoch_` for native writes and
   `Vm::output_links_epoch()` for script writes. A sequence is scanned only if one moved since its last scan.
4. The order of sequences is prepared once (`schedule_`) and rebuilt when `schedule_dirty_` is set.

## Why it is safe
A first version of step 3 was wrong and was removed (see
[the rejected entry](rejected-kismet-scan-counters-v1.md)): an output can be set on a sequence that is not active,
and appear later when the sequence becomes active, without any new write. So **a sleeping sequence never marks
the counters as seen**. The counters are stored before the scan, so an output fired behind the scan cursor stays
pending for the next tick, as before. Link arrays, delays and flags are read live. Checkpoint restore and level
changes set `schedule_dirty_`.

## Proof
fdf58581: 3,655,343 script steps, 900 raw rows and the `amr_run` CSV unchanged. c16585c0 and 22260fed add tests on
inactive sequences, VM writes to pins, level replacement and checkpoint restore.

## Gain
| Scene | Host | Vita |
|---|---|---|
| Alice L1, 900 ticks, `find_prop` calls (step 1) | 3,402,517 -> 502,377 | not measured |
| Mirror's Edge rooftop tape, Kismet per frame | not measured in isolation | whole builds: Q11 4.033, Q12 3.197 ms (steps 3 and 4 entered between them) |

## Limits and reuse
A native that writes `bHasImpulse` itself must increase `output_epoch_`. No game assumption otherwise.
Order rules: [Kismet order](rule-kismet-impulse-order.md).
