---
title: Take the inverse root from one processor and keep wide sums in a double
kind: platform
scope: engine
status: host-proven
commits: [50a12920]
files: [src/core/detmath.h, src/core/detmath.cpp, src/core/inverse_sqrt_table.h, tools/inverse_sqrt_table.py, tools/inverse_sqrt_table.c, src/core/me_parkour.cpp, src/core/skelmesh.cpp, src/core/movement.cpp, src/core/me_path.cpp, src/core/bsp_check.cpp, src/core/component_time.cpp, tests/unit/test_detmath.cpp, tools/pc_function_bench/pcfn.py]
games: [Mirror's Edge]
---
## Problem
The same play of chapters 5 and 7 ended on another tick on the PC than on the Mac: 25,217 and 25,331, 17,894 and 18,012.
A fault seen on the Vita could then be absent from the PC.

## Cause
Two things in `src/core` depended on the processor.

- The PC game makes a unit vector with `rsqrtss` and one Newton step. Our PC build used the instruction, the Mac and the
  Vita started from an exact root. The result differs by 1 or 2 last places. The game then rounds the acceleration of a
  walk to tenths, so on the edge of a tenth a last place becomes 0.1 (chapter 7, tick 7826: -598.5 and -598.4).
- `long double` has 64 bits in our PC build and 53 on the Mac and the Vita. The game sets the x87 to 53 bits
  (`_controlfp`, read by the recorder), so the PC build was the wrong one.

## Change
`detmath::inverse_sqrt_estimate` answers from a table of 8,192 steps, measured with `tools/inverse_sqrt_table.c` on the
AMD Ryzen 7 5800X that made the PC recordings. All builds take it, the PC too. `detmath::refined_inverse_sqrt` adds the
Newton step and replaces the two copies in `me_parkour.cpp` and `skelmesh.cpp`. Each `long double` is a `double`.

The table is a header and not an `.inc`: the key of the cooked files is made of the `.cpp` and `.h` files only.

## Why it is safe
On the Mac the change to `double` leaves the machine code of the six files as it was, but for the order of one `fabs`
and one rounding. The table gives the measured answer for each of its rows in 121 exponents.

## Proof
- Chapter 7 on the Mac: all 17,895 ticks are those of the PC, bit for bit. Before, 57 of the first 7,826 differed.
- Chapter 5 on the Mac: the same up to tick 6,647. There she turns to a guard who stands elsewhere on the PC. The code
  of the guards' ways used `long double`. That this is the reason is not proven: it needs a play of this change on the PC.
- The bench of PC functions on the Mac, against the table of g28 (g29 has none of its own): 11 functions differ, 28
  before. 613 are the same, 590 before. The moves, the ways of the guards and the grabs now give the PC bits.
- `inverse_sqrt_estimate_is_the_one_of_the_recordings` compares the table with the instruction when it runs on that
  processor. `core_sources_compute_the_same_on_each_processor` finds 9 places in the code before this change.

## Gain
Equal plays, not speed. The cost on the Vita is not measured. The table takes 16 KB.

## Limits and reuse
- Another processor has other estimates. With the table that Rosetta gives on a Mac, she dies once in chapter 5. So the
  original game too can end a fight in another way on another PC. This table is the one of the recordings.
- `hull_check.cpp`, `cylinder_check.cpp` and `pc_placement.cpp` still take an exact root where the PC has `rsqrtss`. That
  is the same on all our builds, but not the last bits of the PC. The bench shows it in `cylinder_sweep`: 1.8e-7 on a
  normal, 803 of 4,000 inputs. Before, it gave both sides our root and said "same".
- `std::cos`, `std::acos` and `std::atan2` on a double still come from the library of each system in `me_parkour.cpp` and
  `movement.cpp`. A difference there would need a last bit of a double to change the rounded float.
