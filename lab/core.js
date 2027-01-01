// Shared state, the engine client and small helpers. The scenario text is the
// single source of truth; every view is drawn from it and from run data.

const $ = (selector, root = document) => root.querySelector(selector);
const $$ = (selector, root = document) => [...root.querySelectorAll(selector)];

// h("button.small", {onclick}, "text", child): builds DOM without HTML strings,
// so scenario text can never inject markup.
function h(tag, attrs = {}, ...children) {
    const [name, ...classes] = tag.split(".");
    const svg = ["svg", "g", "path", "rect", "circle", "text", "line", "title", "defs", "marker"].includes(name);
    const el = svg ? document.createElementNS("http://www.w3.org/2000/svg", name) : document.createElement(name || "div");
    if (classes.length) {
        el.setAttribute("class", classes.join(" "));
    }
    for (const [k, v] of Object.entries(attrs)) {
        if (k.startsWith("on")) {
            el.addEventListener(k.slice(2), v);
        } else if (["value", "checked", "disabled", "selected", "hidden"].includes(k) && !svg) {
            el[k] = v;
        } else if (k.startsWith("aria-") && typeof v === "boolean") {
            el.setAttribute(k, String(v));
        } else if (v !== null && v !== undefined && v !== false) {
            el.setAttribute(k, v === true ? "" : v);
        }
    }
    el.append(...children.flat().filter((c) => c !== null && c !== undefined && c !== false));
    return el;
}

const focusable = "button,input,select,a,[tabindex]";

// Redraws a panel. Keyboard focus stays on the same control, or on the one that
// took its place.
function fill(el, ...children) {
    const was = el.contains(document.activeElement) ? document.activeElement : null;
    const nth = was ? $$(focusable, el).indexOf(was) : -1;
    const name = was?.getAttribute("aria-label");
    el.replaceChildren(...children.flat().filter(Boolean));
    if (was) {
        const now = $$(focusable, el);
        const next = now.find((e) => (was.id ? e.id === was.id : name && e.tagName === was.tagName && e.getAttribute("aria-label") === name)) ?? now[Math.min(nth, now.length - 1)];
        next?.focus({ preventScroll: true });
    }
}

// ---- storage: everything stays in this browser ---------------------------

const store = {
    get(name, otherwise) {
        try {
            return JSON.parse(localStorage.getItem(`arc.${name}`)) ?? otherwise;
        } catch {
            return otherwise;
        }
    },
    set(name, value) {
        try {
            localStorage.setItem(`arc.${name}`, JSON.stringify(value));
            return true;
        } catch {
            return false;
        }
    },
};

// ---- numbers and time ----------------------------------------------------

function fmt(x, digits = 4) {
    if (x === undefined || Number.isNaN(x)) {
        return "–";
    }
    if (x === 0) {
        return "0";
    }
    const size = Math.abs(x);
    if (size >= 1e6 || size < 1e-3) {
        return x.toExponential(Math.max(0, digits - 2)).replace("e+", "e").replace("-", "−");
    }
    const text = Number(x.toPrecision(digits)).toString();
    return text.replace("-", "−");
}

const grouped = (n) => Math.round(n).toLocaleString("en-US");
const fmtBytes = (n) => (n < 1024 ? `${n} B` : n < 1048576 ? `${fmt(n / 1024, 3)} kB` : `${fmt(n / 1048576, 3)} MB`);

const timeUnits = [
    [86400, "d"],
    [3600, "h"],
    [60, "min"],
    [1, "s"],
    [1e-3, "ms"],
    [1e-6, "µs"],
    [1e-9, "ns"],
];

// The unit that suits an axis covering `span` seconds.
const timeUnit = (span) => timeUnits.find(([size]) => span >= size * 2.5) ?? timeUnits.at(-1);

// 130 500 s → "1 d 12 h 15 min"; three parts at most.
function fmtTime(t) {
    if (t < 60) {
        const [size, unit] = timeUnits.find(([s]) => t >= s) ?? [1, "s"];
        return `${fmt(t / size, 5)} ${unit}`;
    }
    const out = [];
    let rest = Math.round(t);
    for (const [size, unit] of timeUnits.slice(0, 4)) {
        const n = Math.floor(rest / size);
        rest -= n * size;
        if (n && out.length < 3) {
            out.push(`${n} ${unit}`);
        }
    }
    return out.join(" ");
}

// Exact enough to tell neighbors apart in a list: "1 d 08:57:35".
function fmtClock(t) {
    if (t < 60) {
        return fmtTime(t);
    }
    const whole = Math.floor(t + 1e-9);
    const two = (n) => String(n).padStart(2, "0");
    const rest = t - whole > 1e-6 && t < 3600 ? (t - whole).toFixed(3).slice(1) : "";
    const day = whole >= 86400 ? `${Math.floor(whole / 86400)} d ` : "";
    return `${day}${two(Math.floor(whole / 3600) % 24)}:${two(Math.floor(whole / 60) % 60)}:${two(whole % 60)}${rest}`;
}

const inUnit = (si, u) => (si - (u.shift ?? 0)) / (u.scale || 1);
const toSi = (x, u) => x * (u.scale || 1) + (u.shift ?? 0);
const withUnit = (si, u, digits) => `${fmt(inUnit(si, u), digits)}${u.unit && u.unit !== "1" ? ` ${u.unit}` : ""}`;

// ---- source text ---------------------------------------------------------

// The engine reports byte offsets; the page works in UTF-16.
function charAt(source, byte) {
    if (S.ascii) {
        return byte;
    }
    return new TextDecoder().decode(new TextEncoder().encode(source).subarray(0, byte)).length;
}

const slice = (span) => S.compiled.slice(charAt(S.compiled, span.at), charAt(S.compiled, span.end));

// Spans belong to the text that compiled. Applied to any other text they would
// cut it in the wrong place.
function inStep() {
    if (S.about && S.source === S.compiled) {
        return true;
    }
    toast(S.fault ? `Fix line ${S.fault.line} in the code first` : "Still compiling; try again in a moment");
    return false;
}

function replaceSpan(span, text, label) {
    if (!inStep()) {
        return;
    }
    const from = charAt(S.source, span.at);
    const to = charAt(S.source, span.end);
    edit(S.source.slice(0, from) + text + S.source.slice(to), label);
}

// ---- state ---------------------------------------------------------------

const S = {
    source: "",
    ascii: true,
    project: { id: "", name: "", builtin: true },
    layout: {},
    about: null, // description of the last scenario that compiled
    compiled: "", // its text
    preset: [], // changes that came with an opened run
    fault: null,
    key: 0,
    now: 0,
    playing: false,
    played: false,
    ended: false,
    sample: null,
    report: null,
    stats: null,
    notes: [],
    changes: [],
    trace: null,
    runs: [],
    selected: null,
    shown: [], // names of plotted signals; the index is the color slot
    view: null, // visible time range of the scope
    hover: null,
    cursors: [],
    causes: false,
    sets: "",
    seed: null,
};

const listeners = {};
const on = (names, fn) => names.split(" ").forEach((n) => (listeners[n] ??= []).push(fn));
const queuedEvents = new Set();
let frame = 0;
// Coalesces redraws: at most one per animation frame.
function emit(...names) {
    names.forEach((n) => queuedEvents.add(n));
    frame ||= requestAnimationFrame(() => {
        frame = 0;
        const list = [...queuedEvents];
        queuedEvents.clear();
        const seen = new Set(list.flatMap((n) => listeners[n] ?? []));
        seen.forEach((fn) => fn());
    });
}

class Trace {
    constructor(width) {
        this.width = width;
        this.n = 0;
        this.room = 1024;
        this.cols = Array.from({ length: width }, () => new Float64Array(this.room));
    }
    // Appends rows after the last one; rows already held are replays.
    push(rows) {
        const count = rows.length / this.width;
        if (this.n + count > this.room) {
            while (this.n + count > this.room) {
                this.room *= 2;
            }
            this.cols = this.cols.map((c) => {
                const bigger = new Float64Array(this.room);
                bigger.set(c.subarray(0, this.n));
                return bigger;
            });
        }
        for (let r = 0; r < count; r += 1) {
            if (this.n && rows[r * this.width] <= this.cols[0][this.n - 1]) {
                continue;
            }
            for (let c = 0; c < this.width; c += 1) {
                this.cols[c][this.n] = rows[r * this.width + c];
            }
            this.n += 1;
        }
    }
    // First row later than `t`.
    after(t) {
        let low = 0;
        let high = this.n;
        while (low < high) {
            const mid = (low + high) >> 1;
            if (this.cols[0][mid] <= t) {
                low = mid + 1;
            } else {
                high = mid;
            }
        }
        return low;
    }
    // A copy up to `t`; finished runs keep the original.
    upTo(t) {
        const out = new Trace(this.width);
        out.n = this.after(t);
        out.room = Math.max(1024, out.n);
        out.cols = this.cols.map((c) => {
            const copy = new Float64Array(out.room);
            copy.set(c.subarray(0, out.n));
            return copy;
        });
        return out;
    }
}

const column = (name) => S.about.columns.findIndex((c) => c.name === name);
// Value of a column at the playhead; SI.
const valueNow = (name) => {
    const at = S.about ? column(name) : -1;
    return at < 0 || !S.sample ? undefined : S.sample[at + 1];
};

// ---- history -------------------------------------------------------------

const history = { past: [], future: [], stamp: 0 };
const shot = (label) => ({ source: S.source, layout: structuredClone(S.layout), label });

function remember(label) {
    const now = performance.now();
    // Typing within a second is one step.
    if (label === "typing" && history.past.at(-1)?.label === "typing" && now - history.stamp < 1000) {
        history.stamp = now;
        return;
    }
    history.stamp = now;
    history.past.push(shot(label));
    history.past.length > 300 && history.past.shift();
    history.future = [];
}

function travel(from, to, word) {
    const past = from.pop();
    if (!past) {
        toast(`Nothing to ${word}`);
        return;
    }
    to.push(shot(past.label));
    S.layout = past.layout;
    const changed = past.source !== S.source;
    S.source = past.source;
    S.preset = [];
    history.stamp = 0;
    if (changed) {
        reopen();
    }
    emit("source", "layout");
}
const undo = () => travel(history.past, history.future, "undo");
const redo = () => travel(history.future, history.past, "redo");

function edit(source, label = "edit") {
    if (source === S.source) {
        return;
    }
    remember(label);
    S.source = source;
    S.preset = [];
    emit("source");
    clearTimeout(edit.timer);
    edit.timer = setTimeout(reopen, label === "typing" ? 350 : 0);
}

// ---- engine client -------------------------------------------------------

const engine = {
    module: null,
    worker: null,
    async boot() {
        const raw = Uint8Array.from(atob(ARC_WASM), (c) => c.charCodeAt(0));
        const plain = new Response(new Blob([raw]).stream().pipeThrough(new DecompressionStream("gzip")));
        this.module = await WebAssembly.compile(await plain.arrayBuffer());
        this.url = URL.createObjectURL(new Blob([ARC_WORKER], { type: "text/javascript" }));
        await this.start();
    },
    spawn(listen) {
        const worker = new Worker(this.url);
        return new Promise((ready, refuse) => {
            worker.onerror = (event) => refuse(new Error(event.message));
            worker.onmessage = ({ data }) => (data.type === "ready" ? ready(worker) : listen(data));
            worker.postMessage({ type: "boot", module: this.module });
        });
    },
    async start() {
        this.worker?.terminate();
        this.worker = null;
        this.worker = await this.spawn(receive);
    },
    send(message) {
        this.worker?.postMessage(message);
    },
};

function reopen() {
    clearTimeout(edit.timer);
    S.ascii = /^[\x00-\x7f]*$/.test(S.source);
    S.key += 1;
    S.project.builtin || saveProject();
    clearTimeout(reopen.guard);
    // A compile has limits of its own; this only guards against the unforeseen.
    reopen.guard = setTimeout(() => restart("The engine did not answer and was restarted."), 20000);
    engine.send({ type: "open", key: S.key, source: S.source, sets: S.sets, seed: S.seed, changes: S.preset, trace: S.causes });
    reopen.source = S.source;
}

async function restart(why) {
    clearTimeout(reopen.guard);
    toast(why);
    S.playing = false;
    await engine.start();
    emit("run");
}

function receive(m) {
    if (m.key !== S.key) {
        return;
    }
    if (m.type === "crash") {
        S.fault = { message: `engine: ${m.message}`, line: 0, at: 0 };
        restart(`The engine stopped: ${m.message}`);
        emit("about", "run");
        return;
    }
    if (m.type === "opened") {
        clearTimeout(reopen.guard);
        S.playing = false;
        S.fault = m.fault ?? null;
        if (m.about) {
            const before = S.about;
            S.about = m.about;
            S.compiled = reopen.source;
            S.compileMs = m.ms;
            S.trace = new Trace(m.about.columns.length + 1);
            S.notes = [];
            S.changes = [];
            S.now = 0;
            S.played = S.ended = false;
            S.recorded = false;
            S.cursors = [];
            if (before?.span !== m.about.span) {
                S.view = null;
            }
            S.shown = S.shown.map((n) => (n && column(n) >= 0 ? n : null));
            if (!S.shown.some(Boolean)) {
                S.shown = suggestSignals();
            }
        }
        emit("about", "run", "data");
        const waiting = S.waiting;
        S.waiting = null;
        waiting && !S.fault && setParam(...waiting);
        return;
    }
    if (m.branched !== undefined) {
        S.trace = S.trace.upTo(m.branched);
        S.notes = S.notes.filter((n) => n.t <= m.branched);
        S.recorded = false;
    }
    m.refused && toast(`${m.refused} cannot take that value: outside its range, or fixed during a run`);
    S.trace.push(m.rows);
    const last = S.notes.at(-1)?.id ?? -1;
    for (const note of m.notes) {
        if (note.id > last) {
            S.notes.push(note);
        }
    }
    if (S.notes.length > 250000) {
        S.notes.splice(0, S.notes.length - 200000);
        S.forgot = true;
    }
    const was = [S.playing, S.ended, S.now > 0].join();
    Object.assign(S, { now: m.now, sample: m.sample, report: m.report, stats: m.stats, changes: m.changes, playing: Boolean(m.playing) });
    S.played ||= m.now > 0;
    S.ended = Boolean(m.ended);
    if (S.ended && S.now > 0) {
        recordRun();
    }
    const now = [S.playing, S.ended, S.now > 0].join();
    emit("data", ...(was !== now || m.seeking || m.failed || m.branched !== undefined ? ["run"] : []));
}

// ---- transport -----------------------------------------------------------

const atEnd = () => S.about && (S.ended || S.report?.status === "failed");
const ready = () => S.about && !S.fault;

function play() {
    if (!ready()) {
        toast(S.fault ? `Fix line ${S.fault.line} first` : "No scenario is open");
        return;
    }
    if (atEnd()) {
        engine.send({ type: "seek", t: 0 });
    }
    const seconds = Number($("#pace").value);
    S.playing = true;
    engine.send({ type: "play", pace: seconds < 0 ? 1 : seconds > 0 ? S.about.span / seconds : 0 });
    emit("run");
}
const pause = () => engine.send({ type: "pause" });
const toggle = () => (S.playing ? pause() : play());
const step = () => ready() && engine.send({ type: "step" });
function seek(t) {
    if (ready()) {
        S.playing = false;
        engine.send({ type: "seek", t: Math.min(Math.max(0, t), S.about.span) });
        emit("run");
    }
}

// A change before the start edits the scenario. Later it is an event in this
// run, so the run stays reproducible.
function setParam(given, si) {
    if (!S.fault && S.source !== S.compiled) {
        S.waiting = [given, si]; // a held arrow key outruns the compiler
        return;
    }
    const param = S.about.params.find((p) => p.name === given.name);
    if (!param || (S.now === 0 && !inStep())) {
        return;
    }
    if (S.now === 0 && param.literal) {
        S.sets = S.sets.split("\n").filter((l) => l && !l.startsWith(`${param.name}=`)).join("\n");
        const unit = param.unit && param.unit !== "1" ? ` ${param.unit}` : "";
        const shown = Number(inUnit(si, param).toPrecision(12));
        replaceSpan(param, `${shown}${unit}`, `set ${param.name}`);
    } else {
        changeNow(param.name, si);
    }
}

function changeNow(name, si) {
    engine.send({ type: "change", name, value: si });
}

// ---- runs ----------------------------------------------------------------

// Keeps finished runs for comparison. Identical runs are kept once.
function recordRun() {
    if (S.recorded || !S.report) {
        return;
    }
    S.recorded = true;
    const { digest } = S.report;
    if (S.runs.some((r) => r.digest === digest && r.project === S.project.id)) {
        return;
    }
    S.runCount = (S.runCount ?? 0) + 1;
    S.runs.push({
        name: `Run ${S.runCount}`,
        project: S.project.id,
        digest,
        report: S.report,
        params: Object.fromEntries(S.about.params.map((p) => [p.name, p])),
        changes: S.changes,
        columns: S.about.columns,
        trace: S.trace,
        source: S.compiled,
        sets: S.sets,
        seed: S.seed,
        overlay: false,
    });
    const extra = S.runs.length - 12;
    extra > 0 && S.runs.splice(0, extra);
    emit("runs");
}

// ---- projects ------------------------------------------------------------

const projects = () => store.get("projects", []);

function saveProject() {
    const list = projects().filter((p) => p.id !== S.project.id);
    list.unshift({ id: S.project.id, name: S.project.name, source: S.source, sets: S.sets, seed: S.seed, preset: S.preset, saved: Date.now() });
    if (!store.set("projects", list)) {
        toast("This browser refused to store the project; export it instead");
    }
}

const nothing = { title: "", span: 0, seed: 1, columns: [], params: [], faults: [], measures: [], items: [], parts: [], links: [], slots: 0, islands: 0 };

function openProject(project) {
    store.set(`layout.${S.project.id}`, S.layout);
    S.project = { id: project.id, name: project.name, builtin: Boolean(project.builtin) };
    S.source = project.source;
    S.layout = store.get(`layout.${project.id}`, {});
    S.sets = project.sets ?? "";
    S.seed = project.seed ?? null;
    S.preset = project.preset ?? [];
    S.waiting = null;
    S.selected = null;
    S.shown = [];
    S.view = null;
    // Nothing of the last project may stay on screen, even if this one fails.
    Object.assign(S, { about: nothing, compiled: "", fault: null, report: null, sample: null, stats: null, trace: new Trace(1), notes: [], changes: [], cursors: [], now: 0, playing: false, played: false, ended: false });
    history.past = [];
    history.future = [];
    store.set("last", project.id);
    reopen();
    emit("source", "project", "layout", "runs", "about", "data", "run");
}

// Editing an example works on a copy, so the examples stay intact.
function own() {
    if (S.project.builtin) {
        const from = S.project.id;
        S.project = { id: `p${Date.now().toString(36)}`, name: `${S.project.name} (my copy)`, builtin: false };
        S.runs.forEach((r) => r.project === from && (r.project = S.project.id));
        sweep.project === from && (sweep.project = S.project.id);
        store.set("last", S.project.id);
        emit("project", "runs");
    }
}
on("source", () => {
    const example = ARC_SCENARIOS.find((s) => s.id === S.project.id);
    if (example && example.source !== S.source) {
        own();
    }
});
on("layout", () => store.set(`layout.${S.project.id}`, S.layout));

// Signals a newcomer wants to see: whatever the measures are about, then states.
function suggestSignals() {
    const columns = S.about.columns.filter((c) => !c.name.includes("["));
    const text = S.source;
    const measured = [...text.matchAll(/^measure\s+\w+[^=]*=\s*\w+\(([\w.]+)\)/gm)].map((m) => m[1]);
    const names = (test) => columns.filter(test).map((c) => c.name);
    const known = new Set(names(() => true));
    const inPart = names((c) => c.kind === "state" && c.name.includes("."));
    const picks = [...inPart.filter((n) => measured.includes(n)), ...inPart, ...measured.filter((n) => known.has(n)), ...names((c) => c.kind === "state"), ...known];
    return [...new Set(picks)].slice(0, 3);
}

function toast(text) {
    const el = $("#toast");
    el.textContent = text;
    el.hidden = false;
    clearTimeout(toast.timer);
    toast.timer = setTimeout(() => (el.hidden = true), 5000);
}

function download(name, body, type = "text/plain") {
    const url = URL.createObjectURL(new Blob([body], { type }));
    h("a", { href: url, download: name }).click();
    setTimeout(() => URL.revokeObjectURL(url), 10000);
}
