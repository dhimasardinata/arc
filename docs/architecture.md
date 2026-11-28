# Arc Architecture Book

Arc exists to keep ESP32-S3 realtime work explicit. Core 0 owns framework duties:
Wi-Fi, storage, logs, HTTP, OTA, and slow control. Core 1 owns deterministic loops
where queue allocation, task migration, or hidden cache ownership would become a
bug.

## Core 1 Does Not Use FreeRTOS Queues

FreeRTOS queues are useful on Core 0, but they hide copying, wakeups, and scheduler
policy. Core 1 paths use `arc::Spsc`, `arc::Mpsc`, `arc::Fanin`, `arc::SeqReg`,
and `arc::Rcu` so the handoff shape is visible in the type and the hot loop can
bound the work it performs.

For a concurrent latest-value handoff, `SeqReg` gives the reader a checked
copy. It publishes a generation after the inactive slot is complete. A
preempted writer leaves the current snapshot readable. Readers with a
deadline should use `try_read()` and retain their last good value on contention.
`Rcu::read()` returns a reference to reusable storage. Its callers must
supply a lifetime or quiescence guarantee before the producer recycles a slot.

## Cache-Line Padding Is Intentional

`arc::Mpsc` pads cells to `arc::cache_line` so producers and the consumer do not
fight over the same cache line. `arc::DenseMpsc` exists for RAM density when that
trade-off is worth making explicitly.

## InitTxn Prevents Partial Driver Leaks

ESP-IDF driver bring-up often allocates hardware/software state across multiple
calls. `arc::InitTxn` and `arc::RefInitTxn` keep the state word busy until every
step succeeds. Destructors roll back failed setup; `pass()` publishes readiness.

## DMA And Cache Ownership

`arc::dmabuf`, `arc::simdbuf`, `arc::Cache`, and `arc::Copy` make memory placement
and cache handoff part of the call site. A buffer crossing DMA, PSRAM, or another
core should not rely on comments to describe ownership.

ML and DSP spans that feed `arc::simd` kernels should come from `arc::simdbuf`
or equivalent 16-byte-aligned storage when performance matters. Vision kernels
keep integer-safe defaults unless silicon data says otherwise; for example,
`arc::vision::StarTracker::isqrt` should be compared against an S3-targeted
`sqrt` lane in `examples/esp32s3/bench` before replacing the integer path.

## Profile Boundaries

Arc keeps the firmware substrate and the high-level application domains separable.
`arc/core.hpp`, `arc/memory.hpp`, `arc/math.hpp`, and `arc/net_codecs.hpp` are the
small substrate profiles. `arc/crypto.hpp`, `arc/robotics.hpp`, and
`arc/sandbox.hpp` collect the heavier domain surfaces so they can be exported and
versioned as explicit profile packages instead of being treated as mandatory
framework weight. `components/arc/profiles.json` is the checked profile contract;
the repo check rejects drift between that manifest, export roots, and CMake
requirements, and it prevents small substrate profiles from importing domain
profile roots. Use `tools/profile-manifest-check.py --format report` when a
reviewer needs the profile/header/dependency map in plain text, or
`--format json` when release tooling needs the same boundary evidence.

## Silicon-Facing Policy

Arc public headers expose static, caller-owned algorithms and policy hooks. Board
code owns the dangerous physical details: pin wiring, power limits, ISR routing,
radio trust, and calibration.
