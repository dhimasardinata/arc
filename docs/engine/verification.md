# Verification

```sh
tools/engine.sh test        # unit to equivalence, all examples, Python (45 s)
tools/engine.sh sanitize    # the same under ASan, UBSan, bounds checks and TSan (4 min)
tools/engine.sh cross       # g++, clang with AVX2/FMA, WebAssembly: same digests
tools/engine.sh verify      # determinism and solver checks of each scenario (20 s)
tools/engine.sh lab && tools/engine.sh browser   # the page, in Chromium (30 s)
```

Times are from four cores at 2.3 GHz. `.github/workflows/engine.yml`
runs all of them on pull requests and on pushes to `main` that touch the engine.

## What is checked

| Property | How | Kind |
| --- | --- | --- |
| Elementary functions | 1 ulp (`tanh` 4) against glibc over their range | differential |
| Event queue | each of five structures pops the same order | differential |
| Solvers | error falls with the expected order; decay, oscillator and crossing times against exact answers | convergence, analytic |
| Conservation | energy and mass balances of closed systems | physical |
| Order | reference queue by linear search; one event per element | differential |
| Lanes | 120 generated arrays: one lane, many, threads, small steps and snapshots give the same digest, trace and notes; same failure at the same instant | differential |
| Messages between lanes | 120 generated networks with equal arrival times, loss, retry, jitter, changing delays, reports to the top level; compared in the same way | differential |
| Large worlds | 20,000 elements in over 2,000 lanes: start, failure at the start, limits, save, restore, damaged and forged images with and without threads | differential |
| Who reads what | the compiler's short way against the general one, on over 1,000 generated scenarios | differential |
| Races | lanes on threads under ThreadSanitizer | dynamic |
| Observation | digest with and without trace, pausing at random instants | metamorphic |
| Snapshots | rewind and continue; restore into a fresh world | metamorphic |
| Links | arrivals, losses and retries against formula and count | statistical, invariant |
| Units | 27 refused programs must name the mistake | negative |
| Damage | 3,000 mutated scenarios, 5,000 mutated snapshots | fuzz |
| Limits | every bound stops with a message | resource exhaustion |
| Platforms | stored digests of five scenarios on three toolchains | golden |
| Review | 52 checks for defects two adversarial reviews found in the engine | regression |
| Page | 14 flows, including replaying a browser branch natively | end to end |
| Documents | every scenario block on these pages runs | documentation |

The review cases matter as a warning: the first version passed everything else
in this table and still had a fault that could stick forever, results that changed
with the display unit, and a code editor that failed past the first screen.

## Evidence levels

| Level | Applies to |
| --- | --- |
| Proven | nothing. There is no formal proof of any part. |
| Verified by test | everything in the table above, on x86-64 Linux and wasm32 in Chromium |
| Simulated only | all results of the example scenarios |
| Assumed | that ARM and other browsers match; that `-ffp-contract=off` is honoured |

Green tests show agreement with *these* references. They do not show that a
model describes your hardware: compare a scenario with measurements first.
