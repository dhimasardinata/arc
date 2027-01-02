# Architecture

```text
 scenario text ── syntax.hpp ── compile.hpp ──► Program   immutable, shareable
                   parser       units, slots,      │
                                islands, bytecode  ▼
                                                 World     all mutable state
                                                 world.hpp in flat arrays
                                                   │
              ┌────────────┬───────────────┬───────┴──────┬──────────────┐
            cli.cpp    lab/world.hpp    abi.cpp        abi.cpp + wasm_rt.cpp
            arc-sim    C++ and board    Python         Web Worker ─ browser lab
```

Everything above the bottom row is freestanding C++23: no standard library, no
allocator beyond two hooks (`take`, `give`), no clock, no file, no thread. That
is what lets one source run natively and as 77 kB of compressed WebAssembly.

## Main ideas

**Program and World.** Compiling yields a `Program` that never changes, so a
sweep can share one across threads. A `World` holds only numbers in flat arrays,
so a snapshot is a copy.

**Flat bytecode.** Formulas become register code. A `let` is expanded where it is
used or computed once per routine; there is no object graph to walk.

**Islands.** Union-find over "state A's rate reads state B" splits continuous
states into independent groups. An event touches only the groups it reads or
disturbs.

**Cohorts.** When all elements of an array have the same timer, they share one
queue entry and run as a loop.

**Lanes.** When the elements of an array do not affect each other, the world is
split into lanes, each with its own small queue. Between two events of
the main lane, each side lane runs its whole stretch of time at once. That keeps
its numbers in the processor's cache, and lets lanes run on several cores. What
lanes may do is settled at compile time in `lanes.hpp`; anything that touches two
groups, or that the top level watches, stays in the main lane. Threads come from
the host (`engine/src/crew.hpp`); the engine itself has none. A world has up to 256
side lanes, and above half a million elements one for about every 2,000, so that what
a lane touches in a row fits into a core's cache.

**Starting and snapshots.** Initial values, first events, saving, restoring and their
checksum are shared between threads as well. If anything fails at the start, one
thread does it again in order, so the error is always the same.

**Messages between lanes.** Elements may send to each other, and to the top level,
over links of their own. A message sent now arrives no sooner than the shortest
delay of its link (latency plus airtime), so all lanes run that far, exchange what
they sent, and go on. If too little happens within a delay, one queue is faster and
the engine uses that. The main lane works the same way: an event that neither reads
what elements change nor changes what they read does not hold them up.

**Oracles.** Each of these shortcuts can be switched off (`Oracle` in
`world.hpp`). Tests require the slow path to give the same digest.

## Where things go

| To add | Edit |
| --- | --- |
| a unit | the table in `unit.hpp` |
| a function | `Op` and `apply` in `program.hpp`, the table in `compile.hpp` |
| a statement | `statement()` in `syntax.hpp`, `body()` in `compile.hpp` |
| a snapshot field | `fixed()` in `world.hpp` and its count |
| an instruction that reads or writes state | `exec()`, and `Splitter` in `lanes.hpp` |
| a library part | `lab/library.js`; the browser test runs each |
| a scenario | `scenarios/`, `engine/tests/golden.txt`, `tools/engine-lab.py` |

## Relation to the firmware library

The engine does not include `components/arc`, and firmware does not include the
engine. They meet in tests: the virtual board can run Arc's pure headers (PID,
filters, codecs). The older `arc::sim` pin traces and host stubs are unchanged
and remain the way to check firmware headers at compile time.

## Optional cloud use

Nothing here needs a server. A batch service would be `arc-sim sweep` or
`replay` in a container with `--max-work` set and no network. No such service
exists in this repository and nothing has been deployed.
