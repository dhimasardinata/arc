# Continue from the greenhouse milestone

Branch `lab/greenhouse` builds on `e831a93`. The [inventory](AUDIT.md) covers
the original repository, [design](DESIGN.md) defines semantics and limits,
[measurements](bench/README.md) retain baselines and [progress.json](progress.json)
tracks scope. Firmware headers, IDF entry points, license terms and host tests
remain in place. The new path is opt-in. Switch back to main or use a separate
worktree at the base to compare.

## Resume

Use the [installation steps](README.md). From the repository root

```sh
git status -sb
make -C lab check gpio
make -C lab sanitize
make -C lab bench
make -C lab serve
```

In a second shell with Playwright available and the server still running

```sh
(cd lab && CHROMIUM=/usr/bin/chromium node tests/browser.cjs)
./tools/host-tests.sh
./tools/check-repo.sh --fast
```

One C++20 event model, two fixed-capacity queue policies, measured array
default for one room. Browser uses one Wasm instance per worker. Keep global
Wasm state constant-initialized. Freestanding dynamic initialization previously
cleared traces and checkpoints on exported calls. Reverse seeks and CSV parity
guard against recurrence. The browser regression also clears an outage duration
before disabling the fault, which previously reused stale parameters.

The two examples produce 29.120 and 38.462 °C peaks. The 168-hour bound and
one-minute sampling are deliberate v1 limits. No known failing lab assertion
on the tested toolchains. Original S31 readiness remains blocked. No IDF build,
silicon timing, formal simulator proof or cross-OS evidence. Check static
analysis tool support before relying on a green repository check.

## Priorities

1. Add a second declarative controller choice in a new scenario version.
   The C++ policy interface and host GPIO checks are already present. Preserve
   exact v1 results and add backend parity for the new policy.
2. Version checkpoint persistence and run metadata. Include executable revision
   and schema, validate quotas before decoding, test corrupted and older inputs.
   Add Wasm CI with a pinned toolchain. Measure large-history playback and
   accessible keyboard workflows in other browsers.
3. Generalize model contracts with explicit units, independent convergence
   oracles, calibration evidence and checked fault schedules. Add a bounded
   packet link with contention, partition, retries and energy accounting.
4. Build separate closed-loop, network, PCBA and server thermal experiments.
   Add a component editor only when composition and port types have executable
   semantics. Preserve v1 input compatibility or supply a tested converter.
5. Consider remote execution only after isolated worker resource accounting,
   authorization, cancellation, reproducible artifacts and cost measurement.
   No deployment or paid resources are enabled.
