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
| 1,000 uncoupled tanks, one disturbed per event | 205.3 µs/event | 0.350 µs/event | 205.0 µs less, 587× | within 1e-9 | a partition at compile time |
| 100 tanks, as above | 20.5 µs/event | 0.327 µs/event | 20.1 µs less, 63× | within 1e-9 | as above |
| 1 tank | 0.327 µs/event | 0.328 µs/event | none | yes | as above |
| 1,000 equal timers as one cohort | 99.3 ns/event | 17.8 ns/event | 81.5 ns less, 5.6× | bit for bit | – |
| PCBA test, closed form for RK45 | 12.1 s | 5.7 ms | 12.1 s less, 2,100× | within 3e-6 | only linear, uncoupled states |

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
| 1 | 47.6 | 47.9 | 328 | 15,000 |
| 100 | 57.9 | 18.1 | 327 | 14,100 |
| 1,000 | 68.9 | 17.8 | 350 | 14,500 |
| 10,000 | 98.2 | 17.9 | 380 | 15,100 |
| 100,000 | 187 | 17.8 | 782 | 12,200 |
| 1,000,000 | 764 | 20.2 | 1,629 | not run |

Above 10,000 entities the working set leaves the cache and cost rises. At a
million, independent timers cost 16 times as much per event as one does.

| At a million | Timers | Cohort | Tanks |
| --- | ---: | ---: | ---: |
| Peak memory | 126 MB | 34 MB | 231 MB |
| Snapshot | 32 ms | 3.8 ms | 55 ms |
| Restore | 44 ms | 5.1 ms | 71 ms |
| Compile and start | 76 ms | 19 ms | 149 ms |

A running world allocates nothing per event once its arrays have grown.

## Latency of one event

Nanoseconds, including 20 ns for reading the clock.

| | p50 | p95 | p99 | p99.9 |
| --- | ---: | ---: | ---: | ---: |
| 1,000 timers | 128 | 172 | 219 | 391 |
| 1,000 rooms | 370 | 1,506 | 2,197 | 3,556 |

This is wall time on a desktop system, not a real-time guarantee.

## Scenarios and sweeps

| Scenario | Simulated | Time |
| --- | ---: | ---: |
| Greenhouse | 3 days | 60 ms |
| IoT network | 6 h | 12 ms |
| Motor | 3 s | 17 ms |
| PCBA test | 2,010 s | 5.7 ms |
| Rack | 4 h | 169 ms |

A sweep of 32 greenhouse runs takes 1.92 s on one worker, 1.45 s on two and
0.65 s on four: 3.0 times on four cores, not the 4 one would hope for.

The machine seems to set that limit, not the engine. Splitting the same work over
four separate processes, which share nothing, was no faster (673 to 725 ms, against
635 to 733 ms with threads, three trials each). A plain counting loop also slows down
when four copies run at once: from about 0.28 s to between 0.40 and 0.55 s. Whether
the engine scales further on four physical cores has not been measured.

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
