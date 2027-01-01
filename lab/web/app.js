import { icon } from './icons.js'
import { clock, plot, legend, spark, hit } from './chart.js'
const $ = (id) => document.getElementById(id)
const scene = document.querySelector('.scene')
let worker,
    recovering = false
const fields = [
    ['hours', 'Duration', 'h', 1, 168, 'experiment'],
    ['seed', 'Random seed', '', 0, 4294967295, 'experiment'],
    ['initial_c', 'Initial temperature', '°C', 5, 45, 'environment'],
    ['initial_rh', 'Initial humidity', '%', 10, 100, 'environment'],
    ['peak_c', 'Outdoor peak', '°C', 15, 40, 'environment', true],
    ['target_c', 'Fan threshold', '°C', 16, 40, 'ventilation', true],
    ['noise_mc', 'Sensor noise', 'm°C', 0, 2000, 'environment'],
    ['delay_s', 'Command delay', 's', 0, 300, 'ventilation'],
    ['fan_w', 'Fan power', 'W', 10, 1000, 'ventilation'],
    ['failure_min', 'Start minute', 'min', 0, 10080, 'failure'],
    ['outage_min', 'Duration', 'min', 1, 10080, 'failure'],
]
const metrics = [
    [1, 'Air temperature', 'temp', 'orange', '°C'],
    [2, 'Humidity', 'drop', 'blue', '%'],
    [3, 'Outdoor', 'sun', 'yellow', '°C'],
    [6, 'Exhaust fan', 'fan', 'green', ''],
    [8, 'Fan energy', 'bolt', 'muted', 'kWh'],
]
const labels = ['Sample probe', 'Command on', 'Command off', 'Fan outage', 'Fan restored']
let run,
    base,
    minute = 0,
    view = 'signals',
    busy = false,
    playing = false,
    waiting = false,
    requested = 0
let draft,
    defaults,
    editing = false,
    undo = [],
    redo = [],
    notice,
    timeout
const dialog = document.querySelector('dialog')
function tell(text) {
    $('message').textContent = text
    $('message').hidden = false
    clearTimeout(notice)
    notice = setTimeout(() => ($('message').hidden = true), 4000)
}
function save(key, text) {
    try {
        localStorage.setItem('arc.' + key, text)
    } catch {
        tell('Local storage unavailable. Export to keep changes.')
    }
}
function load(key) {
    try {
        return localStorage.getItem('arc.' + key)
    } catch {
        return null
    }
}
function theme(light) {
    document.documentElement.classList.toggle('light', light)
    $('theme').innerHTML = icon(light ? 'moon' : 'sun')
    draw()
}
$('theme').onclick = () => {
    theme(!document.documentElement.classList.contains('light'))
    save('theme', document.documentElement.className)
}
function fillRange(el) {
    el.style.setProperty('--p', ((el.value - el.min) / (el.max - el.min)) * 100 + '%')
}
for (const [key, name, unit, min, max, group, slider] of fields) {
    $(group).insertAdjacentHTML(
        'beforeend',
        `<label>${name}<span class="field"><input type="number" id="${key}" min="${min}" max="${max}" required>${unit}</span></label>`,
    )
    $(key).onchange = () => update()
    if (slider) {
        const id = key + '-range'
        $(group).insertAdjacentHTML(
            'beforeend',
            `<input type="range" aria-label="${name}" id="${id}" min="${min}" max="${max}">`,
        )
        $(id).oninput = () => {
            $(key).value = $(id).value
            fillRange($(id))
        }
        $(id).onchange = () => update()
    }
}
function config(text) {
    const lines = text.trimEnd().split(/\r?\n/)
    if (lines.length !== fields.length + 1 || lines.shift() !== 'arc.greenhouse/1') return
    const out = {}
    for (const [i, [key]] of fields.entries()) {
        if (!lines[i].startsWith(key + '=') || !/^\d+$/.test(lines[i].slice(key.length + 1))) return
        out[key] = Number(lines[i].slice(key.length + 1))
    }
    return out
}
function controls(text) {
    const obj = config(text)
    if (!obj) return false
    $('fault').checked = !!obj.outage_min
    $('failure').hidden = !obj.outage_min
    for (const [key, , , , , , slider] of fields) {
        $(key).value = key === 'outage_min' && !obj[key] ? 120 : obj[key]
        if (slider) {
            $(key + '-range').value = obj[key]
            fillRange($(key + '-range'))
        }
    }
    return true
}
function edit(code) {
    editing = code
    $('source').hidden = !code
    $('controls').hidden = code
    $('code').classList.toggle('active', code)
    $('parameters').classList.toggle('active', !code)
}
function buttons() {
    $('undo').disabled = !undo.length
    $('redo').disabled = !redo.length
    $('run').disabled = busy || !defaults
    $('project').disabled = busy || !defaults
    $('reset').disabled = !defaults
    $('run').innerHTML = icon('play') + (busy ? 'Running…' : 'Run simulation')
    $('state').textContent = busy
        ? 'Computing'
        : !run
          ? 'Ready'
          : draft !== run.source
            ? 'Edited · previous run'
            : playing
              ? 'Playing'
              : minute === run.length - 1
                ? 'Complete'
                : 'Paused'
    $('state').classList.toggle('live', playing)
    for (const id of ['export', 'compare', 'play', 'prev', 'next', 'first', 'seek'])
        $(id).disabled = !run || busy
}
function setDraft(text, remember = true) {
    if (text !== draft && remember && draft !== undefined) {
        undo.push(draft)
        if (undo.length > 50) undo.shift()
        redo = []
    }
    draft = text
    $('source').value = text
    if (!controls(text)) edit(true)
    $('project').value =
        text === defaults
            ? 'greenhouse'
            : text === defaults?.replace('outage_min=0', 'outage_min=120')
              ? 'outage'
              : 'custom'
    buttons()
}
function update() {
    if (!$('fault').checked) {
        if (!$('failure_min').validity.valid) $('failure_min').value = 720
        $('outage_min').value = 120
    }
    const text =
        [
            'arc.greenhouse/1',
            ...fields.map(
                ([key]) =>
                    key + '=' + (key === 'outage_min' && !$('fault').checked ? '0' : $(key).value),
            ),
        ].join('\n') + '\n'
    if (fields.some(([key]) => !$(key).value)) {
        $('failure').hidden = !$('fault').checked
        return false
    }
    setDraft(text)
    return true
}
$('fault').onchange = update
$('source').maxLength = 512
$('source').onchange = () => setDraft($('source').value)
$('parameters').onclick = () => {
    if (!controls(draft)) return tell('Correct the source structure before opening parameters.')
    edit(false)
}
$('code').onclick = () => edit(true)
$('undo').onclick = () => {
    redo.push(draft)
    setDraft(undo.pop(), false)
}
$('redo').onclick = () => {
    undo.push(draft)
    setDraft(redo.pop(), false)
}
$('reset').onclick = () => setDraft(defaults)
function execute() {
    if (busy || !defaults) return
    if (!editing) {
        for (const [key, , , , , group] of fields) {
            if (group === 'failure' && !$('fault').checked) continue
            if (!$(key).validity.valid) {
                $(group).parentNode.open = true
                $(key).reportValidity()
                return
            }
        }
        if (!update()) return tell('Complete all active parameters.')
    } else setDraft($('source').value)
    pause()
    busy = true
    buttons()
    if (!worker) connect()
    worker.postMessage({ source: draft })
    clearTimeout(timeout)
    timeout = setTimeout(recover, 10000)
}
$('run').onclick = execute
$('project').onchange = async () => {
    const choice = $('project').value
    if (choice === 'import') {
        $('file').click()
        $('project').value = draft === defaults ? 'greenhouse' : 'custom'
        return
    }
    try {
        setDraft(choice === 'greenhouse' ? defaults : await example('outage.arc'))
        execute()
    } catch {
        tell('Cannot open example')
    }
}
$('file').onchange = async () => {
    const file = $('file').files[0]
    if (!file) return
    $('file').value = ''
    if (file.size > 512) return tell('Scenario exceeds 512 bytes')
    try {
        setDraft(await file.text())
        edit(true)
        execute()
    } catch {
        tell('Could not read file')
    }
}
for (const [key, name, glyph, tint] of metrics) {
    $('readings').insertAdjacentHTML(
        'beforeend',
        `<div class="metric" style="--color:var(--${tint})"><span>${icon(glyph)}${name}</span><strong id="m${key}">—</strong><canvas aria-hidden="true" id="s${key}"></canvas></div>`,
    )
}
function draw() {
    if (!run) return
    const row = run.frames.subarray(minute * 10, minute * 10 + 10)
    const fan = row[7] ? 'Fault' : row[6] ? 'On' : 'Off'
    for (const [key, , , tint, unit] of metrics) {
        const text =
            key === 6
                ? fan
                : key === 8
                  ? (row[key] / 3600000).toFixed(3)
                  : (row[key] / 1000).toFixed(1)
        $('m' + key).innerHTML = text + ' <small>' + unit + '</small>'
        spark($('s' + key), run, key, tint, minute)
    }
    $('air').innerHTML = icon('temp') + (row[1] / 1000).toFixed(1) + '°C'
    $('rh').innerHTML = icon('drop') + (row[2] / 1000).toFixed(1) + '%'
    $('fan').innerHTML = icon('fan') + 'Fan ' + fan.toLowerCase()
    $('fan').style.color =
        $('pin').style.fill =
        $('m6').style.color =
            row[7] ? 'var(--red)' : row[6] ? 'var(--green)' : 'var(--muted)'
    $('seek').value = minute
    fillRange($('seek'))
    $('time').value = clock(minute)
    $('seek').setAttribute('aria-valuetext', clock(minute) + ' · ' + reading(row))
    if (view === 'signals') plot(run, base, minute)
    else if (view === 'events') events(row[9])
    buttons()
}
function seek(m) {
    if (!run || busy) return
    requested = Math.max(0, Math.min(run.length - 1, m))
    if (!waiting) {
        waiting = true
        timeout = setTimeout(recover, 10000)
        worker.postMessage({ minute: requested })
    }
}
function connect() {
    worker = new Worker('worker.js', { type: 'module' })
    worker.onerror = recover
    worker.onmessage = receive
}
function recover() {
    clearTimeout(timeout)
    worker.terminate()
    worker = null
    waiting = false
    pause()
    if (recovering) {
        busy = false
        recovering = false
        run = null
        buttons()
        tell('Engine unavailable. Check the build and run again.')
        return
    }
    if (run) {
        connect()
        recovering = busy = true
        buttons()
        timeout = setTimeout(recover, 10000)
        worker.postMessage({ source: run.source })
        tell('Worker stopped. Restoring previous run.')
    } else {
        busy = false
        buttons()
        tell('Worker stopped. Run again to retry.')
    }
}
function receive({ data }) {
    waiting = false
    if (data.error) {
        if (recovering) return recover()
        clearTimeout(timeout)
        busy = false
        pause()
        tell(data.error)
        return
    }
    if (data.frame) {
        if (busy) return
        clearTimeout(timeout)
        minute = data.frame[0]
        if (minute !== requested) seek(requested)
        draw()
        return
    }
    clearTimeout(timeout)
    busy = recovering = false
    const initial = !run
    run = data
    $('tip').hidden = true
    save('scenario', run.source)
    $('end').textContent = clock(run.length - 1)
    $('seek').max = run.length - 1
    $('stats').textContent =
        (run.trace.length / 5).toLocaleString() +
        ' events · ' +
        run.ms.toFixed(2) +
        ' ms · Seed ' +
        config(run.source).seed
    minute = Math.min(initial ? 720 : minute, run.length - 1)
    draw()
    if (base || view === 'results') show('results')
    else if (!initial && matchMedia('(max-width:750px)').matches) scene.scrollIntoView()
}
let start, origin, animation
function pause() {
    playing = false
    cancelAnimationFrame(animation)
    $('play').innerHTML = icon('play')
    buttons()
}
function jump(m) {
    pause()
    seek(m)
}
function tick(now) {
    if (!playing) return
    const m = origin + Math.floor(((now - start) * Number($('speed').value)) / 1000)
    if (m !== requested) seek(m)
    if (m >= run.length - 1) pause()
    else animation = requestAnimationFrame(tick)
}
function play() {
    if (!run || busy) return
    if (playing) return pause()
    origin = minute === run.length - 1 ? 0 : minute
    start = performance.now()
    playing = true
    $('play').innerHTML = icon('pause')
    buttons()
    animation = requestAnimationFrame(tick)
}
$('play').onclick = play
$('speed').onchange = () => {
    origin = minute
    start = performance.now()
}
$('seek').oninput = () => jump(+$('seek').value)
$('first').onclick = () => jump(0)
$('prev').onclick = () => jump(minute - 1)
$('next').onclick = () => jump(minute + 1)
function reading(row) {
    const value = (i) => (row[i] / 1000).toFixed(3)
    return [
        'Air ' + value(1) + ' °C',
        'Probe ' + value(4) + ' °C',
        'RH ' + value(2) + '%',
        'Outdoor ' + value(3) + ' °C',
        'Sun ' + (row[5] / 10).toFixed(1) + '%',
        'Energy ' + row[8] + ' J',
        row[7] ? 'Fan fault' : row[6] ? 'Fan on' : 'Fan off',
    ].join('\n')
}
$('chart').onpointermove = (e) => {
    if (!run || e.pointerType === 'touch') return
    const m = hit(e, run.length - 1)
    const tip = $('tip')
    tip.textContent = clock(m) + '\n' + reading(run.frames.subarray(m * 10, m * 10 + 10))
    tip.hidden = false
    tip.style.left =
        Math.min(Math.max(0, e.offsetX + 15), $('chart').clientWidth - tip.offsetWidth - 8) + 'px'
}
$('chart').onpointerleave = () => ($('tip').hidden = true)
$('chart').onclick = (e) => {
    if (run) jump(hit(e, run.length - 1))
}
document.onkeydown = (e) => {
    if (e.key === 'Escape') scene.classList.remove('full')
    if (
        e.target.closest('input,button,select,textarea,summary,dialog,a') ||
        e.altKey ||
        e.ctrlKey ||
        e.metaKey
    )
        return
    if (e.key === ' ') play()
    else if (e.key === 'ArrowLeft') jump(minute - 1)
    else if (e.key === 'ArrowRight') jump(minute + 1)
    else return
    e.preventDefault()
}
function table(head, rows) {
    $('table').innerHTML =
        '<table><thead><tr>' +
        head.map((h) => '<th>' + h + '</th>').join('') +
        '</tr></thead><tbody>' +
        rows.map((r) => '<tr>' + r.map((v) => '<td>' + v + '</td>').join('') + '</tr>').join('') +
        '</tbody></table>'
}
function events(n) {
    const rows = []
    for (let i = n - 1; i >= Math.max(0, n - 100); i--) {
        const [s, id, parent, a, fan] = run.trace.subarray(i * 5, i * 5 + 5)
        const time = clock(Math.floor(s / 60)) + ':' + String(s % 60).padStart(2, '0')
        rows.push([
            `<button data-minute="${Math.ceil(s / 60)}">${time}</button>`,
            id,
            parent || '—',
            labels[a],
            fan ? 'On' : 'Off',
        ])
    }
    table(['Time · latest 100', 'ID', 'Cause', 'Event', 'Fan'], rows)
}
$('table').onclick = (e) => {
    if (e.target.dataset.minute) jump(+e.target.dataset.minute)
}
function summary(r) {
    let peak = 0,
        above = 0
    const s = config(r.source)
    for (let i = 0; i < r.length; i++) {
        const v = r.frames[10 * i + 1]
        peak = Math.max(peak, v)
        if (i && v > s.target_c * 1000) above++
    }
    return [
        peak / 1000,
        r.frames.at(-2) / 3600000,
        above,
        r.trace.length / 5,
        ...fields.map(([key]) => s[key]),
    ]
}
function results() {
    const a = summary(run),
        b = base && summary(base)
    const names = [
        'Peak temperature (°C)',
        'Fan energy (kWh)',
        'Intervals above target',
        'Events',
        ...fields.map(
            ([, name, unit, , , group]) =>
                (group === 'failure' ? 'Outage ' : '') + name + ' ' + unit,
        ),
    ]
    const fmt = (v) => Number(v.toFixed(4))
    table(
        base ? ['Measure', 'Pinned', 'Current', 'Change'] : ['Measure', 'Current'],
        names.map((name, i) =>
            base ? [name, fmt(b[i]), fmt(a[i]), fmt(a[i] - b[i])] : [name, fmt(a[i])],
        ),
    )
}
function show(id) {
    view = id
    for (const key of ['signals', 'events', 'results'])
        $(key).classList.toggle('active', id === key)
    $('graph').hidden = $('legend').hidden = id !== 'signals'
    $('table').hidden = id === 'signals'
    $('table').scrollTop = 0
    if (run && id === 'results') results()
    draw()
}
for (const key of ['signals', 'events', 'results']) $(key).onclick = () => show(key)
$('compare').onclick = () => {
    base = base ? null : run
    $('compare').classList.toggle('pinned', !!base)
    $('compare').setAttribute('aria-pressed', String(!!base))
    $('compare').innerHTML = icon('layers') + (base ? 'Unpin' : 'Compare')
    $('compare').title = base
        ? 'Remove pinned comparison'
        : 'Pin this run and compare with the next'
    tell(
        base
            ? 'Pinned. Edit parameters and run again. Dashed lines show the pinned run.'
            : 'Comparison removed',
    )
    show(base ? 'results' : 'signals')
}
$('export').onclick = () => dialog.showModal()
$('close').onclick = () => dialog.close()
function csv(values, width, header) {
    const rows = [header]
    for (let i = 0; i < values.length; i += width)
        rows.push(values.subarray(i, i + width).join(','))
    return rows.join('\n') + '\n'
}
function report(r) {
    return { source: r.source, frames: Array.from(r.frames), trace: Array.from(r.trace) }
}
dialog.querySelectorAll('[data-file]').forEach(
    (button) =>
        (button.onclick = () => {
            const type = button.dataset.file
            const file =
                type === 'arc'
                    ? run.source
                    : type === 'csv'
                      ? csv(
                            run.frames,
                            10,
                            'minute,air_mc,rh_milli,outside_mc,probe_mc,sun_milli,fan,failed,energy_j,events',
                        )
                      : type === 'trace'
                        ? csv(run.trace, 5, 'second,id,parent,action,fan')
                        : JSON.stringify({
                              version: 1,
                              current: report(run),
                              pinned: base && report(base),
                          })
            const a = document.createElement('a')
            a.download = 'greenhouse.' + (type === 'trace' ? 'trace.csv' : type)
            a.href = URL.createObjectURL(new Blob([file], { type: 'application/octet-stream' }))
            a.click()
            setTimeout(() => URL.revokeObjectURL(a.href), 1000)
            dialog.close()
        }),
)
let zoom = 1,
    x = 0,
    y = 0,
    drag
function transform() {
    $('model').style.transform = `translate(${x}px,${y}px) scale(${zoom})`
    $('fit').textContent = Math.round(zoom * 100) + '%'
}
$('zoom').firstElementChild.onclick = () => {
    zoom = Math.max(0.5, zoom - 0.25)
    transform()
}
$('zoom').lastElementChild.onclick = () => {
    zoom = Math.min(3, zoom + 0.25)
    transform()
}
$('fit').onclick = () => {
    x = y = 0
    zoom = 1
    transform()
}
$('expand').onclick = () => scene.classList.toggle('full')
$('stage').onpointerdown = (e) => {
    if (e.target.closest('button')) return
    drag = [e.clientX - x, e.clientY - y]
    $('stage').setPointerCapture(e.pointerId)
}
$('stage').onpointermove = (e) => {
    if (!drag) return
    x = e.clientX - drag[0]
    y = e.clientY - drag[1]
    transform()
}
$('stage').onlostpointercapture = () => (drag = null)
legend(draw)
new ResizeObserver(draw).observe($('graph'))
theme(load('theme') === 'light')
buttons()
connect()
async function example(path) {
    const response = await fetch(path)
    if (!response.ok) throw Error(path)
    const source = await response.text()
    if (!config(source)) throw Error(path)
    return source
}
try {
    defaults = await example('greenhouse.arc')
    const saved = load('scenario')
    setDraft(saved && saved.length <= 512 ? saved : defaults)
    execute()
} catch {
    $('run').disabled = false
    $('run').textContent = 'Retry opening greenhouse.arc'
    $('run').onclick = () => location.reload()
}
