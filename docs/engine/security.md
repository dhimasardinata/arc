# Security model

## What is trusted

The engine, the page and the person running them. **Scenario text, `.arcrun`
files and snapshots are not trusted.**

## What a scenario can do

Compute and use memory. The language has no files, network, clock, environment,
processes or native code, and the WebAssembly module imports one function: the
one that reports a fatal error.

| Threat | Control | Checked by |
| --- | --- | --- |
| Endless computation | `--max-work`, `Limits::work`, also inside one long integration; compile-time work is bounded; loops within one instant stop at 1,000 deltas | error tests |
| Memory exhaustion | limits on source, nodes, nesting, slots, edges, code, queue, rows, notes | error tests |
| Parser or index bugs | 3,000 damaged scenarios and 3,000 damaged snapshots per run, under ASan, UBSan and bounds checks | `damage` test |
| Forged snapshots | every index is range-checked; half of the damaged ones carry a valid checksum | `damage` test |
| Markup in names or logs | the page builds DOM nodes, never HTML from strings; a content policy blocks outside resources | browser test |
| Data leaving the browser | `connect-src` is denied | browser test: no requests |
| A stuck page | the engine runs in a worker that the page can replace | browser test: pause |

## Remaining risks

- The defaults allow large worlds: up to 2²⁷ stored values, over 1 GB. A service
  must set its own limits and run each job in a container with memory and time
  limits. The engine aborts the process when memory runs out.
- `--max-work` is not set by default on the command line.
- The checksum in a snapshot finds accidents, not forgery. Do not use it as a
  signature.
- The page needs `unsafe-inline` for scripts because it is a single file.
- The C++ and Python interfaces run with the rights of their program. Only the
  *scenario* is confined, not code written against the API.
- There has been no external audit and no long fuzzing campaign. Nothing here is
  certified for anything.
