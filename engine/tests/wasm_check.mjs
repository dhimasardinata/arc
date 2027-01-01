// Runs every scenario in WebAssembly and compares digests to the native ones.
// usage: node wasm_check.mjs arc.wasm

import { readFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";

const root = join(dirname(fileURLToPath(import.meta.url)), "../..");
let e;
const text = (at, size) => Buffer.from(new Uint8Array(e.memory.buffer, at, size)).toString();
const { instance } = await WebAssembly.instantiate(readFileSync(process.argv[2]), {
    env: {
        panic(at, size) {
            throw new Error(text(at, size));
        },
    },
});
e = instance.exports;

let bad = 0;
for (const line of readFileSync(join(root, "engine/tests/golden.txt"), "utf8").trim().split("\n")) {
    const [want, name] = line.split(/\s+/);
    const source = readFileSync(join(root, "scenarios", name));
    const at = e.arc_take(source.length);
    new Uint8Array(e.memory.buffer).set(source, at);
    const session = e.arc_open(at, source.length, 0, 0, -1, 0, 0);
    e.arc_give(at);
    const say = (fill) => {
        fill(session);
        return JSON.parse(text(e.arc_text(session), e.arc_size(session)));
    };
    if (!e.arc_ready(session)) {
        console.log(name, say(e.arc_fault).message);
        bad += 1;
        continue;
    }
    const { span } = say(e.arc_describe);
    while (e.arc_run(session, span, 0) === 1) {
        e.arc_rows_clear(session);
    }
    const { digest } = say(e.arc_report);
    bad += digest !== want ? 1 : 0;
    console.log(name.padEnd(20), digest, digest === want ? "ok" : `WANT ${want}`);
    e.arc_close(session);
}
process.exit(bad ? 1 : 0);
