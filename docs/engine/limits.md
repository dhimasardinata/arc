# Limits and roadmap

## Does not do

- **RS-485, Modbus, storage and power rails** have no board model. Modbus framing
  exists in the firmware headers and could be connected.
- **ESP-IDF emulation.** Drivers do not run against the virtual board.
- **Partial differential equations, constraints, stiff implicit solvers.** A stiff
  coupled system runs slowly, or stops and asks for a shorter `step`.
- **Events inside a look-ahead** shorter than `step` can be missed by `when`.
- **Packets on a shared medium.** Each link is its own channel: no collisions, no
  routing. The IoT scenario builds forwarding from handlers.
- **Parallel execution of a coupled world.** Array elements that do not affect each
  other run in parallel. A handler that writes a shared variable, or a `when` at the
  top level over the whole array, ties them together, and the world runs on one core.
- **Two-way canvas for handlers.** They show as a mark; edit them as text.
- **Wires can pass behind boxes** on the canvas. Move a box to see them.
- **Browsers other than Chromium, and ARM,** have not been tested.

## Capability matrix

State of the repository. "Verified" means by an automated test that ran.

| Capability | State |
| --- | --- |
| Firmware headers: compile contracts, host logic | verified on host stubs |
| Firmware build for ESP32-S3 | verified by the `build` workflow |
| Firmware running on an ESP32-S3 | hardware-dependent; not run here |
| Firmware headers on ESP32-S31 | experimental, blocked by its own readiness check |
| `arc::sim` pin traces and FIFOs | verified; superseded for system simulation, kept |
| Existing TLA+ models | checked for structure only; no model checker here |
| Virtual time, ordering, snapshots, replay | verified |
| Continuous, discrete and hybrid models with units | verified |
| Independent elements of one world on several cores | verified; see [Benchmarks](./benchmarks) |
| Sweeps, Monte Carlo runs | verified; close to 4 times faster on 4 virtual cores |
| Fault injection, causes of events | verified |
| Links with loss, delay, queue, retry | verified |
| GPIO, ADC, DAC, PWM, I²C, SPI, UART, CAN, tasks | verified against their own rules, not against silicon |
| RS-485, Modbus, storage, power on the board | missing |
| Command line, C++, Python, browser | verified |
| Hosted service | missing; not needed for any of the above |

## Roadmap

In order of value for effort.

1. Measure lanes and sweeps on a machine with more than four cores.
2. An implicit solver for stiff coupled islands, with convergence tests.
3. Modbus RTU over an RS-485 model, reusing the firmware codec.
4. Run the digests on ARM and the page in Firefox and WebKit in CI.
5. A model-checked specification of event ordering and link behaviour.
6. Collisions and carrier sense for shared radio channels.
7. Lanes for worlds that share one radio channel, or whose link delay changes
   during the run. Both use one core today.
8. Calibration: one scenario fitted to measurements of a real device.

## Migration

Nothing has to move. Firmware projects build as before; the engine lives in
`engine/`, `lab/`, `scenarios/` and `docs/engine/`, and removing those removes
it. To adopt it for an existing design: keep control logic in functions of plain
values, write the plant as a scenario, and join them on the virtual board as
`motor_board.cpp` does.

## Troubleshooting

| You see | Do |
| --- | --- |
| `wasm-ld` or `clang` missing | Install `clang lld`. Only the browser lab needs them |
| `value mixes …` | Two units that cannot be added. Divide a number by its unit to make it plain: `time / 1 s` |
| `273.15` in an error | `degC` is absolute. Write differences in `K` |
| `keep triggering each other` | Two handlers set each other off. Add a period or a gap between thresholds |
| `stopped being finite` | A division by zero or a runaway rate; the message names the line |
| A short pulse is missed | Lower `step` in the `solver` line |
| `replay` reports another digest | It was recorded with another engine version |
| The page says the engine is missing | Build again with `tools/engine.sh lab` |
