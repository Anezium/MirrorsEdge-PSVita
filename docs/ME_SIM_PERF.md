# ME_SIM_PERF — SP00 live simulation cost

Branch `t3/optimize-sp00-simulation-cost`. Deterministic host replay of the
first 600 ticks of the SP00 live session (movement, jump, slide, Kismet and
the UnrealScript VM) in a Release `-O2` host build, used to profile and cut
the per-tick cost of the four phases that dominate the Vita frame:
`RootCollision`, `RootAnimTree`, `RootScript`, `RootKismet`.

## Harness

`tests/unit/test_me_sim_perf.cpp` is opt-in because the cooked packages are
private:

```
ME_SIM_PERF_REPLAY=1 ME_DATA_ROOT=<data root> ./amr_unit_tests me_sim_perf
```

It boots `me-course7-pack` + `me-course7-alc` (overridable with
`ME_SIM_PERF_PACK` / `ME_SIM_PERF_ALC`), scripts a jump and a slide, measures
600 ticks after warmup and prints per-phase millisecond means plus FNV hashes
of the pawn state, camera trace, challenge state and VM step counters. The
replay is bit-deterministic: identical hashes across runs and machines.

Golden hashes (baseline and optimized builds must match exactly):

```
ME_SIM_PERF_HASH rows=600 pawn=4aadc184450e1abb camera=f7fe8f21d8921ade challenge=f21d14b1b2135091 vm=c73ae696d02f74fe
ME_SIM_PERF_STATE pos=3644.59546,-7903.98047,5915.75244 vel=0,0,0 move=1 phys=1 track=3 states=10806 jump=1 slide=1 errors=0 missing=0
```

## What was optimized

### 1. Collision: motion-candidate validation keyed on collision writes (`actor_collision.cpp`, `vm.cpp`, `world.cpp`)

`TouchBroadphase::motion_candidates()` validated its cached snapshot by
re-reading every collision-relevant guard word of every actor — 5375 guard
reads per validation, ~4000 validations per 600 ticks, i.e. roughly a third
of the entire collision phase spent proving that nothing had changed.

Collision-relevant state only mutates through a handful of paths, and all of
them now funnel into `actor_collision_note_write()`:

* `Vm` object/bool stores to `CollideActors` / `bCollideActors` /
  `CollisionComponent` (`EX_Let`, `EX_LetBool`),
* `World::set_bool` / `World::set_object` writes of the same properties,
* the existing structural invalidations (spawn/destroy/move) were already
  covered by the broadphase epochs.

Validation now compares one epoch counter. Probe before/after over the same
replay:

```
before: validations=3959 rebuilds=5  guard_scans/val=5375.4 validate_us=27921.95 (total)
after:  validations=3922 rebuilds=42 guard_scans/val=0.0    validate_us=0.00
```

(The 42 rebuilds are genuine content changes; the guard scan is gone.)

### 2. AnimTree: cached property resolution in the sequence tick (`animtree.cpp`, `animtree.h`)

`advance_sequences` iterated ~86 sequence nodes per skeletal component per
tick (only ~2.5 of them active) and re-resolved `bPlaying`, `bLooping`,
`Rate` and `CurrentTime` through the name table and the class property list
for every node — three components per frame. Class layouts never change once
linked, so the four `Property` pointers are now resolved once per node and
cached in `AnimSequenceState`; the values themselves are still re-read from
the object every tick, preserving the exact sync semantics with script-side
writes.

AnimTree section timings (microseconds per tree tick, instrumented build):

```
section         before   after
owner_state      0.34     0.26
selectors        4.38     3.71
visit_weights    4.23     3.75
advance_seq     12.16     7.95   (-35%)
build_pose      34.79    32.84   (FP kernel, unchanged by design)
root_motion      0.45     0.49
```

`build_pose` is dominated by the floating-point pose kernel itself (~2.6
active leaves x 94 bones x ~79 sampled tracks per tree tick). Because the
verification requires bit-identical bone transforms, that arithmetic must be
evaluated in the same order with the same rounding; it was deliberately left
untouched. The distribution counters (`ME_ANIM_PROBE=1`):

```
seq_nodes=86.0 active=2.5 ensures=1.5 notifies=1.5 eval=45.9 leaves=2.6 bones/leaf=94.3 tracks/leaf=79.0
```

## Measured host impact

Host timings are noisy; figures are medians of repeated 600-tick runs of the
same binary interleaved with the frozen baseline binary
(`wt-sim60-build/baseline/amr_unit_tests_baseline`). Milliseconds per tick:

```
phase        baseline   optimized   delta
tick total    ~0.44       ~0.37      ~-16%
collision     ~0.13       ~0.10      ~-21%
anim          ~0.12       ~0.11      ~-12%
script        ~0.13       ~0.11      ~-20% (includes nested collision)
kismet        ~0.035      ~0.032     (untouched)
```

Host timings understate the Vita benefit: the eliminated work is memory-
latency-bound pointer chasing and redundant property scans, which cost
several times more on the Cortex-A9 than on the host. The collision guard
scan alone was ~35% of the collision phase by direct measurement.

Golden hashes after both optimizations: unchanged (see above), and the
state line shows identical position, movement/physics state, 10806 movement
state transitions, jump=1 slide=1, zero event errors, zero missing natives.

## What was tried and rejected

* **Kismet impulse-scan elision** (`kismet.cpp` is outside the owned scope):
  gating the per-tick output-impulse scan on write/activation counters
  diverged the replay (`SP00 intro did not reach the jump prompt`) because
  impulses can be parked on inactive sequences and become visible through
  activation paths the counters did not cover. Reverted; the scan is
  behaviorally subtle and the phase is the smallest of the four (1.56 ms of
  18.6 ms on device). A correct version needs write coverage inside the
  VM property stores for sequence objects, i.e. cooperation with the
  Kismet owner.

## Verification

* Determinism: golden hashes identical before/after each optimization
  (exact match, no ULP drift).
* `amr_unit_tests`: 1158 cases, 0 failures (host, Release).
* `me_parkour_probe`: 19/19 SP00 parkour cases pass with 0 VM errors and 0
  missing natives (jump runjump slide crouch reaction turn vent vault fence
  wall gap grab vertical climb roll spring beam zip challenge).
* Vita cross-compile (`ME_VITA=ON`, VitaSDK, Release): see below.

## Reproducing

```
cmake --build <build> --target amr_unit_tests me_parkour_probe
ME_SIM_PERF_REPLAY=1 ME_DATA_ROOT=$D ./amr_unit_tests me_sim_perf
for c in jump runjump slide crouch reaction turn vent vault fence wall gap \
         grab vertical climb roll spring beam zip challenge; do
  ./me_parkour_probe $D/me-course7-pack $D/me-course7-alc $c
done
```
