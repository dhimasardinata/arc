# Performance record · greenhouse v1

## Reproduce

From the repository root, on an otherwise idle host

```sh
make -C lab test bench
make -C lab compare
```

The second command runs only the full-model benchmark and compares its new
measurement to [the first v1 measurement](world-v1.csv). It exits nonzero on
a >20% increase in any median. This is a noise-sensitive investigation
trigger for a matched host, not a portable performance target. It also reports
P95 changes. On a different host retain an independently reviewed CSV from
`lab/build/bench-world` and pass its path relative to lab via
`make -C lab compare BASELINE=path.csv`. The checker validates the workload
size and never updates its baseline. Review code and outputs before adopting
a new baseline. Do not run timing gates on a contended CI machine.

## Scope and methodology

At e831a93 the original benchmark passed with a control tick of 55.62 ns/op
(250,000 operations, one run). Rebuild with `./tools/host-bench.sh`.
The measurement used the same GCC settings directly on tests/host/bench.cpp
before CMake was available. Its tick has different semantics, so there is no
legacy full-simulation speedup figure.

The new benchmark uses the x86-64 Linux VM described in [queue measurements](queues.md)
with GCC 14.2, -O3, C++20 and FP contraction disabled. No CPU pinning. One sample
is a complete 24-hour simulation with the two-hour outage, 2,883 events and
1,441 retained minute frames. Vary only seed. The first 20 warmups are
overwritten. The 2,000 retained samples use seeds 20 through 2019. Alternate
sorted and heap execution order. The third measurement restores the initial
world by assignment and repeats the sorted simulation. Same input, same
precision. Each iteration checks every frame for equality and checks event
count outside the timed region. No text parsing, trace storage, UI, process
startup or serialization in the interval. Clock is C++ steady_clock. Percentiles
are nearest ranks on durations for entire runs. Per-event values divide P50
by event count. They do not measure individual dispatch latency.

| Path | P50 µs | P95 µs | P99 µs | P99.9 µs | Range µs | ns/event | events/s | sim s/s |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Sorted | 50.464 | 145.341 | 303.257 | 998.062 | 49.773–2,216.206 | 17.50 | 57,129,835 | 1,712,111,604 |
| Heap | 54.822 | 151.834 | 298.227 | 1,071.640 | 54.231–11,439.339 | 19.02 | 52,588,377 | 1,576,009,631 |
| Restore plus sorted replay | 50.304 | 147.926 | 291.885 | 1,660.289 | 49.773–6,692.190 | 17.45 | 57,311,546 | 1,717,557,252 |

Replacing the array with a heap added 4.358 µs per day at the median (+8.64%).
Heap P99 was 5.030 µs lower (−1.66%). Variability dominates the latter difference.
Use the simpler array for this bounded case. See the [separate scale sweep](queues.md)
before choosing a shared scheduler. Restore plus replay includes a copy that the
compiler can optimize. It does not isolate copy time.

The [initial prototype](world-prototype.csv) placed the relay states apart.
Grouping them and adding observer failure handling reduced the world from 264
to 256 bytes (8 bytes, 3.03%). Sorted median went from 50.434 to 50.464 µs
(+0.030 µs, +0.06%). No speed gain established. Same tests, variable VM load.
Two reruns recorded [50.534](world-repeat.csv) and [50.274](world-sweep.csv)
µs for sorted. [Repeat queue measurements](queue-repeat.csv) include both
short and long cases. The one-million-room heap burst varied from 398.30
to 465.06 ns/event across sweeps. No full-day million-room measurement.

Native executable 20,896 bytes, stripped Wasm 50,619 bytes, Wasm linear
memory 1,900,544 bytes for this build. The static illustration alone is
2,472,183 bytes. Browser history copies, layout, source archive and decoded
image memory are additional. Inspect with `wc -c lab/build/arc-lab lab/build/web/*`
and the parity test. The next measurements should isolate checkpoint copies,
browser playback and export memory, then test state layout under independent
multi-room execution. No measured cloud cost, parallel efficiency, browser FPS,
silicon timing or per-step allocation profile.

The [final controller-policy refactor](world-controller.csv) retained the 256-byte
state size. Relative to the first v1 run, sorted P50 changed from 50.464 to
50.344 µs (−0.120 µs, −0.24%), while P95 changed from 145.341 to 178.233 µs
(+32.892 µs, +22.63%). P99 was 556.819 µs and P99.9 was 1,386.497 µs.
Its 2,000 runs ranged from 49.703 to 1,878.816 µs. The matching frame checks
passed. The data provide no reliable evidence of a speed improvement from
making the controller replaceable.
