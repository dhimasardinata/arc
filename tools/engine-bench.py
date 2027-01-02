#!/usr/bin/env python3
"""Measure the engine, store baselines, and refuse regressions.

  tools/engine.sh bench                 measure and print
  tools/engine.sh bench --save NAME     also store engine/bench/baselines/NAME.json
  tools/engine.sh bench --gate NAME     fail if something got worse than NAME
  tools/engine.sh bench --quick         fewer sizes and repeats

Cases run one after another, never in parallel, so they do not disturb each
other. Each repeat is a new process, and repeats go round all cases in turn, so
that a busy spell of the machine does not hit every sample of one case. The table shows the median and the range.

The gate is exact for counts that do not depend on the machine (solver
evaluations, allocations, bytes) and loose for time (--slack, default 1.5x).
Times from different machines cannot be compared; the gate skips them.
"""

import argparse
import json
import os
import pathlib
import platform
import statistics
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "build/engine"
STORE = ROOT / "engine/bench/baselines"
COMPILER = os.environ.get("CXX", "g++")
FLAGS = ["-std=gnu++23", "-O2", "-ffp-contract=off", "-Iengine/include"]
EXACT = {"evaluations", "per event", "bytes/entity"}


def sh(*command: str) -> str:
    return subprocess.run(command, cwd=ROOT, check=True, capture_output=True, text=True).stdout


def machine() -> dict:
    cpu = platform.processor()
    info = pathlib.Path("/proc/cpuinfo")
    if info.exists():
        models = [
            line.split(":", 1)[1].strip() for line in info.read_text().splitlines() if line.startswith("model name")
        ]
        cpu = models[0] if models else cpu
    return {
        "cpu": cpu,
        "cores": os.cpu_count(),
        "system": f"{platform.system()} {platform.machine()}",
        "compiler": sh(COMPILER, "--version").splitlines()[0],
        "flags": " ".join(FLAGS),
        "commit": sh("git", "rev-parse", "--short", "HEAD").strip(),
        "dirty": bool(sh("git", "status", "--porcelain", "engine/include", "engine/src").strip()),
    }


def threaded(quick: bool) -> list[tuple[str, str]]:
    big = "100000" if quick else "1000000"
    return [
        ("timers", "10000"),
        ("timers", big),
        ("tanks", big),
        ("cohort", big),
        ("rooms", "10000"),
        ("plant", "100000"),
        ("ring", big),
        ("mesh", big),
        ("hub", big),
    ]


def cases(quick: bool) -> list[list[str]]:
    sizes = [1, 1000, 100000] if quick else [1, 100, 1000, 10000, 100000, 1000000]
    out = [[name, str(n)] for name in ("timers", "cohort", "tanks", "plant", "ring", "mesh", "hub") for n in sizes]
    out += [["rooms", str(n)] for n in sizes if n <= 100000]
    cores = os.cpu_count() or 1
    spread = [str(k) for k in (2, 4, 8, 16, 32, 64) if k <= cores]
    out += [[name, n, k] for name, n in threaded(quick) for k in spread]
    out += [["split", "1000"], ["eager", "1"], ["eager", "100"], ["eager", "1000"], ["latency"]]
    for scenario in sorted((ROOT / "scenarios").glob("*.arc")):
        out.append(["scenario", str(scenario.relative_to(ROOT)), "auto"])
    out.append(["scenario", "scenarios/pcba.arc", "rk45"])
    return out


def measure(repeats: int, quick: bool) -> dict:
    begin = time.perf_counter()
    subprocess.run(
        [COMPILER, *FLAGS, "engine/bench/scale_bench.cpp", "-pthread", "-o", str(OUT / "scale_bench")],
        cwd=ROOT,
        check=True,
    )
    results: dict[str, dict] = {}

    def add(name: str, unit: str, value: float) -> None:
        results.setdefault(name, {"unit": unit, "samples": []})["samples"].append(value)

    add("build/scale_bench", "s", time.perf_counter() - begin)
    for name in ("arc-sim", "libarc.so", "arc.wasm"):
        if (OUT / name).exists():
            add(f"size/{name}", "bytes", (OUT / name).stat().st_size)
    for turn in range(repeats):
        for case in cases(quick):
            if case[-1] == "rk45" and turn != 0:
                continue
            for line in sh(str(OUT / "scale_bench"), *case).splitlines():
                row = json.loads(line)
                add(row["name"], row["unit"], row["value"])
    sweep = ["sweep", "scenarios/greenhouse.arc", "--vary", "target=20 degC..28 degC/8", "--seeds", "4"]
    for jobs in sorted({1, 2, os.cpu_count() or 1}):
        for _ in range(min(repeats, 3)):
            begin = time.perf_counter()
            subprocess.run([str(OUT / "arc-sim"), *sweep, "--jobs", str(jobs)], cwd=ROOT, stdout=subprocess.DEVNULL)
            add(f"sweep/32 greenhouse runs/{jobs} jobs", "s", time.perf_counter() - begin)
    for row in results.values():
        row["median"] = statistics.median(row["samples"])
    return results


def gate(now: dict, was: dict, slack: float) -> int:
    same = now["machine"]["cpu"] == was["machine"]["cpu"]
    if not same:
        print("gate: another CPU made this baseline; comparing exact counts only")
    bad = 0
    for name, old in was["results"].items():
        new = now["results"].get(name)
        if new is None:
            continue
        unit = old["unit"]
        if unit in EXACT:
            worse = new["median"] > old["median"] * 1.001 + 1e-3
        elif same and unit in {"ns/event", "ms", "s"} and old["median"] >= 1.0:
            worse = new["median"] > old["median"] * slack
        else:
            continue
        if worse:
            bad += 1
            print(f"gate: {name} went from {old['median']:.6g} to {new['median']:.6g} {unit}")
    print(f"gate: {bad} regressions against {was['machine']['commit']}")
    return 1 if bad else 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--save")
    parser.add_argument("--gate")
    parser.add_argument("--quick", action="store_true")
    parser.add_argument("--repeats", type=int, default=5)
    parser.add_argument("--slack", type=float, default=1.5)
    args = parser.parse_args()
    begin = time.perf_counter()
    report = {"machine": machine(), "results": measure(args.repeats, args.quick)}
    for name, row in report["results"].items():
        low, high = min(row["samples"]), max(row["samples"])
        print(f"{name:44} {row['median']:>14.6g} {row['unit']:18} [{low:.4g} .. {high:.4g}] n={len(row['samples'])}")
    print(f"took {time.perf_counter() - begin:.0f} s")
    if args.save:
        STORE.mkdir(parents=True, exist_ok=True)
        (STORE / f"{args.save}.json").write_text(json.dumps(report, indent=1) + "\n")
    if args.gate:
        return gate(report, json.loads((STORE / f"{args.gate}.json").read_text()), args.slack)
    return 0


if __name__ == "__main__":
    sys.exit(main())
