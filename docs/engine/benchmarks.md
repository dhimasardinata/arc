# Benchmarks

```sh
tools/engine.sh bench --quick --gate reference     # compare with the stored run
tools/engine.sh bench --repeats 3 --save NAME      # record your machine (100 s)
```

Raw samples: `engine/bench/baselines/reference.json`. Medians of three runs,
each in a fresh process; the file has minimum and maximum.

**Machine.** Shared cloud VM, 4 virtual cores, Xeon 2.3 GHz, 15 GB, Linux,
g++ 13.3 `-O2`. Virtual machines are noisy: read differences below 10 % as none.

## There is no "before"

Arc had no virtual time, event queue or plant model, so there is no older figure
to be faster than. The comparisons below are between methods *inside* the
engine, where both give the same answer.

| Workload | Plain method | Used method | Change | Same result? | Price |
| --- | ---: | ---: | --- | --- | --- |
| 1,000 uncoupled tanks, one disturbed per event | 191.6 µs/event | 0.338 µs/event | 191.3 µs less, 567× | within 1e-9 | a partition at compile time |
| 100 tanks, as above | 19.1 µs/event | 0.319 µs/event | 18.8 µs less, 60× | within 1e-9 | as above |
| 1 tank | 0.312 µs/event | 0.309 µs/event | none | yes | as above |
| 1,000 equal timers as one cohort | 99.9 ns/event | 17.1 ns/event | 82.8 ns less, 5.8× | bit for bit | – |
| PCBA test, closed form for RK45 | 13.7 s | 5.9 ms | 13.7 s less, 2,300× | within 3e-6 | only linear, uncoupled states |

How to read them:

- "Plain" for tanks is advancing every state at every event. It grows with
  system size by construction, so the ratio does too. If all states are coupled
  the gain is **zero**.
- PCBA is the best case for the closed form: RC settling times of microseconds
  in a run of minutes, which an explicit solver must step through. The RK45
  figure is one sample. In the other four scenarios the gain is small.
- No comparison with other simulators was made.

## Scaling

Time per event in nanoseconds. One event is one handler run on one entity.

| Entities | Independent timers | Cohort | Tanks (physics) | Rooms (crossings) |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 47 | 47 | 309 | 15,400 |
| 100 | 56 | 17.7 | 319 | 14,400 |
| 1,000 | 70 | 17.1 | 338 | 14,700 |
| 10,000 | 97 | 17.2 | 368 | 16,100 |
| 100,000 | 166 | 17.1 | 535 | 13,100 |
| 1,000,000 | 658 | 17.9 | 1,577 | not run |

Above 10,000 entities the working set leaves the cache and cost rises. At a
million, independent timers cost 14 times as much per event as one does.

| At a million | Timers | Cohort | Tanks |
| --- | ---: | ---: | ---: |
| Peak memory | 126 MB | 34 MB | 212 MB |
| Snapshot | 31 ms | 3.3 ms | 51 ms |
| Restore | 38 ms | 3.4 ms | 59 ms |
| Compile and start | 72 ms | 18 ms | 133 ms |

A running world allocates nothing per event once its arrays have grown.

## Latency of one event

Nanoseconds, including 20 ns for reading the clock.

| | p50 | p95 | p99 | p99.9 |
| --- | ---: | ---: | ---: | ---: |
| 1,000 timers | 127 | 158 | 209 | 397 |
| 1,000 rooms | 369 | 1,556 | 2,267 | 3,507 |

This is wall time on a desktop system, not a real-time guarantee.

## Scenarios and sweeps

| Scenario | Simulated | Time |
| --- | ---: | ---: |
| Greenhouse | 3 days | 65 ms |
| IoT network | 6 h | 12 ms |
| Motor | 3 s | 18 ms |
| PCBA test | 2,010 s | 5.9 ms |
| Rack | 4 h | 174 ms |

A sweep of 32 greenhouse runs takes 1.91 s on one worker, 1.20 s on two and
0.68 s on four: 2.8 times on four cores. **This is a miss**; independent runs
should come close to 4. The cause has not been established.

## Tried and not kept

- Radix and calendar queues: see [Decisions](./decisions), no. 4.
- Bisecting crossings to 1 ns at once: replaced, no. 5.
- Recording in the browser at every event: too much data; it samples instead.

## Gate

`--gate` fails when a median is worse than the stored one by more than
half (`--slack 1.5`), or when a count such as evaluations or bytes grows. Times from
another CPU are not compared. The
proposed CI workflow has no timing gate, because shared runners vary more than
that.
