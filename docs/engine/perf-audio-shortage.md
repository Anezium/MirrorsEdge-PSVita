---
title: Restore the mixer as the output queue drains
kind: perf
scope: engine-in-game-file
status: host-proven
commits: [183e78420]
files: [src/core/audio_ring.h, src/vita/audio_out.cpp, src/vita/me_audio_bridge.cpp, src/vita/me_audio_bridge.h, tests/unit/test_audio_ring.cpp]
games: [Mirror's Edge]
---
## Problem
One short grain during a long streamed arrival in chapter 2 was followed by six silent
grains. Together they cost about 149 ms at 48 kHz.

## Cause
After the port had started, a short read forced it to wait again for all eight grains
of startup reserve. A mix between game ticks could start only below four grains.
The recorded shortage had no lowered mixes. Priority recovery covers a separate risk
when mixing below the skin threads is enabled.

## Change
Start with the configured reserve. After a shortage wait for at most four grains.
Let a wakeup between ticks supply one grain below six. Under three grains the drain
can restore the mixer to its usual priority if it was lowered.

## Why it is safe
The initial prefill and the one-grain mode stay unchanged. One port has one producer.
The worker publishes its thread ID before lowering priority and rechecks the flag after
the system call. The drain never needs to hold a reference to a world or bridge.

## Proof
The audio_ring_reprime_after_shortage case fails with the former thresholds. It checks
startup, recovery, inline mode and both sides of the reserve threshold. The five
sound-enabled route comparisons against bad13cbf16 match at every recorded state.

## Gain
Host tests put the recovery threshold at 4,096 frames instead of 8,192. The emergency
reserve threshold moves from 85.3 to 128 ms. Vita playback and scheduling need a
hardware run to measure the gap.

## Limits and reuse
The queue cannot hide an arbitrary stall. Reader can use the additional audio out timing
line at shutdown. It reports sink_gap_us between pushes and the queue in frames and
priority flag at the last shortage as shortage_queued and shortage_mix_low.
