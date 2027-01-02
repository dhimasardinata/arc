#!/usr/bin/env python3
"""Compile and run every ```arc block in docs/engine with the given arc-sim."""

import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent


def main() -> int:
    bad = count = 0
    with tempfile.TemporaryDirectory() as folder:
        for page in sorted((ROOT / "docs/engine").glob("*.md")):
            for block in re.findall(r"```arc\n(.*?)```", page.read_text(), re.DOTALL):
                count += 1
                path = pathlib.Path(folder) / f"{page.stem}-{count}.arc"
                path.write_text(block)
                run = subprocess.run([sys.argv[1], "run", str(path)], capture_output=True, text=True)
                if run.returncode:
                    bad += 1
                    print(f"{page.name}: block {count}\n{run.stderr or run.stdout}")
    print(f"arc engine docs: {count} blocks, {bad} failed")
    return 1 if bad or not count else 0


if __name__ == "__main__":
    sys.exit(main())
