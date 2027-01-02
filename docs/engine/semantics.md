# Semantics and guarantees

## Time

Time is a 64-bit count of nanoseconds. Within one instant, events also have a
*delta*: consequences of an event happen at the same time, one delta later.
At most 1,000 deltas may pass in an instant; more is reported as a loop.

Events are ordered by `(time, delta, unit, element, sequence)`. `unit` is the
declaration order in the source, so two things at the same instant run in the
order they are written. The order never depends on when an event was scheduled,
on memory addresses or on threads.

Parts of a world that cannot affect each other may be computed ahead of one
another. No result, digest or note shows it, with one exception: after a run has
*failed*, the other parts may stand up to one main event past the failure.

## Continuous states

States that influence each other form an *island*. Islands that do not are
solved separately, each with its own steps, and only when something reads or
disturbs them.

| Solver | Method | Used |
| --- | --- | --- |
| closed form | `x' = a x + b` with constant a, b between events | `auto`, state alone in its island |
| `rk45` | Dormand–Prince 5(4), adaptive, error per step ≤ `tol` of the value | `auto` otherwise |
| `rk4` | classical, fixed `step` | on request |

A rate that jumps (`x > 1 ? a : b`) is stepped across at a resolution of
1e-9 × `step`; that step does not meet `tol`, its error is bounded by the jump
times that resolution. A pulse in a rate that is shorter than a step can be skipped
entirely: `time > 1801 s and time < 1803 s` may never be looked at. Switch a `var`
with `at` instead, which the solver cannot miss.

`tol` is relative to the value itself. Only what is a million times smaller than
the largest the value has been in this run is solved less carefully.

**Crossings.** `when` on a continuous value looks ahead by at most `step` and
bisects to `tol × step`. A condition that turns true and false again *within*
one look-ahead is missed. Choose `step` below the shortest pulse that matters.

A look-ahead that runs into trouble, such as a value that blows up, stops short
of it. The run fails only if nothing intervenes before that moment.

**Algebraic loops** are refused at compile time. Break one with a state.

## Determinism

| Same scenario, seed and engine version, and… | Result |
| --- | --- |
| run again; recorded or not; paused, inspected, rewound | bit for bit equal |
| g++ or clang, AVX2/FMA machine flags, WebAssembly | bit for bit equal |
| linear-search queue, one event per element, or one lane | bit for bit equal |
| any number of threads | bit for bit equal |
| another solver, tolerance or `step` | equal within the numerical error |
| another engine version | may differ; `replay` says so |

This rests on IEEE 754 double arithmetic with `+ − × ÷ √` only, fused
multiply-add switched off, and the engine's own `exp`, `log`, `sin`, … instead
of the platform's. It is *tested* on x86-64 and wasm32. ARM is expected to
agree and is not tested.

The **digest** in every report covers all stored values, pending events, solver
state and random counters. Equal digests mean equal futures.

**Random numbers** are a pure function of (seed, name of the handler, element,
draw number). Adding a part does not change the draws of the others.

**Snapshots** hold the complete state. Restoring one and continuing is
indistinguishable from never having stopped. They are tied to the exact
scenario text and refuse anything else.

## What the numbers mean

The engine solves the equations it is given. Three things are *not* claimed:

- **Model truth.** The example scenarios use textbook formulas and made-up
  constants. None is calibrated against a real greenhouse, board or rack.
- **Silicon timing.** Handlers take no simulated time. On the virtual board a
  task takes the time passed to `busy()`, bus transfers take their nominal bit
  times. That shows what *would* happen at such timings; it does not predict
  them.
- **Radio truth.** A link has rate, delay, loss and a queue. There is no
  waveform, collision or capture model.
