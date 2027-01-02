# Interfaces

All of them load the same scenario text and share one engine.

## Command line

```sh
arc-sim run greenhouse.arc --set "target=28 degC" --seed 9 --csv trace.csv
arc-sim run greenhouse.arc --poke "6 h:fan.jammed=1" --manifest failed.arcrun
arc-sim replay failed.arcrun
arc-sim sweep greenhouse.arc --vary "target=20 degC..30 degC/11" --seeds 20 > sweep.csv
arc-sim verify greenhouse.arc
```

Exit status: 0 when every expectation held, 1 when one was missed or the run
failed, 2 for wrong usage. `--json` prints the report; `value` is SI, `shown` is
in `unit`. Values given on the command line need the right unit.

An `.arcrun` file holds the scenario, seed, exact changes and the digest: all
that is needed to get the same run elsewhere. The browser opens them too.

## Browser

`tools/engine.sh lab` builds `build/engine/arc-lab.html`. The text is the single
source of truth: canvas edits, sliders and dropped parts rewrite it, with undo.

| Area | What it does |
| --- | --- |
| System | Parts and the formulas between them; drag to arrange, drag from an output to an input to connect |
| Code | The scenario, compiled as you type |
| Scope | Signals by unit, on-off signals as logic lanes; wheel zooms, click sets cursor A, Shift-click B, double-click rewinds there |
| Table, Events, Network | Recorded values, event log with causes, link statistics |
| Runs, Sweep, Profile | Compare runs, vary a parameter on several workers, engine timings |

`Ctrl+K` finds every command, part, signal and fault. Before a run, a changed
parameter edits the scenario. During a run it becomes an event of that run.
Handlers are not drawn on the canvas; they are only in the code.

Projects live in the browser's local storage. Export what you want to keep.

## C++

Header-only apart from `engine/src/host_rt.cpp`. Compile with
`-std=gnu++23 -ffp-contract=off -Iengine/include`.

```cpp
#include "arc/lab/world.hpp"
using namespace arc::lab::literals;

arc::lab::World world{"Room"};
auto fan = world.var("fan", 0);
const auto room = world.state("room", 30_degC, [&](const auto& t) {
    return (35_degC - t) / 30_min - fan * 8_K / 20_min;
});
world.when(room > 32_degC, [&] { fan = 1; });
world.run(24_h);
double kelvin = world.get("room");
```

Formulas build scenario text; `world.source()` returns it. `World::from(text)`
loads a file. `get` and `set` use SI units. `save` and `restore` handle
snapshots. Errors throw `arc::lab::Error`.

## Virtual board

`arc/lab/board.hpp` runs firmware logic against a world: GPIO with edge
interrupts, ADC, DAC or averaged PWM, periodic tasks with overrun counting, I2C
registers with missing and stuck devices, SPI, UART with a bounded FIFO, and
classic CAN arbitration.

[`engine/examples/motor_board.cpp`](https://github.com/dhimasardinata/arc/blob/main/engine/examples/motor_board.cpp)
runs `arc::dsp::Pid` from the firmware headers, unmodified, against a simulated
motor.

It is a testing surface of its own, not an emulation of ESP-IDF. Code that calls
SDK drivers does not run on it; code that takes values and returns values does.

## Python

```python
import arclab  # engine/python; standard library only

lab = arclab.Lab(open("scenarios/greenhouse.arc").read(), {"target": "26 degC"})
lab.run(6 * 3600)
lab.set("fan.jammed", 1)
print(lab.run().measures(), lab.held())
```

`Lab(source, threads=0)` uses every core for large arrays of independent parts.

## C

`engine/src/abi.cpp` exports `arc_open`, `arc_run`, `arc_save` and the rest, for
shared libraries and WebAssembly alike. Each function is described there. A
session belongs to one thread at a time. `arc_threads` lets a run use more cores
inside; `arc_run` with a budget returns after *about* that many events.
