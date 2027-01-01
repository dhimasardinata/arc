import { readFileSync, writeFileSync } from 'node:fs'
import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
const mod = new WebAssembly.Module(readFileSync('build/web/arc.wasm'))
assert.deepEqual(WebAssembly.Module.imports(mod), [])
const w = new WebAssembly.Instance(mod).exports
const native = 'build/arc-lab'
const file = 'build/check.arc'
const text = readFileSync('scenarios/outage.arc', 'utf8')
const words = (p, n) => new Uint32Array(w.memory.buffer, p, n)
function load(source) {
    const bytes = Buffer.from(source)
    writeFileSync(file, bytes)
    new Uint8Array(w.memory.buffer, w.source(), Math.min(512, bytes.length)).set(
        bytes.subarray(0, 512),
    )
    return w.run(bytes.length)
}
for (const s of [
    text + 'x',
    text.repeat(5),
    text.replace('seed=42', 'seed=4294967296'),
    text.replace('hours=24', 'hours=1'),
    text.replace('noise_mc', 'noise\x00mc'),
]) {
    assert.ok(load(s) < 0)
    assert.equal(w.seek(0), 0)
    assert.equal(spawnSync(native, [file]).status, 2)
}
const cases = [
    text,
    text.replaceAll('\n', '\r\n'),
    readFileSync('scenarios/greenhouse.arc', 'utf8'),
]
for (const delay of [0, 1, 60, 90, 299, 300]) {
    cases.push(
        text
            .replace('delay_s=20', 'delay_s=' + delay)
            .replace('seed=42', 'seed=4294967295')
            .replace('hours=24', 'hours=168')
            .replace('failure_min=720', 'failure_min=10079'),
    )
}
for (const s of cases) {
    const n = load(s)
    assert.ok(n > 0)
    const history = words(w.history(), n * 10)
    const trace = words(w.trace(), history.at(-1) * 5)
    for (const [args, data] of [
        [[file], history],
        [['--trace', file], trace],
    ]) {
        const rows = execFileSync(native, args, { encoding: 'utf8', maxBuffer: 2000000 })
            .trim()
            .split('\n')
            .slice(1)
        const values = Uint32Array.from(rows.join(',').split(',').map(Number))
        assert.deepEqual(data, values)
    }
    assert.equal(w.seek(n), 0)
    for (let m = n - 1; m >= 0; m--) {
        const p = w.seek(m)
        assert.ok(p)
        assert.deepEqual(words(p, 10), history.subarray(m * 10, m * 10 + 10))
    }
}
const csv = (args) => execFileSync(native, args, { encoding: 'utf8' }).trim().split('\n')
const batch = csv(['--batch', 'scenarios/greenhouse.arc', 'scenarios/outage.arc'])
assert.equal(batch.length, 3)
assert.equal(batch[1].split(',').slice(-4).join(','), '29120,246,4352400,2881')
assert.equal(batch[2].split(',').slice(-4).join(','), '38462,246,3056400,2883')
const trials = csv(['--trials', '3', file])
assert.deepEqual(
    trials.slice(1).map((r) => r.split(',')[2]),
    ['4294967295', '0', '1'],
)
assert.equal(spawnSync(native, ['--trials', '1001', file]).status, 2)
console.log(
    'CLI, Wasm, event and checkpoint parity OK. Linear memory bytes',
    w.memory.buffer.byteLength,
)
