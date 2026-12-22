# Flight game-thread work at the existing streaming boundaries

These changes keep synchronous work on its existing owner, on the same
ticks. No schedule, callbacks, visibility flag or worker setting changes.
Use the [staged replay inputs](ME_FLIGHT_STREAMING.md#reproduction).
Take the three adapter cases in separate processes with AMR_TRACE_ARRIVALS=1.

## Measurement method

The machine is shared with builds. Prefer Callgrind instruction counts to
elapsed time. The instrumented run of the last case brackets world frames
754 and 756 separately in Streaming::update_streaming. It starts immediately
before whole-plan preflight and dumps and stops after the last batch collection.
Use the inclusive call edge for the main thread under update_streaming, or
the specific named callee. Do not sum parent and child rows. In particular
the global summary on a second start includes an underflow from other threads
waiting outside the measured interval. The function edges and individual
dump totals do not use that summary. The replay has a mixer thread.

For the comparison, the same Release host objects and same immutable staged
fixtures were used with just the affected translation units rebuilt. This
isolates the changes from an unrelated movement update and avoids mixing
cooks. The baseline includes the accepted timers at 833a842d. Source changes
require fresh boot and collision cooks for normal builds. Timings use three
uninstrumented runs per variant. Each number is the median of the three
sums across 15 ticks. Different columns need not sum to the total.

## Checking state

With a GCC/Ninja host build and the same staged environment variables,
run `python3 tools/stream_identity.py BUILD --save BASELINE` in the baseline
checkout, then `python3 tools/stream_identity.py BUILD --compare BASELINE`
in the candidate. Keep the baseline outside the repository. When testing
an older revision, invoke the new tool by absolute path. It instruments
private copies of the VM dispatch and story tick translation units inside
BUILD without changing the engine or the test inputs. Each test must return
success and reach the exact expected sequence of membership frames.

The output includes slot, VM creation and actor counts and three 64-bit
digests per tick.

* VM call and call_function dispatches in order, keyed by function ID and
  receiver slot or runtime name and class. The sequence is cumulative.
* Linker slots and VM-created objects in order, reflected property values
  including nested arrays, script bytes, state frames, import and export
  bindings and recycled slot order. References use slot and creation order
  instead of addresses.
* Ordered world actors, membership notifications and recorded actions.

These checks do not cover every byte of native state, graphics or sound.
Runtime receivers with identical class and name share a callback label.
The host test assertions and the input sequences remain unchanged.
Two baseline captures matched. Corrupting any one of the three digests in
a replay capture independently made the comparison return failure.

## Results

Callgrind on the same staged R1 departure and Avenue arrival, in millions
of inclusive instructions, rounded to the nearest million.

| Variant | Departure | Arrival | Both | Specific change |
|---|---:|---:|---:|---|
| Baseline | 2182 | 1972 | 4154 | field_split 1422, linker GC 404, StreamInstancer::ensure 1054, lowered_path 147 |
| 26b2c836 | 1453 | 1969 | 3422 | field_split 692 |
| 3b838225 | 1431 | 1970 | 3401 | collect_unloaded_packages 403 to 382 |
| 87ebf9f3 | 1430 | 1763 | 3193 | StreamInstancer::ensure 1051 to 844 |
| 001b1cf2 | 1432 | 1720 | 3151 | lowered_path 147 to 104 |

The combined instruction count fell 24.1%, equivalent to a factor of 1.32
by that measure. The target was 5. The largest saving came from excluding
scalar data while validating detach. The three metadata traversals are still
necessary with this approach. Bytecode validation still accounts for about
241 million instructions. On arrival, component tag parsing and retries
under parse_list cost about 630 million and retaining animations about
293 million, including compression. They remain synchronous.

| Three runs, total ms over all 15 ticks | Unload | GC | Instantiate | Link | Whole ticks |
|---|---:|---:|---:|---:|---:|
| Baseline | 2296 | 2100 | 1529 | 643 | 7531 |
| Reference layouts | 1924 | 2197 | 1573 | 549 | 6885 |
| Class destructors | 2171 | 2575 | 1586 | 573 | 8171 |
| Default copies | 1037 | 1005 | 721 | 584 | 3920 |
| Bulk path folding | 880 | 798 | 746 | 288 | 3087 |

The machine was much quieter by the last two variants. These independent
medians exaggerate the improvement, especially between GC and default
copies. A second comparison alternated original and final binaries on
only the nine-tick zone replay. For the two ticks profiled above,
the three original sums were 821, 1443 and 1482 ms, and the final sums
were 943, 1039 and 1092 ms. The two distributions overlap. All versions
matched the baseline digests. Deliberately losing packed boolean defaults
failed the staged collision identity check during setup.

None of this bounds the game thread's longest slice. There is still a full
departure or arrival in one game update. No device gain has been measured.
