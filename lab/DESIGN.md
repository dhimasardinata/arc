# Execution and trust boundaries

## Decision 2 · separate the experiment from board policies

| Approach | Determinism and isolation | Work for idle gaps | Portability and maintenance |
|---|---|---|---|
| Extend the existing static tick harness | Shared pin and trace state per type, reset discipline required | Poll every tick | Small GPIO tests work today, SDK result dependency and no pending-event checkpoint |
| One process or actor per device | Ordering and state capture require a protocol | Can block until a wakeup | Concurrency and transport overhead, two execution models in a browser |
| One value-owned, hybrid event timeline per experiment | Total key, no shared mutable model state, snapshot by copy | Jump directly between events | Same small freestanding C++ core on both backends, fixed capacities, no within-world parallelism |

Select the third. One-minute observation and control boundaries are mandatory
events. Between them only actual commands and fault edges require dispatch.
[Decision 1](bench/queues.md) compares alternatives on identical inputs.
A separate Rust service, database, UI framework or external math library has
no current responsibility that justifies another toolchain. Native and browser
adapters handle text and rendering. Neither advances its own physics.

```text
  .arc file ──► checked Scenario ──► Greenhouse (one value per experiment)
                                       │
                          ┌────────────┴─────────────┐
                          ▼                          ▼
                  Timeline<Action,8>           Air, Probe, Relay
                    Sorted or Heap            held-input equations
                          └──────────┬───────────────┘
                                     ▼
                             Frame + Record
                     ┌───────────────┴──────────────┐
                     ▼                              ▼
              native CLI, CSV                Wasm worker, history
              host GPIO test                  hourly checkpoints
                                                    ▼
                                      Canvas, trace, comparison, export
```

The optional GPIO consumer is the only dependency on legacy firmware headers.
It serializes use of the static pins. It does not emulate ESP32 instructions.
For backward migration and known hazards see [the audit](AUDIT.md).

## Time, state and replay

- `Timeline<T,N,Queue>` accepts absolute unsigned 32-bit ticks. Callers choose
  the unit, check additions before scheduling and use flat nonthrowing value
  payloads. The lab uses seconds. Events sort by tick then unique increasing
  admission ID. A nonzero parent must match the last dispatch. A failed push
  spends no ID. A finite total admission budget bounds same-tick loops.
  `due(t)` tests readiness. `step(out)` advances directly to the next event
  or returns empty with no change. The low-level queues require nonempty
  top/pop and trap on misuse. The timeline checks before access.
- Schedule failure then recovery before sample zero. At each dispatch, advance
  physics and energy over the preceding interval using the old output, then
  apply the event. Samples update daily forcing, read the noisy probe, decide
  demand and enqueue its delivery before enqueuing the next sample. A zero
  delay therefore takes effect at the sample tick. Previously issued deliveries
  tied with a new sample run first. At a fault boundary the prequeued fault
  wins the tie. Failure forces output low on the half-open outage interval.
  Commands still update stored demand. Recovery exposes the latest demand.
- A frame is the state after **all** events through its minute. Include the final
  boundary, ignore later deliveries. Pause by withholding the next call.
  A branch copies the entire experiment, never shared references. Wasm stores
  pre-minute snapshots at multiples of 60 minutes. Seek restores the latest one
  and computes 1–60 frames, checking each against history. UI speed changes
  only which minutes are displayed. The current UI computes the entire bounded
  experiment before playback. Closing the tab drops checkpoints and comparisons.
- Same build, inputs and default floating environment yield deterministic output
  fields. No comparison of raw C++ object bytes (padding, ABI and endianness).
  Use 32-bit unsigned values and IEEE binary64, round-to-nearest, no fast math,
  no FP contraction. Validate public integer fields across builds. Exact integer
  equality was tested on the specified GCC and Wasm backends for nine inputs.
  A near-threshold floating difference on another platform can change a branch.
  No general cross-architecture bitwise guarantee or formal proof.

## Synthetic physics and fidelity

For hour h modulo 24, sunlight S = max(0, 1 − ((h − 12)/6)²). Outdoor air
O = peak_c − 12 + 12 u²(3 − 2u) °C where u = | |h − 14| − 12 | / 12.
Weather is evaluated every minute and held. Let F be actual fan output (0 or 1)
and r = 1 + 5F. The well-mixed room follows two independent first-order lags,
time in seconds.

```text
dT/dt = r (O + 14 S / r − T) / 3600
dH/dt = r (78 − 14 S − 14 F − H) / 5400
dE/dt = F fan_w
```

T is air °C, H relative humidity percentage points, E joules.
For constant forcing with equilibrium B and x = r Δt / time_constant,
the exact update is B + (old − B) exp(−x). Use the [2/2] Padé rational
approximation to exp(−x) in difference form. The fraction moving toward B
is 12x / (12 + 6x + x²). Segments are at most 60 seconds, x ≤ 0.1.
This keeps the step a convex combination. Do not use this helper with a
multi-hour interval. Smooth fixed forcing yields fourth-order global convergence.
Weather holding, quantization and controller switching limit system accuracy.
Energy uses exact integer watt-seconds. The model lacks moisture mass balance,
latent heat, crop growth, measured fan curves and calibration. It is unsuitable
for safety limits or predicting a real installation.

The probe uses state = (1664525 state + 1013904223) mod 2³². Map its high 24
bits uniformly on a grid in [0,1) to [−noise_mc,noise_mc) m°C. Zero noise
still advances the state. This generator is for reproducible perturbations.
Demand turns on at measured T ≥ target, off at T ≤ target − 1 °C, else holds.
GPIO and faults are functional. The relay and fixed command delay are
behavioral and timing-aware in virtual seconds. There is no contention,
packet loss, processor, power-supply or instruction model here.

## Reliability and security assessment

Trusted inputs include the build, static origin, CLI process, local filenames
and compiled observers. Treat scenario contents as untrusted data. No expression
evaluation, native plug-ins or scenario-controlled URLs. The checked parser
rejects extra fields, sign characters, overflow and invalid ranges. The Wasm
module has no host imports. The worker loads packaged code and receives
bounded scenario text. Static site policy restricts scripts to its own origin
and allows Wasm compilation. The packaged development server is for local use.
Do not expose the build tree, secrets or a native execution endpoint to tenants.

| Limit | Enforcement |
|---|---|
| 512 bytes per input | CLI reads at most 513 to detect excess. File import checks size, engine checks encoded length. |
| 168 h, 10,081 frames | One new sample per minute through the horizon |
| 20,164 event admissions | At most one command per sample plus two outage edges |
| 8 live events | At most five delayed commands, one sample and two fault edges. At 300 s the tied delivery precedes the sample. |
| 604,800,000 J | 1,000 W for 604,800 seconds, fits unsigned 32-bit |
| Stored observation bytes | 40 per frame, 20 per event, at most 806,520 total per history. Worker also reserves 169 snapshots. |
| Local storage | One scenario plus theme, 50 in-memory edits, one pinned run, no uploaded histories |
| Cancellation | Worker watchdog requests termination after 10 real seconds and attempts one restore. Native callers stop between frames. CLI uses ordinary OS interruption. |

No recursion or data-dependent unbounded simulation loop. A single trace CSV
has at most 20,164 rows. Batch outputs only one summary per run. Browser exports
allocate additional strings and blobs. OS I/O may block, including a named pipe.
The worker deadline is best effort, subject to browser timer throttling.
No hard host CPU, RSS, filesystem quota, multitenant isolation, authentication,
distributed service or security certification. Run only local trusted binaries.
For future remote work require per-job isolation, resource caps at the OS boundary,
immutable versioned executors, no network or credentials, bounded output and
explicit cancellation. Never load user-submitted code into a privileged host.

## Evidence

- Core tests cover failed admissions, simultaneous events, resource bounds,
  branch independence, observer failure, concurrent independent experiments,
  seeded queue differential testing, 30,000 deterministic parser mutations
  and restoration. Separate queue tests compare against a standard priority queue.
- Science tests check 20,167 frames across seven 48-hour, noise-free scenarios
  against long-double exponentials and direct command indexing. Absolute tolerance
  0.00051 °C or RH points includes rounding. They check fourth-order convergence
  under fixed forcing, bounded noise, hysteresis and integrated energy under faults.
- Backend tests check rejects, native CSV and all reverse seeks for 64,809
  frames (three 24-hour and six seven-day runs). Browser interaction tests
  cover controls, persistence, import, export and multiple viewport widths.
- Tests establish evidence for these inputs. Structural TLA+ checks in Arc's
  original suite do not model this new kernel.
