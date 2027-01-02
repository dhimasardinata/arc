#!/usr/bin/env bash

# Builds and checks the simulation engine. Needs g++ or clang++; no ESP-IDF.

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

OUT="$ROOT/build/engine"
CXX="${CXX:-g++}"
JOBS="${ARC_JOBS:-$(nproc 2>/dev/null || echo 2)}"
FLAGS=(-std=gnu++23 -ffp-contract=off -Wall -Wextra -Werror -Iengine/include)
STUBS=(-Itests/host/stubs -Icomponents/arc/include)
GROUPS_ALL=(math random units analytic convergence links order queue sparse apart tables vast golden errors damage override cause regress report)
SCENARIOS=(scenarios/*.arc)

usage() {
    cat <<'TEXT'
usage: tools/engine.sh <command>

  build      build/engine/arc-sim and the shared library
  test       unit, analytic, equivalence, golden and example checks
  sanitize   the same engine tests under ASan, UBSan, bounds checks and TSan
  wasm       build/engine/arc.wasm (needs clang and wasm-ld)
  cross      golden digests on g++, clang with AVX2, and WebAssembly
  verify     every scenario through every execution mode
  lab        build/engine/arc-lab.html, one self-contained file
  browser    drive the built lab in Chromium (needs node and playwright)
  bench      measure; --save NAME stores a baseline, --gate compares to one
  all        everything above except browser and bench
TEXT
}

need() {
    command -v "$1" >/dev/null 2>&1 || { echo "arc engine: missing '$1'" >&2; exit 1; }
}

# Runs commands read from stdin, $JOBS at a time; prints output of failures.
parallel() {
    local log
    log="$(mktemp -d)"
    local failed=0
    local index=0
    local -a pids=()
    local -a names=()
    while IFS= read -r command; do
        while (($(jobs -rp | wc -l) >= JOBS)); do
            wait -n || true
        done
        bash -c "$command" >"$log/$index" 2>&1 </dev/null &
        pids+=("$!")
        names+=("$command")
        index=$((index + 1))
    done
    for ((i = 0; i < index; ++i)); do
        if ! wait "${pids[$i]}"; then
            failed=1
            echo "FAILED: ${names[$i]}" >&2
            tail -n 40 "$log/$i" >&2
        fi
    done
    rm -rf "$log"
    return "$failed"
}

build() {
    need "$CXX"
    mkdir -p "$OUT"
    parallel <<TEXT
$CXX ${FLAGS[*]} -O2 engine/src/cli.cpp engine/src/host_rt.cpp -pthread -o $OUT/arc-sim
$CXX ${FLAGS[*]} -O2 -fPIC -shared -fvisibility=hidden engine/src/abi.cpp engine/src/host_rt.cpp -pthread -o $OUT/libarc.so
TEXT
}

shards() {
    local binary="$1"
    local count="$2"
    local group
    for ((i = 0; i < count; ++i)); do
        echo "$binary . equivalence $i $count"
        echo "$binary . lanes $i $count"
        echo "$binary . mail $i $count"
    done
    for group in "${GROUPS_ALL[@]}"; do
        echo "$binary . $group"
    done
}

run_tests() {
    build
    parallel <<TEXT
$CXX ${FLAGS[*]} -O2 engine/tests/engine_test.cpp engine/src/host_rt.cpp -pthread -o $OUT/engine_test
$CXX ${FLAGS[*]} -O1 engine/tests/lab_test.cpp engine/src/host_rt.cpp -o $OUT/lab_test
$CXX ${FLAGS[*]} -O1 engine/examples/room.cpp engine/src/host_rt.cpp -o $OUT/room
$CXX ${FLAGS[*]} ${STUBS[*]} -O1 engine/examples/motor_board.cpp engine/src/host_rt.cpp -o $OUT/motor_board
TEXT
    {
        shards "$OUT/engine_test" 8
        echo "$OUT/lab_test"
        echo "$OUT/room"
        echo "$OUT/motor_board"
        echo "python3 tools/engine-docs.py $OUT/arc-sim"
        if command -v python3 >/dev/null 2>&1; then
            echo "ARC_LIBRARY=$OUT/libarc.so python3 engine/python/test_arclab.py"
        fi
    } | parallel
    echo "arc engine tests: OK"
}

sanitize() {
    mkdir -p "$OUT"
    local san=(-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DARC_ENGINE_CHECKED)
    parallel <<TEXT
$CXX ${FLAGS[*]} ${san[*]} engine/tests/engine_test.cpp engine/src/host_rt.cpp -pthread -o $OUT/engine_test_san
$CXX ${FLAGS[*]} ${san[*]} engine/tests/lab_test.cpp engine/src/host_rt.cpp -o $OUT/lab_test_san
$CXX ${FLAGS[*]} -O1 -g -fsanitize=thread -DARC_ENGINE_CHECKED engine/tests/engine_test.cpp engine/src/host_rt.cpp -pthread -o $OUT/engine_test_race
TEXT
    {
        # The longest first, so that none of them ends up running alone.
        for i in 0 1 2 3 4 5 24 25 26 27 28 29; do
            echo "$OUT/engine_test_race . lanes $i 48"
            echo "$OUT/engine_test_race . mail $i 48"
        done
        echo "$OUT/engine_test_race . vast"
        echo "$OUT/engine_test_race . apart"
        shards "$OUT/engine_test_san" 12
        echo "$OUT/lab_test_san"
    } | parallel
    echo "arc engine sanitizers: OK"
}

wasm() {
    need clang++
    mkdir -p "$OUT"
    clang++ --target=wasm32 "${FLAGS[@]}" -O3 -nostdlib -ffreestanding -fno-exceptions -fno-rtti \
        -fvisibility=hidden -mbulk-memory engine/src/abi.cpp engine/src/wasm_rt.cpp \
        -Wl,--no-entry -Wl,--export-dynamic -Wl,-z,stack-size=1048576 -Wl,--stack-first -Wl,--strip-all \
        -o "$OUT/arc.wasm"
    echo "arc engine wasm: $(wc -c <"$OUT/arc.wasm") bytes, $(gzip -9c "$OUT/arc.wasm" | wc -c) gzipped"
}

cross() {
    need clang++
    need node
    wasm
    local simd=()
    if [[ "$(uname -m)" == x86_64 ]] && grep -qw avx2 /proc/cpuinfo 2>/dev/null; then
        simd=(-mavx2 -mfma)
    fi
    clang++ "${FLAGS[@]}" -O3 "${simd[@]}" engine/src/cli.cpp engine/src/host_rt.cpp -pthread -o "$OUT/arc-sim-clang"
    [[ -x "$OUT/arc-sim" ]] || build
    parallel <<TEXT
python3 tools/engine-digests.py $OUT/arc-sim
python3 tools/engine-digests.py $OUT/arc-sim-clang
node engine/tests/wasm_check.mjs $OUT/arc.wasm
TEXT
    echo "arc engine cross-platform digests: OK"
}

verify() {
    build
    printf "$OUT/arc-sim verify %s\n" "${SCENARIOS[@]}" | parallel
    echo "arc engine verify: OK"
}

command="${1:-}"
[[ $# -gt 0 ]] && shift
case "$command" in
    build) build ;;
    test) run_tests ;;
    sanitize) sanitize ;;
    wasm) wasm ;;
    cross) cross ;;
    verify) verify ;;
    lab) wasm && python3 tools/engine-lab.py "$OUT/arc.wasm" "$OUT/arc-lab.html" ;;
    browser) node lab/test.cjs "$@" ;;
    bench) build && python3 tools/engine-bench.py "$@" ;;
    all) run_tests && sanitize && cross && verify && python3 tools/engine-lab.py "$OUT/arc.wasm" "$OUT/arc-lab.html" ;;
    *) usage; [[ -z "$command" || "$command" == help ]] || exit 2 ;;
esac
