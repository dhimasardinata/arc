# Benchmarks

```sh
tools/engine.sh bench --quick --gate reference     # compare with the stored run
tools/engine.sh bench --repeats 5 --save NAME      # record your machine (4 min)
```

Raw samples: `engine/bench/baselines/reference.json`. Medians of five runs, each in
a fresh process, going round all cases in turn; the file has every sample.

**Machine.** Shared cloud VM, 4 virtual cores, Xeon 2.1 GHz with 2 MB L2 each, Linux,
g++ 13.3 `-O2`. The VM has spells in which everything runs 1.5 times slower, so the
slowest sample is often 1.5 times the median. Read differences below 10 % as none.

## Lanes: before and after

One world split into [lanes](./architecture#main-ideas), against the engine before
them (commit `c8d6eba`). Old, new and four threads took turns on one machine, seven
samples each, in `lanes-before-after.json`. Nanoseconds per event, median and range:

| Workload | One queue | Lanes, 1 thread | Lanes, 4 threads | Gain |
| --- | ---: | ---: | ---: | --- |
| 1,000,000 timers | 565 (504–605) | 125 (123–130) | 33 (29–39) | 4.5×, 17× |
| 100,000 timers | 181 (178–246) | 80 (79–128) | 24 (20–26) | 2.3×, 7.4× |
| 10,000 timers | 119 (115–123) | 64 (62–66) | 18 (17–25) | 1.9×, 6.6× |
| 1,000 timers | 83 (82–94) | 64 (63–104) | 22 (19–30) | 1.3×, 3.7× |
| 1,000,000 tanks | 1,447 (1,248–2,382) | 572 (555–819) | 147 (132–165) | 2.5×, 9.8× |
| 100,000 tanks | 635 (624–695) | 462 (442–700) | 120 (107–145) | 1.4×, 5.3× |
| 10,000 rooms | 20,840 (19,620–37,470) | 17,590 (16,260–22,490) | 4,420 (4,330–5,850) | 1.2×, 4.7× |
| 1,000,000 in a cohort | 24.5 (23–32) | 23.8 (22–39) | 6.5 (5.9–8.0) | none, 3.8× |
| 1,000 in a cohort | 22 (21–34) | 29 (23–36) | 9.4 (8.4–12) | see below, 2.3× |
| one timer, one tank, the five scenarios | | as before | too few elements | **none** |

The results are bit for bit the same, including the trace and every note.

Two medians in the raw file look worse than they are. The IoT scenario shows 24 ms
against 14.6; forty more alternating samples gave 14.7 for both. The small cohort was
sampled again as well: 22.9 against 21.4 ns, 7 % slower (15 samples).

What it costs, or does not help:

- **Coupled worlds gain nothing.** If every element writes one shared variable,
  10,000 timers take 1.64 s against 1.75 s before, on one thread whatever you ask for.
- **A main loop much faster than the elements** paid for the lanes when this was
  measured (22 % slower). That is solved, see the next section.
- **Memory.** 58 bytes per timer instead of 54 at a million. Peak memory of a
  million-strong cohort rises from 34 to 50 MB, as elements are listed by lane.
- **Small worlds** have a few hundred bytes more per lane: 97 against 53 bytes per
  element at a thousand timers.

## Messages between lanes: before and after

Elements that send to each other used to share one lane. Commit `5756dad` against
`9fc36c0`, taking turns, seven samples each, in `messages-before-after.json`.
Nanoseconds per event, median and range. Ring: to the next node. Mesh: to distant
nodes. Hub: every tenth reading goes to the top level. Latency 20 ms at 9.6 kbps.

| Workload | Before | Now, 1 thread | Now, 4 threads | Gain on 4 |
| --- | ---: | ---: | ---: | --- |
| Ring, 1,000,000 | 759 (720–908) | 629 (605–888) | 133 (116–174) | 5.7× |
| Ring, 100,000 | 329 (300–419) | 292 (276–308) | 69 (59–80) | 4.8× |
| Ring, 10,000 | 173 (169–291) | 175 (172–271) | 84 (77–87) | 2.0× |
| Mesh, 1,000,000 | 788 (760–1,117) | 717 (642–761) | 162 (142–187) | 4.9× |
| Mesh, 100,000 | 323 (309–554) | 324 (310–387) | 126 (119–131) | 2.6× |
| Mesh, 10,000 | 187 (181–295) | 204 (192–214) | 124 (111–134) | 1.5× |
| Hub, 1,000,000 | 827 (784–1,048) | 710 (679–1,122) | 133 (126–181) | 6.2× |
| Hub, 100,000 | 319 (276–468) | 407 (248–631) | 82 (75–100) | 3.9× |
| Hub, 10,000 | 159 (155–259) | 155 (148–262) | 168 (163–258) | **none** |
| 1,000 of any | 122–144 | 128–152 | 128–149 | **none** |
| 10,000 timers beside a 1 ms loop | 234 ms | 106 ms | not run | 2.2× on one |
| The five scenarios, worlds without messages | | as before | as before | **none** |

Gains above four come from better use of the cache, as above. The delay decides. With
100,000 nodes, four threads give 3.9× at 100 ms, 1.8× at 10 ms, 1.4× at 3 ms
and nothing at 1 ms or less, where the engine keeps one queue.

What it costs: up to about 15 % on one thread a little above that limit (3 ms: 344
against 302 ns), 9 % for the mesh of 10,000. These are close to the noise of the
machine. A radio channel shared by all nodes, as in the IoT scenario, still takes one
core.

## Against plain methods

Before the engine, Arc had no virtual time, event queue or plant model, so there is
nothing older to compare with. The comparisons below are between methods *inside* the
engine, where both give the same answer.

| Workload | Plain method | Used method | Change | Same result? | Price |
| --- | ---: | ---: | --- | --- | --- |
| 1,000 uncoupled tanks, one disturbed per event | 286 µs/event | 0.408 µs/event | 285 µs less, 700× | within 1e-9 | a partition at compile time |
| 100 tanks, as above | 28.8 µs/event | 0.400 µs/event | 28.4 µs less, 72× | within 1e-9 | as above |
| 1 tank | 0.404 µs/event | 0.405 µs/event | none | yes | as above |
| 1,000 equal timers as one cohort | 79 ns/event | 23 ns/event | 56 ns less, 3.4× | bit for bit | – |
| PCBA test, closed form for RK45 | 16.3 s | 9.5 ms | 16.3 s less, 1,700× | within 3e-6 | only linear, uncoupled states |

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

| Entities | Timers | Cohort | Tanks (physics) | Plant (coupled) | Rooms (crossings) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 63 | 97 | 405 | 170 | 29,300 |
| 100 | 69 | 23 | 400 | 225 | 17,300 |
| 1,000 | 77 | 23 | 408 | 180 | 17,400 |
| 10,000 | 65 | 23 | 615 | 201 | 21,500 |
| 100,000 | 80 | 23 | 463 | 230 | 15,400 |
| 1,000,000 | 128 | 24 | 564 | 352 | not run |

The bumps (97, 225, 615, 29,300) are slow spells of the VM: the fastest samples there are
61, 177, 412 and 18,500. In "plant", all machines report to a supervisor every ten
seconds, which sets their pace. At a million, one event costs about twice what it
costs in a small world; with one queue it was nine to ten times.

More threads for one world:

| | 1 | 2 | 4 | Speed-up on 4 |
| --- | ---: | ---: | ---: | ---: |
| 1,000,000 timers | 128 | 62 | 36 | 3.6 |
| 1,000,000 in a cohort | 23.6 | 13.1 | 6.6 | 3.6 |
| 1,000,000 tanks | 564 | 296 | 142 | 4.0 |
| 100,000 in a plant | 230 | 102 | 58 | 4.0 |
| 10,000 rooms | 21,500 | 8,550 | 5,460 | 3.9 |

Four cores is all this machine has; more have not been tried.

| At a million | Timers | Cohort | Tanks |
| --- | ---: | ---: | ---: |
| Peak memory | 124 MB | 50 MB | 224 MB |
| Snapshot | 18 ms | 3.7 ms | 36 ms |
| Restore | 28 ms | 4.7 ms | 51 ms |
| Compile and start | 92 ms | 48 ms | 237 ms |

Compiling, starting and snapshots still use one core. A running world allocates nothing
per event once its arrays have grown.

## Latency of one event

Nanoseconds, including 24 ns for reading the clock. Asking for one event at a time has to
merge the lanes, which costs more than running freely.

| | p50 | p95 | p99 | p99.9 |
| --- | ---: | ---: | ---: | ---: |
| 10,000 timers | 177 | 233 | 288 | 438 |
| 1,000 rooms | 492 | 1,950 | 2,822 | 6,249 |

This is wall time on a desktop system, not a real-time guarantee.

## Scenarios and sweeps

| Scenario | Simulated | Time |
| --- | ---: | ---: |
| Greenhouse | 3 days | 120 ms (79 at best) |
| IoT network | 6 h | 16 ms |
| Motor | 3 s | 23 ms |
| PCBA test | 2,010 s | 9.5 ms (6.4 at best) |
| Rack | 4 h | 225 ms |

A sweep of 32 greenhouse runs takes 3.40 s on one worker, 1.36 s on two and 0.80 s on
four. The ratio of 4.3 on four cores is helped by noise in the first figure; nearer the
truth is "close to four". An earlier VM reached only 3.0, and there four copies of a plain
counting loop slowed each other down as well. Here they do not.

## Tried and not kept

- Radix and calendar queues: see [Decisions](./decisions), no. 4 and 10.
- 1,024 lanes instead of 256: 12 % faster at a million timers, but every main event
  would look at four times as many lanes.
- Merging lanes event by event whenever fewer events than lanes are due: slower from
  about 60 events per window, so it is used below 16.
- Bisecting crossings to 1 ns at once: replaced, no. 5.
- Recording in the browser at every event: too much data; it samples instead.

## Gate

`--gate` fails when a median is worse than the stored one by more than
half (`--slack 1.5`), or when a count such as evaluations or bytes grows. Times from
another CPU are not compared. The
CI workflow has no timing gate, because shared runners vary more than
that.
