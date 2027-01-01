import { engine } from './engine.js'
let ready
let last
onmessage = async ({ data }) => {
    try {
        const model = await (ready ??= engine())
        if ('minute' in data) {
            postMessage({ frame: model.seek(data.minute) })
        } else {
            const start = performance.now()
            const run = model.run(data.source)
            last = data.source
            postMessage({ ...run, ms: performance.now() - start }, [
                run.frames.buffer,
                run.trace.buffer,
            ])
        }
    } catch (error) {
        if (last && 'source' in data) (await ready).run(last)
        if (!last) ready = null
        postMessage({ error: error.message })
    }
}
