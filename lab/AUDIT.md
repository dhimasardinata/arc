# Arc before the laboratory

Scope is revision `e831a93be828701a4d52880634391d73c38df8f5`. This inventory
records the starting point so a new simulation feature cannot be mistaken for
existing firmware behavior. Paths below are relative to the repository root.
Short header names refer to `components/arc/include/arc/`. Verification here is
limited to source and dependency inspection. A test reference identifies
executable coverage, without asserting the result of a particular build.
See the [lab guide](README.md) for the current workflow and its limitations.

## Capability matrix at the fork

| Subsystem | Classification | Evidence and boundary |
|---|---|---|
| Firmware target selection | Implemented and verified by inspection | Root CMake declares S3. `cmake/arc-idf.cmake` requires IDF and gates S31 on explicit opt-in and SDK support. P4 selection exists, but the root project requests S3. |
| Launch and static ownership | Hardware-dependent | `main/app_main.cpp` boots a Core 1 button-to-LED loop. `plane.hpp`, `task.hpp`, `borrow.hpp` and `stack.hpp` bind task storage, affinity and lifetime. Core 0 handles services under the policy in `docs/architecture.md`. |
| Handoff and memory | Simulatable | SPSC, MPSC, Fanin and SeqReg have host tests. DMA placement, cache maintenance and PSRAM contention require target evidence. |
| Board drivers | Hardware-dependent | GPIO, ADC, PWM, capture, CAN, UART, I2C, SPI, storage, camera, audio, display, USB and radio examples use SDK components. `tests/host/stubs` supplies selected API shapes. |
| Virtual board | Partially implemented | `sim.hpp` provides FIFO, static pin state and trace, SPI exchange and fixed ticks. `tests/host/logic.cpp` checks ordering, overflow, idle SPI data and FIFO wrap. No electrical, bus arbitration or cycle model. |
| Control, signal processing and estimation | Simulatable | `dsp.hpp`, `matrix.hpp`, `kalman.hpp` and `digital_twin.hpp` include fixed-size filters, PID, discrete state space and candidate forecasts. Host tests cover selected trajectories. Users supply coefficients and units. |
| Robotics, perception, ML and power | Implemented but insufficiently verified for simulation | `robotics.hpp`, `vision.hpp`, `ml.hpp` and `power_profiler.hpp` expose kernels and policies. Device calibration and model accuracy need independent experiments. |
| Protocols and telemetry | Partially implemented for simulation | `net_codecs.hpp`, `pack.hpp`, `tests/host/fuzz_codecs.cpp`, `tools/arc-gen.go` and `tools/bridge/main.go` cover framing, parsing and transport integration. No general synthetic network scheduler. |
| Faults and recovery | Partially implemented | `chaos.hpp` has seeded fault policies and a fixed every-third-packet drop. `hil.hpp` scans scripted actions. `intermittent.hpp` targets power loss on devices. None captures a complete simulation timeline. |
| Security, update and execution policies | Hardware-dependent in part | `crypto.hpp`, `secure_update.hpp` and `sandbox.hpp` aggregate firmware policies. `wasm_aot.hpp` translates selected integer operations through a policy. Its tests do not establish browser execution or tenant isolation. |
| CI, docs and release | Implemented, verification depends on toolchain | `.github/workflows/` separates builds, CodeQL and VitePress Pages. `tools/check-repo.sh` covers policy, formatting, negative compile tests and evidence. `tests/host/CMakeLists.txt` uses C++23, stubs and pthreads. Firmware uses GNU C++26. |
| Integrated experiment workflow | Missing | No shared native/browser scenario runner with isolated clocks, branching, replay, parameter comparison or a greenhouse model was found at this revision. |
| Redundant or obsolete APIs | None established | GPIO doubles and hardware GPIO have distinct fidelity. Host benchmarks and silicon benchmarks answer different questions. Retain both. |

## Migration and failure boundaries

1. Preserve the original firmware build, examples, `arc.hpp` and seven profile
   contracts in `components/arc/profiles.json`. The profiles' feature requirements
   in `cmake/arc-deps.cmake` are incremental. Even `sim.hpp` includes
   `result.hpp`, which pulls in `esp_err.h`. Keep the lab build independent
   of both IDF and test stubs. The stub cycle counter increments per read.
2. Commits `0c6391b`, `dad9b9c` and `60de98e` added host primitives, traces
   and SPI incrementally. Preserve their tests. `Harness::run` scans inputs
   on every tick, including gaps. Instances with identical pin or log template
   arguments share mutable static state. Reset clears the trace and declared
   inputs, leaving outputs to the caller. Concurrent use without serialization
   can race. Isolate clock, queue, devices and random state per run.
3. Check time arithmetic before admission. `TraceLog::step` wraps at 32 bits.
   In `HilScript::run_due`, a start at UINT32_MAX minus one and duration two
   produce a wrapped end of zero, skipping even the start tick. Its policy is
   applied on each active tick. When adapting a script, preserve repeated
   effects explicitly and test boundary semantics.
4. Publish owned observations. `Rcu::read` borrows a reusable slot that needs
   quiescence before reuse. `SeqReg` at `e831a93` copies atomically in words,
   requires serialized writers and assumes no full sequence wrap within a read.
   Its retrying read has no fixed retry budget. Neither handoff saves future
   events. Keep device handles, borrowed spans and host callbacks out of
   portable checkpoints.
5. Preserve numerical conventions when extracting portable logic.
   `StateSpace::step` emits output from the old state before updating it.
   `Pid::step` falls back to proportional output for nonpositive time steps.
   Integer products can exceed their type before clamping. `DigitalTwin::tick`
   advances the plant before encoder emission can fail. Define retry and
   validation semantics before reusing these interfaces.
6. Keep performance and validation evidence separate. `tests/host/bench.cpp`
   measures queues, memory, stream, DSP, codecs and usage mixes. It supplies
   no baseline for a complete event scheduler. Use matched input, ordering,
   outputs and reporting costs for comparisons. `tools/arc-prove.sh` checks
   structural markers for SPSC, consensus and roles unless a model checker is
   configured. These specs do not verify a simulator. See
   [benchmark policy](../docs/benchmarking.md) and [HIL](../docs/hil-test-jig.md).

For a side-by-side checkout run `git worktree add --detach ../arc-base e831a93`
from the repository root with an unused destination. The original host commands
are `./tools/host-tests.sh` and `./tools/host-bench.sh`. Use the firmware
instructions only for firmware builds. Migrate application decisions as
explicit state transitions, supply simulated inputs, compare against captured
or synthetic vectors, then reconnect board policies separately.

Arc retains [AGPL-3.0-only](../LICENSE), [COPYING](../COPYING) and the
[commercial policy](../COMMERCIAL-LICENSE.md). Preserve attribution and provide
corresponding source as required, including for modified network services.
Before distributing binaries or browser assets, review
[third-party notices](../THIRD_PARTY_NOTICES.md), the dependency manifest
and [release checks](../RELEASE.md). A local run supplies no certification,
board validation or release provenance.
