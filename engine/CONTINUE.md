# Continue here

For whoever picks this up next, person or agent. State in machine-readable form:
[`progress.json`](progress.json). Design and reasons: `docs/engine/`.

## Resume

```sh
git fetch origin claude/zen-ritchie-1ro6z9 && git checkout claude/zen-ritchie-1ro6z9
tools/engine.sh all                 # build, test, sanitize, cross, verify, lab
tools/engine.sh browser
tools/engine.sh bench --quick --gate reference
./tools/host-tests.sh && ./tools/check-repo.sh && ./tools/format.sh --check
```

Needs g++ 13 or clang 18, `lld` for the lab, node with playwright for `browser`.
No ESP-IDF, no hardware, no network.

## Rules that keep it sound

- A change in `engine/tests/golden.txt` must be explained in the commit. An
  optimisation that changes a digest is wrong. Regenerate with
  `tools/engine-digests.py` only for intended changes of meaning.
- Every shortcut keeps its slow path behind `Oracle`, and a test compares them.
- No standard library and no `libm` in `engine/include/arc/engine`.
- A new snapshot field goes into `fixed()`, with its count.
- A side lane touches only what `Split` gives it. Builds with `ARC_ENGINE_CHECKED`
  (the sanitizer builds) panic otherwise. New kinds of reads or writes in the
  bytecode must be known to `lanes.hpp`.
- Order at one instant is (time, rank, seq). Messages take `seq` from the lane that
  owns the sender (`ticket()`), so that lanes and one queue agree. Anything new that can
  happen twice at one instant needs such a number too.
- The main lane may run an event while others are ahead only if `Splitter::quiet()` says
  so. A new instruction is not quiet until shown to be.
- Never state a speed without a run of `tools/engine-bench.py`.

## Next

See the roadmap in `docs/engine/limits.md`; it is ordered.

## CI

`.github/workflows/engine.yml` runs the checks on pull requests and on pushes to
`main` that touch the engine. It first
passed on GitHub for pull request 17. The `build` workflow compiles the firmware.
