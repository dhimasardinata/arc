// The only executable input is the packaged, import-free simulation module.
export async function engine() {
    const { instance } = await WebAssembly.instantiate(
        await (await fetch('arc.wasm')).arrayBuffer(),
    )
    const w = instance.exports
    const words = (p, n) => new Uint32Array(w.memory.buffer, p, n)
    return {
        run(source) {
            const bytes = new TextEncoder().encode(source)
            if (bytes.length > 512) throw Error('Scenario exceeds 512 bytes')
            new Uint8Array(w.memory.buffer, w.source(), bytes.length).set(bytes)
            const length = w.run(bytes.length)
            if (length < 0) throw Error('Invalid scenario or value on line ' + -length)
            if (!length) throw Error('Simulation quota or internal error')
            const frames = words(w.history(), length * 10).slice()
            const trace = words(w.trace(), frames.at(-1) * 5).slice()
            return { source, frames, trace, length }
        },
        seek(minute) {
            if (!Number.isInteger(minute) || minute < 0 || minute > 10080)
                throw Error('Invalid minute')
            const p = w.seek(minute)
            if (!p) throw Error('Replay verification failed')
            return words(p, 10).slice()
        },
    }
}
