# Decision record 1 — choosing the event queue

Use a descending sorted array for one greenhouse. Its minimum is at the end, with at most seven entries to shift on a successful push. For many interacting rooms sharing one timeline, use the binary min-heap. Independent rooms can instead run as separate experiments. Both implementations use caller-owned fixed storage, reject overflow before mutation, and order the same records by (virtual second, insertion ID). Calling `pop()` or `top()` on an empty queue violates the internal contract and traps on GCC and Clang. The timeline checks for emptiness first.

| Candidate | Push / pop worst case with n live entries | Extra state beyond entries | Workload fit |
| --- | --- | --- | --- |
| Descending array | O(n) / O(1) | Count | Small bound, simple reference, expensive shifts at scale |
| Binary heap | O(log n) / O(log n) | Count | No horizon assumptions, larger queues |
| Radix heap | Bucket redistribution on extraction can touch all n | Key buckets and last minimum | Monotone integer keys fit, many equal times still need deterministic ties |
| Timing wheel | Depends on cascades and bucket ordering | Slot index, horizon, overflow policy | Fixed periodic streams fit, sparse far-future faults require skipping slots |
| Calendar queue | Bucket scans and rebuilds can touch all n | Buckets and width estimator | Synchronized bursts violate uniform-spacing assumptions |

Only the first two have measurements here. Both admit arbitrary future timestamps with no empty-tick loop. The small bounded model gives little room to amortize auxiliary indexes. Revisit bucketed approaches if profiling finds a bottleneck in a large coupled world. No runtime auto-tuning.

## Reproduce

From the repository root with a C++20 compiler, run

```sh
mkdir -p build
g++ -std=c++20 -O3 -Wall -Wextra -Werror -Ilab/include lab/bench/queue.cpp -o build/queues
build/queues
build/queues --single
```

Synthetic workload v1 measures queue work, including event generation and a check value. It omits physics, telemetry, scenario parsing and persistence. Each room adds one sample at second zero plus failure and recovery at hours 12 and 14. A sample enqueues a delivery after the chosen delay and the next sample 60 seconds later until the sample count is reached. Drain all events including late deliveries and faults. Rooms synchronize and share one queue. A one-day workload has 1,440 samples and 2,882 dispatched events per room. This finite count differs from the greenhouse's inclusive end-time convention.

The benchmark checks 100,000 seeded operations at each of capacities 1, 2, 3, 8 and 63, including overflow and timestamp ties. For each workload an untimed pass checks every popped record against `std::priority_queue` with a separate tuple comparator. Timed passes check an order-dependent digest against the oracle. A failed check aborts even under `NDEBUG`. This establishes differential agreement on these cases only.

## Measurements

Linux 6.18.64 x86-64 VM, AMD EPYC 7763, GCC 14.2.0, commands above, 2 CPU quota, 8 GiB cgroup, one benchmark thread, shared host, no CPU pinning. Seven steady-clock wall-time batches per cell, sorted first then heap. Preallocate storage before timing. Each batch repeats the workload 256 times for one room and once for larger populations. The second command with `--single` extends the one-room test to 4,096 repetitions per batch because the short results varied substantially. Both sets appear below. The original short run preceded adding the longer CLI option. Reproducing on other hosts or under load can change the ranking.

Times are median ns per dispatched event [minimum, maximum] of the seven batch averages. Delta is heap minus sorted in ns. Ratio is sorted time divided by heap time, above one favoring the heap. This comparison uses the sorted queue as the new workload baseline. Arc's legacy GPIO tick harness has different semantics.

| Rooms | Samples each | Delay s | Sorted | Heap | Delta | Ratio |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1440 | 20 | 18.52 [6.12, 27.78] | 17.33 [13.01, 22.95] | −1.19 | 1.07× |
| 100 | 1440 | 20 | 451.65 [285.01, 589.85] | 72.99 [54.73, 102.30] | −378.66 | 6.19× |
| 1000 | 60 | 20 | 1874.58 [1593.80, 2007.84] | 100.42 [83.11, 122.48] | −1774.16 | 18.67× |
| 1 | 1440 | 300 | 6.09 [4.70, 10.88] | 10.83 [10.01, 13.33] | +4.74 | 0.56× |
| 100 | 1440 | 300 | 479.19 [431.73, 614.01] | 84.39 [71.63, 91.22] | −394.80 | 5.68× |
| 1000 | 60 | 300 | 6426.66 [5423.13, 9450.42] | 95.32 [73.00, 120.97] | −6331.34 | 67.42× |
| 10000 | 12 | 20 | — | 121.26 [107.90, 134.63] | — | — |
| 100000 | 4 | 20 | — | 220.41 [151.12, 273.42] | — | — |
| 1000000 | 1 | 20 | — | 398.30 [270.87, 455.63] | — | — |
| 1 extended | 1440 | 20 | 8.77 [7.69, 10.68] | 11.59 [10.40, 12.45] | +2.82 | 0.76× |
| 1 extended | 1440 | 300 | 7.65 [6.59, 9.91] | 16.63 [15.18, 20.73] | +8.98 | 0.46× |

One-room results favor the array in three of four comparisons. There is no stable speedup estimate for the default delay. Heap advantages increase with shared queue depth in the measured range. Long shifts made sorted runs beyond 1,000 rooms impractical for the comparison budget and those cases were excluded in advance. Higher room counts use shorter bursts, so these data do not establish full-day scaling.

Each queue reserved eight 16-byte entries per room plus one 4-byte count. With the longest delay, five deliveries can be in flight, alongside one future sample and two fault edges. A delivery tied with the next sample at this limit was inserted earlier and runs first. Peak process RSS for the scale sweep measured 252,296 KiB via Linux `getrusage(RUSAGE_CHILDREN)` from a parent running only the benchmark. This includes the oracle and expected trace. At one million rooms the heap itself occupied 128,000,004 bytes for a four-million-event burst. No room state is allocated in this test.
