const $ = (id) => document.getElementById(id)
const series = [
    [1, 'Temperature', 'orange'],
    [2, 'Humidity', 'blue'],
    [3, 'Outdoor', 'yellow'],
    [6, 'Fan', 'green'],
]
const hidden = new Set()
export function legend(redraw) {
    for (const [key, label, color] of series) {
        const b = document.createElement('button')
        b.textContent = label
        b.style.setProperty('--color', 'var(--' + color + ')')
        b.setAttribute('aria-pressed', 'true')
        b.onclick = () => {
            if (hidden.has(key)) hidden.delete(key)
            else hidden.add(key)
            b.setAttribute('aria-pressed', String(!hidden.has(key)))
            redraw()
        }
        $('legend').append(b)
    }
}
export function clock(minute) {
    const pad = (n) => String(n).padStart(2, '0')
    return pad(Math.floor(minute / 60)) + ':' + pad(minute % 60)
}
const color = (name) => getComputedStyle(document.documentElement).getPropertyValue('--' + name)
function surface(canvas) {
    const w = canvas.clientWidth,
        h = canvas.clientHeight,
        d = devicePixelRatio
    if (canvas.width !== Math.round(w * d)) canvas.width = Math.round(w * d)
    if (canvas.height !== Math.round(h * d)) canvas.height = Math.round(h * d)
    const ctx = canvas.getContext('2d')
    ctx.setTransform(d, 0, 0, d, 0, 0)
    ctx.clearRect(0, 0, w, h)
    return { ctx, w, h }
}
export function spark(canvas, run, key, tint, minute) {
    const { ctx, w, h } = surface(canvas)
    if (!w) return
    let min = Infinity,
        max = -Infinity
    for (let i = 0; i <= minute; i++) {
        const v = run.frames[10 * i + key]
        min = Math.min(min, v)
        max = Math.max(max, v)
    }
    ctx.strokeStyle = color(tint)
    ctx.lineWidth = 1.5
    ctx.beginPath()
    for (let i = 0; i <= minute; i++) {
        const v = run.frames[10 * i + key]
        ctx.lineTo((i * w) / (minute || 1), h - 3 - ((v - min) * (h - 6)) / (max - min || 1))
    }
    ctx.stroke()
}
const edge = 43
export function hit(e, n) {
    const r = $('chart').getBoundingClientRect()
    return Math.round(
        Math.max(0, Math.min(1, (e.clientX - r.left - edge) / (r.width - 2 * edge))) * n,
    )
}
export function plot(run, base, minute) {
    const { ctx, w, h } = surface($('chart'))
    if (!w || !h) return
    const span = w - 2 * edge,
        top = 21,
        bottom = h - 32,
        end = run.length - 1
    const x = (m) => edge + (m / end) * span
    const y = (v, k) => bottom - ((bottom - top) * v) / (k === 2 ? 100000 : ceiling)
    let peak = 30000
    for (const r of [run, base])
        if (r)
            for (let i = 0; i < r.length; i++)
                peak = Math.max(peak, r.frames[i * 10 + 1], r.frames[i * 10 + 3])
    const ceiling = Math.ceil(peak / 10000) * 10000
    ctx.font = '11px monospace'
    ctx.textBaseline = 'middle'
    ctx.fillStyle = color('muted')
    ctx.strokeStyle = color('line')
    ctx.beginPath()
    for (let i = 0; i <= 4; i++) {
        const row = bottom - ((bottom - top) * i) / 4
        ctx.moveTo(edge, row)
        ctx.lineTo(w - edge, row)
        ctx.textAlign = 'right'
        ctx.fillText((i * ceiling) / 4000 + '°', edge - 9, row)
        ctx.textAlign = 'left'
        ctx.fillText(i * 25 + '%', w - edge + 8, row)
    }
    ctx.textAlign = 'center'
    const ticks = span > 640 ? 8 : 4
    for (let i = 0; i <= ticks; i++) {
        const m = Math.round((end * i) / ticks)
        ctx.moveTo(x(m), top)
        ctx.lineTo(x(m), bottom)
        ctx.fillText(clock(m), x(m), h - 14)
    }
    ctx.stroke()
    // Coalesce contiguous intervals. A command can arrive between samples.
    for (let i = 0; i < end; ) {
        if (!run.frames[i * 10 + 7]) {
            i++
            continue
        }
        const from = i
        while (i < end && run.frames[i * 10 + 7]) i++
        ctx.fillStyle = color('red') + '25'
        ctx.fillRect(x(from), top, x(i) - x(from), bottom - top)
    }
    if (!hidden.has(6)) {
        ctx.fillStyle = color('green')
        let from = null
        for (let i = 0; i < run.trace.length; i += 5) {
            const on = run.trace[i + 4]
            if (on && from === null) from = x(run.trace[i] / 60)
            if (!on && from !== null) {
                ctx.fillRect(from, bottom - 5, x(run.trace[i] / 60) - from, 4)
                from = null
            }
        }
        if (from !== null) ctx.fillRect(from, bottom - 5, x(end) - from, 4)
    }
    for (const r of [base, run])
        if (r) {
            for (const [key, , tint] of series) {
                if (hidden.has(key) || key === 6) continue
                ctx.beginPath()
                ctx.strokeStyle = color(tint)
                ctx.lineWidth = key === 3 ? 1.25 : 2
                ctx.setLineDash(r === base ? [4, 4] : [])
                ctx.globalAlpha = r === base ? 0.55 : 1
                for (let i = 0; i < Math.min(r.length, run.length); i++)
                    ctx.lineTo(x(i), y(r.frames[i * 10 + key], key))
                ctx.stroke()
            }
        }
    ctx.globalAlpha = 1
    ctx.strokeStyle = color('ink')
    ctx.setLineDash([3, 3])
    ctx.lineWidth = 1
    ctx.beginPath()
    ctx.moveTo(x(minute), top - 7)
    ctx.lineTo(x(minute), bottom)
    ctx.stroke()
    ctx.setLineDash([])
    for (const [k, , tint] of series)
        if (k !== 6 && !hidden.has(k)) {
            ctx.fillStyle = color(tint)
            ctx.beginPath()
            ctx.arc(x(minute), y(run.frames[minute * 10 + k], k), 4, 0, 2 * Math.PI)
            ctx.fill()
        }
}
