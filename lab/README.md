# Arc Lab · Greenhouse

Run a synthetic greenhouse from midnight to midnight. Change a controller, interrupt
its fan and compare heat and energy across runs. The native executable and the
browser worker compile the same [C++20 model](include/arc/greenhouse.hpp).
No board, ESP-IDF, account, server-side computation or network service is required.

[Audit and migration](AUDIT.md) · [Architecture, equations and security](DESIGN.md) ·
[Benchmarks](bench/README.md) · [Continuation](CONTINUE.md) · [Status](progress.json)

## Quickstart

Use a Linux shell at the repository root on the branch containing this change.
The native path needs GNU Make and a C++20 GCC or Clang compiler. Tested with GCC
14.2. The original firmware CMake entry point still targets ESP-IDF.

```sh
make -C lab test
lab/build/arc-lab lab/scenarios/greenhouse.arc > signals.csv
lab/build/arc-lab --trace lab/scenarios/outage.arc > events.csv
lab/build/arc-lab --batch lab/scenarios/*.arc
lab/build/arc-lab --trials 32 lab/scenarios/greenhouse.arc > trials.csv
```

The web build also needs Zig 0.13.0 on PATH (used as a freestanding Clang
driver), Info-ZIP and Python 3 for a static development server. No Zig source,
JavaScript build tool or npm runtime dependency. If Zig is missing, one way
to install it outside the source tree is to use the following from the repo root.

```sh
python3 -m pip install --target .cache/arc-zig ziglang==0.13.0
export PATH="$PWD/.cache/arc-zig/ziglang:$PATH"
make -C lab serve
```

Open [localhost:3000](http://127.0.0.1:3000/) in a current browser with WebAssembly,
module workers and Canvas. The complete static site lives in `lab/build/web`.
Serve that directory over HTTP. Opening the HTML directly can block worker and
module loading. Stop the server with Ctrl+C. To change port use
`python3 -m http.server 3100 --bind 127.0.0.1 --directory lab/build/web` after
`make -C lab web`. Use a dedicated origin. The site persists the last successful
scenario and theme in local storage when available.

## Reproduce a fan outage

1. Choose **Greenhouse** or use **Defaults** and **Run simulation**. A fresh
   workspace opens paused at noon with the full day available. Click **Compare**
   to pin the current run in memory.
2. Enable **Fan outage** under Fault injection. Leave start minute 720 and
   duration 120. Run again. The **Summary** shows both results and their
   signed difference. On narrow screens, scroll below the plot for parameters.
3. Choose **Signals**. The dashed curves show the pinned scenario over the
   overlapping interval. Temperature and outdoor air use the left axis, RH uses
   the right. Green marks actual fan-on intervals, red shading marks the fault.
   Toggle series in the legend. Hover for probe, irradiance fraction and energy.
4. Click the chart or scrub to 12:00. Check **Event trace** and step back once.
   The relay changes from failed at 12:00 to operating at 11:59. Play through
   14:00 to see recovery, or change speed and rewind. With focus on the page,
   Space toggles playback and left/right step a minute. Trace rows show up to
   100 recent events. Select a timestamp to seek to the first frame at or after
   that event. Use the zoom controls and drag to inspect the illustration.
5. **Export** downloads the last executed scenario, signal CSV, full trace CSV or
   JSON containing current and optional pinned runs. Import a saved `.arc` via
   the project selector or give the file to the CLI. **Source** edits the
   declarative input. Editing does not rewrite old results. Change the fan
   threshold, undo or redo edits, then run to replace the current timeline.

| 24 h, seed 42 | Peak °C | Fan energy J | Fan energy kWh | Events |
|---|---:|---:|---:|---:|
| Normal | 29.120 | 4,352,400 | 1.209 | 2,881 |
| Outage | 38.462 | 3,056,400 | 0.849 | 2,883 |

These are simulated quantities. Both have 246 right-endpoint samples above the
threshold. Looking at that count alone misses a 9.342 °C difference in peak heat.
Fan power sets electrical draw only. A more powerful device does not automatically
change air exchange in this model.

## Scenario and data contract

Copy [greenhouse.arc](scenarios/greenhouse.arc). Version 1 requires the literal
header `arc.greenhouse/1` and exactly these ordered ASCII key/value lines.
Use unsigned decimal integers, no spaces, LF or CRLF, optional final newline,
at most 512 bytes. Parsing checks overflow and publishes only a valid whole
scenario. The CLI prints a file and line for errors. Exit status 2 means usage
or input failure, 1 means execution or output failure. Discard partial output on
failure. Batch accepts 1–1,000 local paths in order. Trials accept one file
and 1–1,000 runs with consecutive seeds wrapping modulo 2³². This is a simple
reproducible noise sweep. Statistical independence is unverified.

| Key | Range | Meaning |
|---|---:|---|
| hours | 1–168 | Inclusive horizon from midnight |
| seed | 0–4294967295 | Initial 32-bit probe state |
| initial_c | 5–45 | Air °C |
| initial_rh | 10–100 | Relative humidity in % |
| peak_c | 15–40 | Daily outdoor maximum °C |
| target_c | 16–40 | Fan-on threshold °C |
| noise_mc | 0–2000 | Probe error amplitude in millidegrees Celsius |
| delay_s | 0–300 | Fixed command transit in seconds |
| fan_w | 10–1000 | Electrical power in watts while operating |
| failure_min | 0–10080 | Start minute, before the horizon for a nonzero duration |
| outage_min | 0–10080 | Zero disables outage. Recovery may fall beyond the horizon |

**Signals** use one frame per minute including zero. Columns are minute,
air_mc, rh_milli (thousandths of one percentage point), outside_mc, probe_mc,
sun_milli (0–1000), fan, failed, energy_j (integrated joules), events (cumulative).
The three temperature columns use millidegrees Celsius. **Trace** uses second,
id, parent (0 for roots), action (0 sample, 1 on command, 2 off command,
3 fail, 4 recover), fan after dispatch. Booleans are 0 or 1. The JSON export
uses version 1 and stores each source string with flat row-major integer
arrays `frames` (stride 10) and `trace` (stride 5). Reimport the scenario text
to recompute, never trust imported results. Preserve the source revision
with exports for future reproduction.

## C++ and browser APIs

```cpp
#include <arc/greenhouse.hpp>
#include <cstdio>
int main() {
    using namespace arc::lab;
    Greenhouse room;
    if (room.start({.seed=42, .outage_min=120}) != Status::ok) return 1;
    Frame f{};
    for (unsigned minute = 0; minute <= 720; ++minute)
        if (room.next(f) != Status::ok) return 1;
    auto branch = room;
    if (!branch.retarget(26)) return 1;
    std::printf("%u mC at noon\n", f.air_mc);
}
```

Compile using `g++ -std=c++20 -ffp-contract=off -Ilab/include example.cpp`.
Call `next(frame)` until `Status::done`. An optional second argument receives
each `Record` by value in dispatch order. Do not reenter or mutate the world
from the observer. If the observer throws, restore a saved copy before retrying.
An invalid start leaves the previous world intact. Copying a world snapshots all
state including pending commands. Assign the copy back to restore. Retargeting
affects subsequent samples, leaving in-flight commands intact. Snapshots are
process-local values with no stable serialized representation.

For a trusted C++ policy, define a trivially copyable, default-constructible
value with a nonthrowing `bool request(double probe_c, double target_c) noexcept`
and instantiate `Experiment<Sorted, MyController>`. A new controller is
created on start. It runs once per sample, including minute zero. Use only
owned state and the supplied temperatures. The world handles delayed delivery
and faults. See the stateful three-minute cycle in [core.cpp](tests/core.cpp).
The browser and CLI always use the packaged thermostat.

In a browser module served alongside the build, use the same engine as the worker.
Each call to `engine()` allocates an isolated instance. The packaged UI runs it
in a worker. Direct calls below are synchronous after loading.

```js
import { engine } from './engine.js'
const model = await engine()
const result = model.run(await (await fetch('greenhouse.arc')).text())
console.log(result.length, model.seek(720)) // 1441 frames and the restored noon frame
```

## Verification and contributions

```sh
make -C lab check gpio
make -C lab sanitize
make -C lab bench
./tools/host-tests.sh
./tools/check-repo.sh --fast
```

`check` adds Node (tested with 24.22.3) to compare all frames, events and
reverse-order seeks across native and Wasm. `gpio` needs the full repository
and GNU C++23. It connects a fault signal to Arc's existing GPIO stand-ins.
CI runs native tests and this bridge alongside the original host suite.
`sanitize` needs GCC's ASan and UBSan runtimes. For the original host suite
install CMake ≥3.20 and Ninja. Repository checks also use Go, clang-format,
Python and Ruff per [the workflow](../.github/workflows/build.yml).

For optional interaction tests leave the server running, install Playwright
in a separate directory, then use a local Chromium executable.

```sh
npm install --prefix .cache/arc-browser --ignore-scripts playwright@1.62.1
export NODE_PATH="$PWD/.cache/arc-browser/node_modules"
(cd lab && CHROMIUM=/usr/bin/chromium node tests/browser.cjs)
```

If builds pick up stale tools, check `which zig` and rebuild with `make -B -C lab check`.
If a saved input fails validation, choose Defaults and run again. For new models,
keep scenario validation, equations and I/O separate. Supply analytical or independent
reference tests, capacity limits, fault behavior, replay and cross-backend evidence.
Review [contribution guidance](../CONTRIBUTING.md) and keep firmware compatibility.
The lab follows [AGPL-3.0-only](../LICENSE) and [COPYING](../COPYING).
The generated greenhouse illustration is a static visual aid. All displayed readings
are computed. The image has no role in simulation.
