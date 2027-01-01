// Owns one world. The page never touches the engine directly, so a heavy or
// hostile scenario can only stall this thread, and the page can replace it.

const marks = 64; // rewind points per run
const memoryCap = 192 * 1024 * 1024;

let e; // engine exports
let world = 0;
let key = 0;
let about;
let end = 0;
let changes = []; // {name, value, at}: at in ns, as the engine booked it
let points = []; // {t, image, count}: count = changes already booked
let pointEvery = 1; // ns
let over = false; // the run reached its end or stopped itself
let goal = null; // {until, pace, from, began}
let slice = 400;
let wall = 0; // ms in the engine, over every replay
let handled = 0; // handler runs in that time
let covered = 0; // simulated seconds in that time
let saveMs = 0;
let rewindMs = 0;

const ns = (t) => Math.round(t * 1e9); // whole nanoseconds, as the engine counts

const encoder = new TextEncoder();
const decoder = new TextDecoder();
const view = (at, size) => new Uint8Array(e.memory.buffer, at, size);

function put(text, use) {
    const bytes = encoder.encode(text);
    const at = e.arc_take(bytes.length);
    view(at, bytes.length).set(bytes);
    try {
        return use(at, bytes.length);
    } finally {
        e.arc_give(at);
    }
}

function say(call) {
    call(world);
    return JSON.parse(decoder.decode(view(e.arc_text(world), e.arc_size(world))));
}

function openWorld(source, sets, seed) {
    if (world) {
        e.arc_close(world);
    }
    world = put(source, (at, size) => put(sets || "", (b, n) => e.arc_open(at, size, b, n, seed ?? -1, 0, 0)));
    return e.arc_ready(world) ? null : say(e.arc_fault);
}

function mark() {
    const begin = performance.now();
    const size = e.arc_save(world);
    const image = view(e.arc_image(world), size).slice();
    saveMs = performance.now() - begin;
    points.push({ t: e.arc_now(world), image, count: changes.length });
    let held = points.reduce((sum, p) => sum + p.image.length, 0);
    while (held > memoryCap && points.length > 2) {
        // Thin out evenly; the first point always stays.
        points = points.filter((p, i) => i === 0 || i % 2 === 0 || i === points.length - 1);
        pointEvery *= 2;
        const now = points.reduce((sum, p) => sum + p.image.length, 0);
        if (now === held) {
            break;
        }
        held = now;
    }
}

function book(change) {
    return put(change.name, (at, size) => e.arc_poke(world, at, size, change.value, change.at));
}

// Returns to the nearest rewind point at or before `t`.
function back(t) {
    const begin = performance.now();
    over = false;
    const point = points.filter((p) => p.t <= t && p.count <= changes.length).at(-1) ?? points[0];
    const at = e.arc_take(point.image.length);
    view(at, point.image.length).set(point.image);
    e.arc_restore(world, at, point.image.length);
    e.arc_give(at);
    for (const change of changes.slice(point.count)) {
        book(change);
    }
    rewindMs = performance.now() - begin;
}

function rows() {
    const size = e.arc_rows_size(world);
    const out = new Float64Array(e.memory.buffer, e.arc_rows(world), size).slice();
    e.arc_rows_clear(world);
    return out;
}

function report(more = {}) {
    const data = rows();
    const width = about.columns.length + 1;
    const sample = new Float64Array(e.memory.buffer, e.arc_sample(world), width).slice();
    postMessage(
        {
            type: "data",
            key,
            rows: data,
            sample,
            notes: say(e.arc_notes),
            now: e.arc_now(world),
            report: say(e.arc_report),
            ended: over,
            changes,
            stats: {
                wall,
                handled,
                covered,
                saveMs,
                rewindMs,
                evals: e.arc_evals(world),
                bytes: e.arc_bytes(world),
                points: points.length,
                held: points.reduce((sum, p) => sum + p.image.length, 0),
                heap: e.memory.buffer.byteLength,
            },
            ...more,
        },
        [data.buffer, sample.buffer],
    );
}

// Runs for up to `ms` of real time. Returns the engine's status.
function work(until, ms) {
    const begin = performance.now();
    const from = e.arc_now(world);
    const ran = e.arc_events(world);
    const last = ns(until);
    let status = 0;
    for (;;) {
        const next = (Math.floor(ns(e.arc_now(world)) / pointEvery + 1e-9) + 1) * pointEvery;
        const target = Math.min(last, next);
        const stop = target / 1e9;
        const lap = performance.now();
        status = e.arc_run(world, stop, slice);
        const took = performance.now() - lap;
        if (status === 2) {
            slice = took < 2 ? slice * 2 : took > 8 ? Math.max(1, slice >> 1) : slice;
        }
        if (status === 0 && target === next && (points.at(-1)?.t ?? -1) < stop) {
            mark();
        }
        if (status >= 3 || status === 1 || (status === 0 && target >= last) || performance.now() - begin >= ms) {
            break;
        }
    }
    wall += performance.now() - begin;
    handled += e.arc_events(world) - ran;
    covered += e.arc_now(world) - from;
    return status;
}

const loop = new MessageChannel();
let queued = false;
function wake(delay = 0) {
    if (!queued) {
        queued = true;
        delay ? setTimeout(() => loop.port2.postMessage(0), delay) : loop.port2.postMessage(0);
    }
}
loop.port1.onmessage = () => {
    queued = false;
    if (!goal || !world) {
        return;
    }
    try {
        const paced = goal.pace > 0;
        const target = paced ? Math.min(goal.until, goal.from + ((performance.now() - goal.began) / 1000) * goal.pace) : goal.until;
        const status = work(target, 28);
        const now = e.arc_now(world);
        const done = status >= 3 || (status === 0 && ns(now) >= ns(goal.until));
        over = done && (status === 3 || (status === 0 && ns(now) >= ns(end)));
        const seeking = goal.seeking;
        if (done) {
            goal = null;
        }
        report({ playing: !done, failed: status === 4, seeking });
        if (!done) {
            wake(paced ? 12 : 0);
        }
    } catch (error) {
        goal = null;
        world = 0;
        postMessage({ type: "crash", key, message: String(error.message ?? error) });
    }
};

const handlers = {
    async boot({ module }) {
        const instance = await WebAssembly.instantiate(module, {
            env: {
                panic(at, size) {
                    throw new Error(decoder.decode(view(at, size)));
                },
            },
        });
        e = instance.exports;
        postMessage({ type: "ready" });
    },
    open(m) {
        goal = null;
        key = m.key;
        changes = [];
        points = [];
        wall = handled = covered = 0;
        over = false;
        const begin = performance.now();
        const fault = openWorld(m.source, m.sets, m.seed);
        if (fault) {
            world = 0;
            postMessage({ type: "opened", key, fault });
            return;
        }
        about = say(e.arc_describe);
        end = m.until ?? about.span;
        pointEvery = Math.max(1, Math.round((end * 1e9) / marks));
        e.arc_trace(world, m.trace ? 1 : 0);
        mark();
        // Changes recorded with an opened run are booked before it starts.
        for (const change of m.changes ?? []) {
            const at = book(change);
            at >= 0 && changes.push({ ...change, at });
        }
        postMessage({ type: "opened", key, about, ms: performance.now() - begin });
        report({ playing: false });
    },
    play({ until, pace }) {
        goal = { until: until ?? end, pace: pace ?? 0, from: e.arc_now(world), began: performance.now() };
        wake();
    },
    pause() {
        goal = null;
        report({ playing: false });
    },
    step() {
        goal = null;
        const status = e.arc_run(world, end, 1);
        over = status === 0 || status === 3;
        report({ playing: false, failed: status === 4 });
    },
    seek({ t }) {
        if (t < e.arc_now(world)) {
            back(t);
        }
        goal = { until: t, pace: 0, seeking: true };
        wake();
    },
    // A change now starts a new timeline: later changes no longer apply.
    change({ name, value }) {
        goal = null;
        const now = e.arc_now(world);
        const kept = changes.filter((c) => c.at <= ns(now) + 0.5);
        if (kept.length < changes.length) {
            changes = kept;
            back(now);
            e.arc_rows_clear(world);
            work(now, Infinity);
            rows();
        }
        points = points.filter((p) => p.t <= now && p.count <= changes.length);
        over = false;
        const change = { name, value, at: -1 };
        change.at = book(change);
        if (change.at >= 0) {
            changes.push(change);
        }
        report({ playing: false, branched: now, refused: change.at < 0 ? name : undefined });
    },
    trace({ on }) {
        e.arc_trace(world, on ? 1 : 0);
    },
    // One headless run for the sweep pool.
    trial({ id, source, sets, seed }) {
        const fault = openWorld(source, sets, seed);
        if (fault) {
            world = 0;
            postMessage({ type: "trial", id, fault: fault.message });
            return;
        }
        const { span } = say(e.arc_describe);
        for (let status = 1; status === 1;) {
            status = e.arc_run(world, span, 0);
            e.arc_rows_clear(world);
        }
        postMessage({ type: "trial", id, report: say(e.arc_report) });
    },
};

onmessage = async ({ data }) => {
    if (!world && !["boot", "open", "trial"].includes(data.type)) {
        return;
    }
    try {
        await handlers[data.type](data);
    } catch (error) {
        goal = null;
        world = 0;
        postMessage({ type: "crash", key, id: data.id, message: String(error.message ?? error) });
    }
};
