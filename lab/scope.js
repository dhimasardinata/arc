// Oscilloscope and logic analyzer on one time axis. Signals that share a unit
// share a lane; two-valued signals become logic traces below.

const scope = { lanes: [], drag: null };
const scopeLeft = 64;
const scopeRight = 14;
const scopeTop = 6;
const axisHeight = 22;
const digitalHeight = 26;

const css = (name) => getComputedStyle(document.documentElement).getPropertyValue(name).trim();
const span = () => S.about?.span || 1;
const viewRange = () => S.view ?? [0, span()];

function isDigital(at) {
    if (S.about.columns[at].kind === "fault") {
        return true;
    }
    if (S.about.columns[at].unit) {
        return false;
    }
    // Decided from the data, remembered until the run is replaced.
    const col = S.trace.cols[at + 1];
    const seen = (S.trace.digital ??= []);
    const state = (seen[at] ??= { n: 0, yes: true });
    for (; state.yes && state.n < S.trace.n; state.n += 1) {
        state.yes = col[state.n] === 0 || col[state.n] === 1;
    }
    return state.yes && S.trace.n > 1;
}

function niceTicks(low, high, count) {
    const raw = (high - low) / Math.max(1, count);
    const power = 10 ** Math.floor(Math.log10(raw));
    const size = [1, 2, 5, 10].map((m) => m * power).find((s) => s >= raw * 0.999) ?? raw;
    const out = [];
    for (let i = Math.ceil(low / size - 1e-9); i * size <= high + size * 1e-9 && out.length < 50; i += 1) {
        out.push(i * size);
    }
    return { ticks: out, size };
}

// Time ticks land on round hours and minutes, not on round decimals of a day.
function timeTicks(a, b, width) {
    const want = (b - a) / Math.max(2, width / 90);
    const steps = [60, 120, 300, 600, 1200, 1800, 3600, 7200, 10800, 21600, 43200, 86400, 172800, 432000, 864000, 2592000];
    const size = want < 30 ? niceTicks(a, b, Math.max(2, width / 90)).size : (steps.find((s) => s >= want) ?? niceTicks(a, b, width / 90).size);
    const out = [];
    for (let i = Math.ceil(a / size - 1e-9); i * size <= b + size * 1e-9 && out.length < 100; i += 1) {
        out.push(i * size);
    }
    const [unit, name] = timeUnits.find(([u]) => Math.max(Math.abs(b), size) >= u * 2.5 && Math.abs(Math.round((size / u) * 1000) - (size / u) * 1000) < 1e-6) ?? timeUnit(b);
    // Enough digits to tell one tick from the next.
    const digits = Math.min(15, Math.max(6, Math.ceil(Math.log10(Math.max(Math.abs(b), size) / size)) + 2));
    return { ticks: out, label: (t) => `${Number((t / unit).toPrecision(digits))} ${name}` };
}

function planLanes() {
    const byUnit = new Map();
    const digital = [];
    S.shown.forEach((name, slot) => {
        const at = name ? column(name) : -1;
        if (at < 0) {
            return;
        }
        const c = S.about.columns[at];
        const signal = { name, at, slot, c };
        if (isDigital(at)) {
            digital.push(signal);
        } else {
            const key = c.unit || name;
            byUnit.has(key) ? byUnit.get(key).push(signal) : byUnit.set(key, [signal]);
        }
    });
    return { analog: [...byUnit.values()], digital };
}

// One pixel column draws its minimum and maximum, so no spike disappears.
function tracePath(g, trace, at, from, to, x, y) {
    const time = trace.cols[0];
    const col = trace.cols[at + 1];
    const first = Math.max(0, trace.after(from) - 1);
    const last = Math.min(trace.n, trace.after(to) + 1);
    g.beginPath();
    if (last - first < 3000) {
        for (let i = first; i < last; i += 1) {
            i === first ? g.moveTo(x(time[i]), y(col[i])) : g.lineTo(x(time[i]), y(col[i]));
        }
    } else {
        let px = Math.floor(x(time[first]));
        let low = col[first];
        let high = low;
        g.moveTo(px, y(low));
        for (let i = first; i < last; i += 1) {
            const at2 = Math.floor(x(time[i]));
            if (at2 !== px) {
                g.lineTo(px, y(low));
                g.lineTo(px, y(high));
                px = at2;
                low = high = col[i];
                g.lineTo(px, y(low));
            } else {
                low = Math.min(low, col[i]);
                high = Math.max(high, col[i]);
            }
        }
        g.lineTo(px, y(low));
        g.lineTo(px, y(high));
    }
}

function bounds(signals, from, to) {
    let low = Infinity;
    let high = -Infinity;
    const look = (trace, at) => {
        const col = trace.cols[at + 1];
        const last = Math.min(trace.n, trace.after(to) + 1);
        for (let i = Math.max(0, trace.after(from) - 1); i < last; i += 1) {
            const v = col[i];
            low = v < low ? v : low;
            high = v > high ? v : high;
        }
    };
    for (const s of signals) {
        look(S.trace, s.at);
        for (const run of overlays()) {
            const at = run.columns.findIndex((c) => c.name === s.name);
            at >= 0 && look(run.trace, at);
        }
    }
    return [low, high];
}

const overlays = () => S.runs.filter((r) => r.overlay && r.project === S.project.id && r.trace !== S.trace);

function drawScope() {
    const canvas = $("#scope");
    const box = canvas.getBoundingClientRect();
    if (!box.width || !S.about) {
        return;
    }
    const dpr = devicePixelRatio || 1;
    if (canvas.width !== Math.round(box.width * dpr) || canvas.height !== Math.round(box.height * dpr)) {
        canvas.width = Math.round(box.width * dpr);
        canvas.height = Math.round(box.height * dpr);
    }
    const { analog, digital } = planLanes();
    // In a short pane the lanes keep a readable height and the panel scrolls.
    canvas.parentElement.style.minHeight = `${scopeTop + axisHeight + digital.length * digitalHeight + analog.length * 62}px`;
    const g = canvas.getContext("2d");
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
    const ink = css("--ink");
    const faint = css("--ink-2");
    const grid = css("--grid");
    const colors = [1, 2, 3, 4, 5, 6, 7, 8].map((i) => css(`--series-${i}`));
    g.clearRect(0, 0, box.width, box.height);
    g.font = `11px ${css("--sans")}`;
    g.textBaseline = "middle";
    g.lineJoin = g.lineCap = "round";
    const [a, b] = viewRange();
    const w = box.width - scopeLeft - scopeRight;
    const x = (t) => scopeLeft + ((t - a) / (b - a)) * w;
    scope.x = x;
    scope.width = w;
    const bottom = box.height - axisHeight;
    const room = bottom - scopeTop - digital.length * digitalHeight;
    const gap = 16;
    const laneHeight = analog.length ? Math.max(36, room / analog.length - gap) : 0;
    scope.lanes = [];

    const time = timeTicks(a, b, w);
    g.strokeStyle = grid;
    g.fillStyle = faint;
    g.lineWidth = 1;
    g.textAlign = "center";
    for (const t of time.ticks) {
        const px = Math.round(x(t)) + 0.5;
        g.beginPath();
        g.moveTo(px, scopeTop);
        g.lineTo(px, bottom);
        g.stroke();
        const label = time.label(t);
        const half = g.measureText(label).width / 2;
        g.fillText(label, Math.min(Math.max(px, half + 2), box.width - half - 2), bottom + 12);
    }

    let top = scopeTop;
    for (const signals of analog) {
        const u = signals[0].c;
        let [low, high] = bounds(signals, a, b);
        if (!(low <= high)) {
            const now = signals.map((s) => S.sample?.[s.at + 1] ?? 0);
            low = Math.min(...now);
            high = Math.max(...now);
        }
        let lo = inUnit(low, u);
        let hi = inUnit(high, u);
        const pad = (hi - lo) * 0.08 || Math.abs(hi) * 0.1 || 1;
        lo -= pad;
        hi += pad;
        const inner = top + 14;
        const h2 = laneHeight - 14;
        const y = (si) => inner + h2 - ((inUnit(si, u) - lo) / (hi - lo)) * h2;
        g.fillStyle = faint;
        g.textAlign = "left";
        g.fillText(u.unit || signals[0].name, 6, top + 6);
        const scale = niceTicks(lo, hi, Math.max(2, Math.min(5, h2 / 28)));
        g.textAlign = "right";
        for (const v of scale.ticks) {
            const py = Math.round(inner + h2 - ((v - lo) / (hi - lo)) * h2) + 0.5;
            g.strokeStyle = grid;
            g.beginPath();
            g.moveTo(scopeLeft, py);
            g.lineTo(box.width - scopeRight, py);
            g.stroke();
            g.fillText(fmt(Math.abs(v) < scale.size * 1e-6 ? 0 : v), scopeLeft - 7, py);
        }
        g.save();
        g.beginPath();
        g.rect(scopeLeft, top, w, laneHeight + 4);
        g.clip();
        for (const s of signals) {
            g.strokeStyle = colors[s.slot];
            for (const run of overlays()) {
                const at = run.columns.findIndex((c) => c.name === s.name);
                if (at >= 0) {
                    g.globalAlpha = 0.55;
                    g.lineWidth = 1.25;
                    g.setLineDash([5, 4]);
                    tracePath(g, run.trace, at, a, b, x, y);
                    g.stroke();
                }
            }
            g.setLineDash([]);
            g.lineWidth = 2;
            g.globalAlpha = 1;
            tracePath(g, S.trace, s.at, a, b, x, y);
            g.stroke();
        }
        g.restore();
        scope.lanes.push({ signals, top, height: laneHeight, y });
        top += laneHeight + gap;
    }
    for (const s of digital) {
        const y = (v) => top + digitalHeight - 6 - v * (digitalHeight - 12);
        const col = S.trace.cols[s.at + 1];
        const times = S.trace.cols[0];
        g.fillStyle = faint;
        g.textAlign = "right";
        const room2 = scopeLeft - 8;
        let text = s.name.split(".").at(-1);
        while (g.measureText(text).width > room2 && text.length > 2) {
            text = `${text.slice(0, -2)}…`;
        }
        g.fillText(text, scopeLeft - 7, top + digitalHeight / 2);
        g.save();
        g.beginPath();
        g.rect(scopeLeft, top, w, digitalHeight);
        g.clip();
        g.strokeStyle = colors[s.slot];
        g.lineWidth = 1.5;
        g.beginPath();
        const first = Math.max(0, S.trace.after(a) - 1);
        const last = Math.min(S.trace.n, S.trace.after(b) + 1);
        for (let i = first; i < last; i += 1) {
            // Only edges matter; long flat stretches cost nothing to draw.
            if (i === first) {
                g.moveTo(x(times[i]), y(col[i]));
            } else if (col[i] !== col[i - 1]) {
                g.lineTo(x(times[i]), y(col[i - 1]));
                g.lineTo(x(times[i]), y(col[i]));
            }
            if (i === last - 1) {
                g.lineTo(x(times[i]), y(col[i]));
            }
        }
        g.stroke();
        g.restore();
        scope.lanes.push({ signals: [s], top, height: digitalHeight, y, digital: true });
        top += digitalHeight;
    }
    // Everything right of the playhead is the part already computed but rewound.
    const head = x(S.now);
    if (S.now < (S.trace.n ? S.trace.cols[0][S.trace.n - 1] : 0) && head < box.width) {
        g.fillStyle = css("--panel");
        g.globalAlpha = 0.6;
        g.fillRect(Math.max(head, scopeLeft), scopeTop, box.width - scopeRight - Math.max(head, scopeLeft), bottom - scopeTop);
        g.globalAlpha = 1;
    }
    const vertical = (t, color, label, dash = []) => {
        const px = Math.round(x(t)) + 0.5;
        if (px < scopeLeft || px > box.width - scopeRight + 1) {
            return;
        }
        g.strokeStyle = color;
        g.lineWidth = 1;
        g.setLineDash(dash);
        g.beginPath();
        g.moveTo(px, scopeTop);
        g.lineTo(px, bottom);
        g.stroke();
        g.setLineDash([]);
        if (label) {
            g.fillStyle = ink;
            g.textAlign = px > box.width - 30 ? "right" : "left";
            g.fillText(label, px + (px > box.width - 30 ? -4 : 4), scopeTop + 6);
        }
    };
    vertical(S.now, ink);
    S.cursors.forEach((t, i) => vertical(t, ink, "AB"[i], [3, 3]));
    if (S.hover !== null) {
        vertical(S.hover, faint);
        drawReadout();
    }
    $("#scope-empty").hidden = S.shown.some(Boolean);
    drawCursors();
}

// Value of a recorded signal at a time: the last row at or before it.
function recorded(trace, at, t) {
    const row = trace.after(t) - 1;
    return row < 0 ? undefined : trace.cols[at + 1][row];
}

function drawLegend() {
    if (!S.about) {
        return;
    }
    const names = S.shown.map((name, slot) => name && column(name) >= 0 && h("button", { title: `Hide ${name}`, onclick: () => toggleSignal(name) }, h("i.key", { style: `background:var(--series-${slot + 1})` }), name));
    const runs = overlays().map((r) => h("span", {}, h("i.key.dashed"), r.name));
    fill($("#legend"), names, runs);
}

function drawReadout() {
    const el = $("#readout");
    const time = S.hover;
    const rows = scope.lanes.flatMap((lane) =>
        lane.signals.flatMap((s) => [
            h("div", {}, h("i.key", { style: `background:var(--series-${s.slot + 1})` }), h("span", {}, s.name), h("b", {}, withUnit(recorded(S.trace, s.at, time), s.c))),
            ...overlays().map((run) => {
                const at = run.columns.findIndex((c) => c.name === s.name);
                return at >= 0 && h("div.ghost", {}, h("i.key.dashed", { style: `color:var(--series-${s.slot + 1})` }), h("span", {}, run.name), h("b", {}, withUnit(recorded(run.trace, at, time), s.c)));
            }),
        ]),
    );
    fill(el, h("div.when", {}, fmtTime(time)), rows);
    el.hidden = false;
    const box = $("#scope").getBoundingClientRect();
    const px = scope.x(time);
    el.style.left = px > box.width / 2 ? "" : `${px + 14}px`;
    el.style.right = px > box.width / 2 ? `${box.width - px + 14}px` : "";
}

function drawCursors() {
    const el = $("#cursor-info");
    const [a, b] = S.cursors;
    if (a === undefined) {
        el.textContent = "";
        return;
    }
    const parts = [`A ${fmtTime(a)}`];
    if (b !== undefined) {
        const gap = Math.abs(b - a);
        parts.push(`B ${fmtTime(b)}`, `Δ ${fmtTime(gap)}`);
        if (gap > 0) {
            parts.push(`1/Δ ${fmt(1 / gap)} Hz`);
        }
        const s = scope.lanes[0]?.signals[0];
        if (s) {
            const d = recorded(S.trace, s.at, b) - recorded(S.trace, s.at, a);
            parts.push(`Δ ${s.name} ${fmt(d / (s.c.scale || 1))} ${s.c.unit}`);
        }
    }
    el.textContent = parts.join("   ");
}

function toggleSignal(name) {
    const at = S.shown.indexOf(name);
    if (at >= 0) {
        S.shown[at] = null;
    } else {
        // Colors follow the signal, so a hidden one leaves its slot empty.
        const slot = S.shown.findIndex((n) => !n);
        if (slot < 0 && S.shown.length >= 8) {
            toast("The scope shows at most eight signals; hide one first");
            return;
        }
        slot < 0 ? S.shown.push(name) : (S.shown[slot] = name);
    }
    emit("signals");
}

function zoomTime(factor, center) {
    const [a, b] = viewRange();
    const mid = center ?? (a + b) / 2;
    let low = mid - (mid - a) * factor;
    let high = mid + (b - mid) * factor;
    const least = span() * 1e-7;
    if (high - low < least) {
        return;
    }
    low = Math.max(0, low);
    high = Math.min(span(), high);
    S.view = low <= 0 && high >= span() ? null : [low, high];
    emit("view");
}

function startScope() {
    const canvas = $("#scope");
    const timeAt = (event) => {
        const box = canvas.getBoundingClientRect();
        const [a, b] = viewRange();
        return Math.min(b, Math.max(a, a + ((event.clientX - box.left - scopeLeft) / scope.width) * (b - a)));
    };
    canvas.addEventListener("pointermove", (event) => {
        if (scope.drag) {
            const [a, b] = scope.drag.view;
            const shift = ((scope.drag.x - event.clientX) / scope.width) * (b - a);
            scope.drag.moved ||= Math.abs(scope.drag.x - event.clientX) > 3;
            if (scope.drag.moved && S.view) {
                const d = Math.min(span() - b, Math.max(-a, shift));
                S.view = [a + d, b + d];
            }
        }
        S.hover = timeAt(event);
        emit("view");
    });
    canvas.addEventListener("pointerleave", () => {
        S.hover = null;
        $("#readout").hidden = true;
        emit("view");
    });
    canvas.addEventListener("pointerdown", (event) => {
        scope.drag = { x: event.clientX, view: viewRange() };
        canvas.setPointerCapture(event.pointerId);
    });
    canvas.addEventListener("pointerup", (event) => {
        const d = scope.drag;
        scope.drag = null;
        if (d && !d.moved) {
            const t = timeAt(event);
            S.cursors = event.shiftKey && S.cursors.length ? [S.cursors[0], t] : [t];
            emit("view");
        }
    });
    canvas.addEventListener("dblclick", (event) => seek(timeAt(event)));
    canvas.addEventListener(
        "wheel",
        (event) => {
            event.preventDefault();
            zoomTime(Math.exp(event.deltaY * 0.0015), timeAt(event));
        },
        { passive: false },
    );
    canvas.addEventListener("keydown", (event) => {
        const [a, b] = viewRange();
        const nudge = (b - a) / 100;
        const at = S.hover ?? S.now;
        const keys = {
            ArrowLeft: () => (S.hover = Math.max(a, at - nudge)),
            ArrowRight: () => (S.hover = Math.min(b, at + nudge)),
            "+": () => zoomTime(0.7, at),
            "=": () => zoomTime(0.7, at),
            "-": () => zoomTime(1 / 0.7, at),
            0: () => (S.view = null),
            a: () => (S.cursors = [at, ...S.cursors.slice(1)]),
            b: () => S.cursors.length && (S.cursors = [S.cursors[0], at]),
            Enter: () => seek(at),
        };
        const key = event.key.length === 1 ? event.key.toLowerCase() : event.key;
        if (keys[key] && !event.altKey && !event.ctrlKey && !event.metaKey) {
            keys[key]();
            if (S.hover !== null) {
                const values = scope.lanes.flatMap((lane) => lane.signals.map((s) => `${s.name} ${withUnit(recorded(S.trace, s.at, S.hover), s.c)}`));
                $("#spoken").textContent = [fmtTime(S.hover), ...values].join(", ");
            }
            event.preventDefault();
            event.stopPropagation();
            emit("view");
        }
    });
    canvas.addEventListener("blur", () => {
        S.hover = null;
        $("#readout").hidden = true;
        emit("view");
    });
    on("data view signals about theme runs", drawScope);
    on("signals about runs", drawLegend);
    new ResizeObserver(() => emit("view")).observe(canvas);
}
