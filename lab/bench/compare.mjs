// Same machine and build profile only. A warning needs an independent rerun.
import { readFileSync } from 'node:fs'
import assert from 'node:assert/strict'
const [baseline, candidate] = process.argv.slice(2)
function parse(file) {
    const [layout, header, ...rows] = readFileSync(file, 'utf8').trim().split('\n')
    assert.equal(
        header,
        'method,n,events,min_ns,p50_ns,p95_ns,p99_ns,p999_ns,max_ns,ns_per_event,events_per_s,sim_s_per_s',
    )
    assert.equal(rows.length, 3)
    const values = rows.map((line) => {
        const [method, ...cells] = line.split(',')
        assert.equal(cells.length, 11)
        const numbers = cells.map(Number)
        assert(numbers.every((n) => n > 0 && Number.isFinite(n)))
        const [samples, events, min, p50, p95, p99, p999, max] = numbers
        assert(samples === 2000 && events === 2883)
        assert(min <= p50 && p50 <= p95 && p95 <= p99 && p99 <= p999 && p999 <= max)
        return { method, p50, p95 }
    })
    assert.deepEqual(
        values.map((r) => r.method),
        ['sorted', 'heap', 'restore+sorted'],
    )
    return { layout, values }
}
const a = parse(baseline)
const b = parse(candidate)
console.log(a.layout, '=>', b.layout)
for (const [i, row] of a.values.entries()) {
    const now = b.values[i]
    for (const key of ['p50', 'p95']) {
        const delta = now[key] - row[key]
        console.log(
            row.method,
            key,
            row[key],
            now[key],
            delta,
            'ns',
            ((delta * 100) / row[key]).toFixed(2) + '%',
        )
    }
    if (now.p50 > 1.2 * row.p50) {
        console.error('Median increased by more than 20%. Reproduce on a quiet matched host.')
        process.exitCode = 1
    }
}
