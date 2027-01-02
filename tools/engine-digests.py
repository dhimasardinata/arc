#!/usr/bin/env python3
"""Run every scenario with one binary and compare digests to the golden file."""

import json
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent


def main() -> int:
    bad = 0
    for line in (ROOT / "engine/tests/golden.txt").read_text().splitlines():
        want, name = line.split()
        run = subprocess.run(
            [sys.argv[1], "run", str(ROOT / "scenarios" / name), "--json"],
            capture_output=True,
            text=True,
        )
        got = json.loads(run.stdout)["digest"] if run.stdout else run.stderr
        bad += got != want
        print(f"{name:20} {got} {'ok' if got == want else 'WANT ' + want}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
