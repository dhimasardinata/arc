#!/usr/bin/env python3
"""Bundle the browser lab into one self-contained HTML file.

usage: tools/engine-lab.py arc.wasm out.html
"""

import base64
import gzip
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SCRIPTS = ("core.js", "library.js", "diagram.js", "scope.js", "panels.js", "app.js")
EXAMPLES = ("greenhouse", "motor", "pcba", "iot", "rack")


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    lab = ROOT / "lab"
    wasm = base64.b64encode(gzip.compress(pathlib.Path(sys.argv[1]).read_bytes(), 9, mtime=0)).decode()
    scenarios = []
    for name in EXAMPLES:
        source = (ROOT / f"scenarios/{name}.arc").read_text()
        title = re.search(r'^scenario "([^"]*)"', source, re.MULTILINE)
        scenarios.append({"id": name, "name": title.group(1) if title else name, "source": source, "builtin": True})
    head = "".join(
        f"const {key} = {json.dumps(value)};\n"
        for key, value in (
            ("ARC_WASM", wasm),
            ("ARC_WORKER", (lab / "worker.js").read_text()),
            ("ARC_SCENARIOS", scenarios),
        )
    )
    script = '"use strict";\n' + head + "\n".join((lab / name).read_text() for name in SCRIPTS)
    # Inside a script element only a closing tag or a comment opener can end it early.
    script = script.replace("</", "<\\/").replace("<!--", "<\\!--")
    page = (lab / "index.html").read_text()
    page = page.replace("/*STYLE*/", (lab / "style.css").read_text()).replace("/*SCRIPT*/", script)
    out = pathlib.Path(sys.argv[2])
    out.write_text(page)
    print(f"arc lab: {out} {len(page.encode())} bytes, {len(gzip.compress(page.encode(), 9))} gzipped")
    return 0


if __name__ == "__main__":
    sys.exit(main())
