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
- A new snapshot field goes into `sections()`, with its count.
- Never state a speed without a run of `tools/engine-bench.py`.

## Next

See the roadmap in `docs/engine/limits.md`; it is ordered.

## Turn on CI

This repository only runs workflows its maintainer has approved in
`tools/workflow-policy-check.py`. The engine's workflow is therefore a proposal.
To approve it:

```sh
git mv engine/ci/engine.yml .github/workflows/engine.yml
git apply engine/ci/enable.patch
./tools/check-repo.sh
```

Each of its steps was run locally. The workflow itself has never run on GitHub.
