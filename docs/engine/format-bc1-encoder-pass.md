---
title: Keep the better of the two passes of the BC1 encoder
kind: format
scope: engine
status: host-proven
commits: [ebdb8aea]
files: [src/host/bc1_encode.h, tests/unit/test_me_material_graph.cpp]
games: [Alice, Mirror's Edge]
---
## Problem
Small coloured or pale squares, 4 by 4 texels, in cooked images that are nearly plain. They showed first on the
plastic strips of Flight.

## Cause
The offline encoder places the two endpoints of a block on the main axis of its colours, then moves them once by least
squares. On a block whose colours differ by one step the least squares solution can lie far outside. After rounding, the
second pass was kept without a comparison, up to 57 of 255 away from the source.

## Change
The encoder adds up the error of each pass and keeps the better one. A tie keeps the second pass, as before.

## Why it is safe
By construction no block gets a larger error. The format, the size and the number of mips do not change. The BC3 images
use the same colour blocks.

## Proof
`me_bc1_nearly_plain_block_keeps_its_colour` is red on the old encoder. On two million nearly plain random blocks the
largest error goes from 57 to 6, and the blocks that are off by more than 12 go from 58169 to 0.

## Gain
In Flight 803 of 1066 cooked images change. In 132 of the 801 that are not strips some blocks change by more than 16 of
255: 1561 blocks of 738304. The most are in `M_MallStoreFront_02` (31% of its blocks) and two advertisements.

## Limits and reuse
The names of cooked images hold their hash, so a comparison with a cook from before this change shows most images as new.
