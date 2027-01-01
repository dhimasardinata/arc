// The text and table views: code, inspector, explorer, events, network, runs,
// sweep and profile.

// ---- long lists: only visible rows exist ---------------------------------

// rowsOf() gives {count, row(i)}; each row is 24 px high.
function virtualList(el, rowsOf) {
    const body = h("div.virtual", { role: "rowgroup" });
    el.append(body);
    let pinned = true;
    const draw = () => {
        if (!el.clientHeight) {
            return;
        }
        const { count, row } = rowsOf();
        body.style.height = `${count * 24}px`;
        if (pinned && el.dataset.follow) {
            el.scrollTop = count * 24;
        }
        const first = Math.max(0, Math.floor(el.scrollTop / 24) - 4);
        const last = Math.min(count, first + Math.ceil(el.clientHeight / 24) + 8);
        const rows = [];
        for (let i = first; i < last; i += 1) {
            const r = row(i);
            r.style.top = `${i * 24}px`;
            rows.push(r);
        }
        body.replaceChildren(...rows);
    };
    el.addEventListener("scroll", () => {
        pinned = el.scrollTop + el.clientHeight >= el.scrollHeight - 30;
        draw();
    });
    new ResizeObserver(draw).observe(el);
    return draw;
}

// ---- code ----------------------------------------------------------------

const words = /(#[^\n]*)|("(?:[^"\n]*)"?)|\b(scenario|about|seed|run|record|solver|tol|step|param|in|let|state|rate|var|part|use|every|phase|at|for|when|on|if|else|and|or|not|send|log|stop|link|fault|measure|expect|latency|jitter|loss|retry|queue|timeout|auto|rk4|rk45)\b|(\b\d[\d.]*(?:e[+-]?\d+)?\b)/g;

function paintCode() {
    const source = S.source;
    const out = [];
    let at = 0;
    // Very long scenarios skip coloring; typing must stay instant.
    if (source.length < 200000) {
        for (const m of source.matchAll(words)) {
            m.index > at && out.push(source.slice(at, m.index));
            out.push(h(m[1] ? "i.c" : m[2] ? "i.s" : m[3] ? "i.k" : "i.n", {}, m[0]));
            at = m.index + m[0].length;
        }
    }
    out.push(`${source.slice(at)}\n`);
    $("#paint").replaceChildren(...out);
    const lines = source.split("\n").length;
    const gutter = $("#gutter");
    if (paintCode.lines !== lines) {
        paintCode.lines = lines;
        $("#numbers").textContent = Array.from({ length: lines }, (_, i) => i + 1).join("\n");
    }
    gutter.style.width = `${Math.max(3, String(lines).length + 1)}ch`;
}

function drawFault() {
    const el = $("#fault");
    el.hidden = !S.fault;
    $("#bad-line").hidden = !S.fault?.line;
    if (S.fault) {
        $("#bad-line").style.top = `${8 + (S.fault.line - 1) * 19}px`;
        fill(el, h("button.link", { onclick: () => (show("code"), jumpTo(S.fault.line, S.fault.column)) }, `Line ${S.fault.line}`), h("span", {}, ` ${S.fault.message}`));
    }
}

function jumpTo(line, col = 1) {
    const text = $("#code");
    const starts = S.source.split("\n").slice(0, line - 1);
    const at = starts.reduce((sum, l) => sum + l.length + 1, 0);
    const end = S.source.indexOf("\n", at);
    text.focus({ preventScroll: true });
    text.setSelectionRange(at + col - 1, end < 0 ? S.source.length : end);
    $("#editor").scrollTop = Math.max(0, (line - 6) * 19);
}

// The textarea is as tall as its text, so the browser does not scroll to the
// caret by itself.
function revealCaret() {
    const text = $("#code");
    const pane = $("#editor");
    if (document.activeElement !== text) {
        return;
    }
    const at = text.selectionDirection === "backward" ? text.selectionStart : text.selectionEnd;
    const start = text.value.lastIndexOf("\n", at - 1) + 1;
    const line = text.value.slice(0, start).split("\n").length - 1;
    const pen = (revealCaret.pen ??= document.createElement("canvas").getContext("2d"));
    pen.font = getComputedStyle(text).font;
    const x = pen.measureText(text.value.slice(start, at).replaceAll("\t", "    ")).width + 8;
    const y = 8 + line * 19;
    const wide = pane.clientWidth - $("#gutter").offsetWidth - 24;
    pane.scrollTop = Math.min(Math.max(pane.scrollTop, y + 30 - pane.clientHeight), y - 8);
    pane.scrollLeft = Math.min(Math.max(pane.scrollLeft, x - wide), Math.max(0, x - 24));
}

function startCode() {
    const text = $("#code");
    document.addEventListener("selectionchange", revealCaret);
    text.addEventListener("selectionchange", revealCaret);
    text.addEventListener("input", () => edit(text.value, "typing"));
    text.addEventListener("keydown", (event) => {
        if (event.key === "Tab" && !event.shiftKey && text.selectionStart !== text.selectionEnd) {
            return;
        }
        if (event.key === "Enter" && !event.ctrlKey && !event.metaKey) {
            // Keep the indent of the current line; one deeper after a brace.
            const before = text.value.slice(0, text.selectionStart);
            const line = before.slice(before.lastIndexOf("\n") + 1);
            const indent = line.match(/^\s*/)[0] + (/\{\s*$/.test(line) ? "    " : "");
            event.preventDefault();
            text.setRangeText(`\n${indent}`, text.selectionStart, text.selectionEnd, "end");
            edit(text.value, "typing");
        }
    });
    on("source", () => {
        if (text.value !== S.source) {
            const [from, scroll] = [text.selectionStart, $("#editor").scrollTop];
            text.value = S.source;
            text.setSelectionRange(Math.min(from, S.source.length), Math.min(from, S.source.length));
            $("#editor").scrollTop = scroll;
        }
        paintCode();
        drawFault();
    });
    on("about", drawFault);
}

// ---- explorer ------------------------------------------------------------

function drawProjects() {
    const entry = (p) =>
        h(
            "li",
            {},
            h("button.entry", { "aria-current": p.id === S.project.id ? "true" : null, onclick: () => openProject(p) }, p.name),
            !p.builtin && h("button.icon", { "aria-label": `Delete ${p.name}`, title: "Delete", onclick: () => deleteProject(p) }, "×"),
        );
    fill(
        $("#projects"),
        h("h3", {}, "Examples"),
        h("ul", {}, ARC_SCENARIOS.map(entry)),
        h("h3", {}, "My projects"),
        projects().length ? h("ul", {}, projects().map(entry)) : h("p.hint", {}, "Edit an example, or start a blank one. Projects are stored in this browser only."),
        h("div.row", {}, h("button", { onclick: blankProject }, "New"), h("button", { onclick: () => $("#file").click() }, "Open file")),
    );
}

function deleteProject(p) {
    if (confirm(`Delete "${p.name}"? This cannot be undone.`)) {
        store.set(
            "projects",
            projects().filter((q) => q.id !== p.id),
        );
        if (p.id === S.project.id) {
            openProject(ARC_SCENARIOS[0]);
        }
        emit("project");
    }
}

function blankProject() {
    const project = { id: `p${Date.now().toString(36)}`, name: "Untitled", source: 'scenario "Untitled"\nrun 60 s\nrecord every 100 ms\n\nuse wave = Sine()\n\n' + library[0].text + "\n" };
    openProject(project);
    saveProject();
}

function drawLibrary() {
    const item = (id, about) =>
        h(
            "li",
            {},
            h(
                "button.entry.part",
                {
                    draggable: "true",
                    title: about,
                    ondragstart: (event) => event.dataTransfer.setData("text/arc-part", id),
                    onclick: () => addPart(id),
                },
                h("b", {}, id),
                h("small", {}, about),
            ),
        );
    const own = S.about?.parts ?? [];
    const named = new Set(own.map((p) => p.name));
    fill(
        $("#library"),
        own.length > 0 && h("h3", {}, "In this scenario"),
        own.length > 0 && h("ul", {}, own.map((p) => item(p.name, p.inputs.length ? `in: ${p.inputs.map((i) => i.name).join(", ")}` : "no inputs"))),
        h("h3", {}, "Library"),
        h("ul", {}, library.filter((p) => !named.has(p.id)).map((p) => item(p.id, p.about))),
        h("p.hint", {}, "Drag a part onto the system, or press Enter to add it."),
    );
}

function drawSignals() {
    if (!S.about) {
        return;
    }
    const wanted = $("#signal-search").value.toLowerCase();
    const list = S.about.columns.filter((c) => c.name.toLowerCase().includes(wanted));
    fill(
        $("#signals"),
        list.slice(0, 400).map((c) => {
            const slot = S.shown.indexOf(c.name);
            const value = h("span.value", {}, withUnit(valueNow(c.name), c, 3));
            value.column = c;
            return h("label.signal", {}, h("input", { type: "checkbox", checked: slot >= 0, "aria-label": c.name, onchange: () => toggleSignal(c.name) }), h("i.key", { style: slot >= 0 ? `background:var(--series-${slot + 1})` : "" }), h("span.name", { title: c.name }, c.name), value);
        }),
        list.length > 400 && h("p.hint", {}, `${list.length - 400} more; search to narrow the list.`),
        !list.length && h("p.hint", {}, "No signal matches."),
    );
}

function updateSignals() {
    for (const el of $$("#signals .value")) {
        el.textContent = withUnit(valueNow(el.column.name), el.column, 3);
    }
}

// ---- inspector -----------------------------------------------------------

function paramField(p) {
    const id = `param-${p.name}`;
    const ranged = p.low !== undefined && p.high !== undefined && p.high > p.low;
    const locked = S.now > 0 ? p.fixed : !p.literal;
    const now = S.now > 0 ? (S.changes.filter((c) => c.name === p.name).at(-1)?.value ?? p.value) : p.value;
    const number = h("input", { type: "number", id, step: "any", value: Number(inUnit(now, p).toPrecision(6)), disabled: locked });
    const apply = (raw) => {
        const x = Number(raw);
        const low = p.low === undefined ? -Infinity : inUnit(p.low, p);
        const high = p.high === undefined ? Infinity : inUnit(p.high, p);
        const slack = 1e-9 * (Math.abs(x) + 1);
        if (raw === "" || !Number.isFinite(x) || x < low - slack || x > high + slack) {
            toast(raw === "" || !Number.isFinite(x) ? "Enter a number" : `${p.name} must lie between ${fmt(low)} and ${fmt(high)} ${p.unit}`);
            number.value = Number(inUnit(now, p).toPrecision(6));
        } else {
            setParam(p, toSi(x, p));
        }
    };
    number.addEventListener("change", () => apply(number.value));
    const range = ranged && h("input", { type: "range", "aria-label": p.name, min: inUnit(p.low, p), max: inUnit(p.high, p), step: (inUnit(p.high, p) - inUnit(p.low, p)) / 200, value: inUnit(now, p), disabled: locked });
    range && range.addEventListener("input", () => (number.value = Number(Number(range.value).toPrecision(5))));
    range && range.addEventListener("change", () => apply(Number(range.value).toPrecision(5)));
    return h(
        "div.param",
        {},
        h("label", { for: id, title: p.name }, p.name),
        h("span.field", {}, number, h("span.unit", {}, p.unit === "1" ? "" : p.unit)),
        range,
        (p.help || locked) && h("p.hint", {}, locked ? (S.now > 0 ? "Sets a size; change it before the run" : "Given by a formula; edit it in the code") : p.help),
    );
}

function faultField(f) {
    const many = f.count > 1;
    const active = valueNow(f.name) > 0;
    const name = many ? `${f.name}` : f.name;
    return h(
        "div.fault-row",
        {},
        h("span", {}, h("b", {}, name), f.help && h("small", {}, f.help), many && h("small", {}, `first of ${f.count}`)),
        h("button.switch", { "aria-pressed": active, "aria-label": `${active ? "Clear" : "Inject"} ${f.name}`, onclick: () => changeNow(f.name, active ? 0 : 1) }, active ? "Clear" : "Inject"),
    );
}

function inputField(node, input) {
    const expression = input.arg ? slice(input.arg).replace(/^[^=]*=\s*/, "") : "";
    const id = `in-${input.name}`;
    const box = h("input", { type: "text", id, value: expression, spellcheck: "false", placeholder: "default" });
    box.addEventListener("change", () => (box.value.trim() ? connect(box.value.trim(), node, input.name) : (box.value = expression)));
    return h("div.param.wide", {}, h("label", { for: id }, input.name), box);
}

function drawInspector() {
    if (!S.about) {
        return;
    }
    const open = document.activeElement;
    if (open && $("#inspector").contains(open) && open.matches("input[type=text],input[type=number]") && S.playing) {
        return;
    }
    const node = S.selected && diagram.nodes.get(S.selected);
    const about = S.about;
    const sections = [];
    if (node) {
        const mine = about.columns.filter((c) => c.name === node.name || c.name.startsWith(`${node.name}.`));
        sections.push(
            h(
                "section",
                {},
                h("h2", {}, node.name, h("small", {}, node.kind === "use" ? `${node.item.part}${node.item.array ? ` ×${node.item.count}` : ""}` : node.kind)),
                h("div.row", {}, h("button", { onclick: () => (show("code"), jumpTo(node.item.line)) }, "Code"), h("button", { onclick: () => duplicateItem(node.name) }, "Duplicate"), h("button", { onclick: () => removeItem(node.name) }, "Remove")),
                node.kind === "use" && node.inputs.length > 0 && h("h3", {}, "Inputs"),
                node.kind === "use" && node.inputs.map((i) => inputField(node, i)),
                mine.length > 0 && h("h3", {}, "Values"),
                mine.length > 0 &&
                    h(
                        "ul.values",
                        {},
                        mine.map((c) => {
                            const value = h("b", {}, withUnit(valueNow(c.name), c));
                            value.column = c;
                            const on = S.shown.includes(c.name);
                            return h("li", {}, h("button.entry", { "aria-pressed": on ? "true" : "false", title: on ? "Hide from scope" : "Show on scope", onclick: () => toggleSignal(c.name) }, c.name.slice(node.name.length + 1) || c.name), value);
                        }),
                    ),
                mine.length === 0 && h("p.hint", {}, "Arrays this large are not recorded item by item; record an aggregate such as mean(…)."),
            ),
        );
    }
    sections.push(
        h(
            "section",
            {},
            h("h2", {}, "Parameters"),
            h("p.hint", {}, S.now > 0 ? `Applies from ${fmtTime(S.now)} on, in this run.` : "Edits the scenario."),
            S.sets && S.now === 0 && h("p.hint", {}, "This run was opened with its own values for ", S.sets.split("\n").map((l) => l.split("=")[0]).join(", "), ". Setting a parameter here replaces them. ", h("button.link", { onclick: () => ((S.sets = ""), reopen()) }, "Use the scenario's")),
            about.params.map(paramField),
            !about.params.length && h("p.hint", {}, "This scenario declares none."),
        ),
    );
    if (about.faults.length) {
        sections.push(h("section", {}, h("h2", {}, "Faults"), about.faults.map(faultField)));
    }
    if (S.changes.length) {
        sections.push(h("section", {}, h("h2", {}, "Changes in this run"), h("ul.values", {}, S.changes.map((c) => h("li", {}, h("button.entry", { onclick: () => seek(c.at / 1e9) }, fmtTime(Math.round(c.at) / 1e9)), h("b", {}, `${c.name} = ${shownValue(c)}`))))));
    }
    fill($("#inspector"), sections);
}

function shownValue(c, params = S.about.params, columns = S.about.columns) {
    const u = params.find((p) => p.name === c.name) ?? columns.find((p) => p.name === c.name) ?? { unit: "", scale: 1, shift: 0 };
    return withUnit(c.value, u);
}

function updateInspector() {
    for (const el of $$("#inspector .values b")) {
        if (el.column) {
            el.textContent = withUnit(valueNow(el.column.name), el.column);
        }
    }
    for (const [i, el] of $$("#inspector .fault-row button").entries()) {
        const active = valueNow(S.about.faults[i]?.name) > 0;
        if ((el.getAttribute("aria-pressed") === "true") !== active) {
            return drawInspector();
        }
    }
    return undefined;
}

function drawResults() {
    if (!S.report || !S.about) {
        fill($("#results"), h("p.hint", {}, "Nothing has run yet."));
        return;
    }
    const { measures, expects, status, why } = S.report;
    const done = S.ended;
    const line = Number(/\(line (\d+)\)/.exec(why ?? "")?.[1] ?? 0);
    fill(
        $("#results"),
        status === "failed" && h("p.why", { role: "alert" }, "The run failed: ", why, line > 0 && " ", line > 0 && h("button.link", { onclick: () => (show("code"), jumpTo(line)) }, "Show the line")),
        measures.map((m) => h("div.measure", {}, h("span", {}, m.name.replaceAll("_", " ")), h("b", {}, S.now > 0 || done ? withUnit(m.value, m) : "–"))),
        expects.length > 0 &&
            h(
                "ul.expects",
                {},
                expects.map((x) => {
                    const state = done ? (x.held ? "held" : "missed") : "open";
                    return h(`li.${state}`, {}, h("span.mark", { "aria-hidden": "true" }, { held: "✓", missed: "✕", open: "·" }[state]), h("button.entry", { title: `Line ${x.line}`, onclick: () => (show("code"), jumpTo(x.line)) }, x.text), h("small", {}, { held: "held", missed: "missed", open: status === "failed" ? "not reached" : "at the end" }[state]));
                }),
            ),
        !measures.length && !expects.length && h("p.hint", {}, "Add `measure` or `expect` lines to the scenario to get results here."),
    );
}

// ---- events --------------------------------------------------------------

const eventKinds = { log: "log", "fault on": "fault", "fault off": "fault", lost: "loss", dropped: "loss", arrived: "trace", run: "trace", changed: "log", failed: "fault" };
let eventList = [];
let drawEvents = () => {};

function filterEvents() {
    const kind = $("#event-kind").value;
    const wanted = $("#event-search").value.toLowerCase();
    eventList = S.notes.filter((n) => (kind === "all" || eventKinds[n.kind] === kind) && (!wanted || `${n.who} ${n.what}`.toLowerCase().includes(wanted)));
    const lost = S.report?.notes_lost || S.forgot;
    $("#event-count").textContent = `${grouped(eventList.length)} events${lost ? "; older ones were not kept" : ""}`;
    drawEvents();
}

// Walks the cause of an event back to where it started.
function showCauses(note) {
    const byId = new Map();
    for (const n of S.notes) {
        byId.has(n.id) || byId.set(n.id, n);
    }
    const chain = [note];
    let at = note;
    while (at.cause && at.cause !== at.id && chain.length < 50) {
        at = byId.get(at.cause);
        if (!at) {
            break;
        }
        chain.push(at);
    }
    const broken = Boolean(chain.at(-1).cause) && chain.length < 50;
    fill(
        $("#causes"),
        h("h3", {}, "What led to this"),
        h("ol", {}, chain.map((n) => h("li", {}, h("button.entry", { onclick: () => seek(n.t) }, fmtClock(n.t)), h("span", {}, `${n.who || ""} ${n.kind} ${n.what}`), n.line > 0 && h("button.link", { onclick: () => (show("code"), jumpTo(n.line)) }, `line ${n.line}`)))),
        broken && h("p.hint", {}, S.causes ? "The step before this was not kept." : "Turn on “Trace every handler” and run again to see the steps in between."),
    );
    $("#causes").hidden = false;
}

function startEvents() {
    drawEvents = virtualList($("#event-list"), () => ({
        count: eventList.length,
        row: (i) => {
            const n = eventList[i];
            return h(
                `button.event.${eventKinds[n.kind]}`,
                { onclick: () => showCauses(n) },
                h("span.t", {}, fmtClock(n.t)),
                h("span.kind", {}, n.kind),
                h("span.who", {}, n.who),
                h("span.what", {}, n.what),
            );
        },
    }));
    let seen = -1;
    $("#event-kind").addEventListener("change", filterEvents);
    $("#event-search").addEventListener("input", filterEvents);
    $("#trace-all").addEventListener("change", (event) => {
        S.causes = event.target.checked;
        engine.send({ type: "trace", on: S.causes });
        if (S.causes && S.now > 0) {
            // Kept events have gaps where handlers ran; start the list afresh.
            S.notes = [];
            seen = -1;
            filterEvents();
            toast("Run again to trace from the start");
        }
    });
    on("data about", () => {
        if ($("#tab-events").getAttribute("aria-selected") === "true" && S.notes.length !== seen) {
            seen = S.notes.length;
            filterEvents();
        }
    });
    on("tab", filterEvents);
}

// ---- table of recorded rows ----------------------------------------------

let drawTable = () => {};
function startTable() {
    const names = () => S.shown.filter((n) => n && column(n) >= 0);
    drawTable = virtualList($("#table-rows"), () => ({
        count: S.trace?.n ?? 0,
        row: (i) => h("div.tr", { role: "row" }, h("span", { role: "cell" }, fmtClock(S.trace.cols[0][i])), names().map((n) => h("span", { role: "cell" }, fmt(inUnit(S.trace.cols[column(n) + 1][i], S.about.columns[column(n)]), 6)))),
    }));
    on("data signals tab about", () => {
        if ($("#panel-table").hidden || !S.about) {
            return;
        }
        fill(
            $("#table-head"),
            h("span", { role: "columnheader" }, "time"),
            names().map((n) => h("span", { role: "columnheader" }, `${n} ${S.about.columns[column(n)].unit}`)),
        );
        drawTable();
    });
}

// ---- network -------------------------------------------------------------

function drawNetwork() {
    const el = $("#network");
    const links = S.report?.links ?? [];
    if ($("#panel-network").hidden) {
        return;
    }
    if (!links.length) {
        fill(el, h("p.hint", {}, "This scenario has no links. Try the Distributed IoT network example."));
        return;
    }
    fill(
        el,
        h("div.legend", {}, ["arrived", "lost", "dropped", "on the way"].map((name) => h("span", {}, h(`i.key.${name.replaceAll(" ", "-")}`), name))),
        links.map((l) => {
            const pending = Math.max(0, l.sent - l.arrived - l.lost - l.dropped);
            const parts = [
                ["arrived", l.arrived],
                ["lost", l.lost],
                ["dropped", l.dropped],
                ["on-the-way", pending],
            ];
            const count = S.about.links.find((k) => k.name.replace(/\[0\]/, "") === l.name)?.count ?? 1;
            return h(
                "div.link-row",
                {},
                h("div", {}, h("b", {}, l.name), count > 1 && h("small", {}, ` ×${count}`)),
                h("div.bar", { role: "img", "aria-label": `${l.arrived} of ${l.sent} arrived` }, parts.filter(([, n]) => n > 0).map(([k, n]) => h(`i.${k}`, { style: `flex:${n}`, title: `${k.replaceAll("-", " ")}: ${grouped(n)}` }))),
                h("dl", {}, [["sent", grouped(l.sent)], ["arrived", grouped(l.arrived)], ["lost", grouped(l.lost)], ["queue full", grouped(l.dropped)], ["delivered", l.sent ? `${fmt((100 * l.arrived) / l.sent, 3)} %` : "–"], ["channel busy", S.now ? `${fmt((100 * l.airtime) / S.now / count, 3)} %` : "–"]].map(([k, v]) => h("div", {}, h("dt", {}, k), h("dd", {}, v)))),
            );
        }),
    );
}

// ---- runs ----------------------------------------------------------------

function drawRuns() {
    const el = $("#runs");
    const runs = S.runs.filter((r) => r.project === S.project.id);
    if (!runs.length) {
        fill(el, h("p.hint", {}, "Finished runs appear here. Change a parameter and run again to compare."));
        return;
    }
    const first = runs[0];
    // Show only parameters that differ somewhere; the rest is noise.
    const varied = Object.keys(first.params).filter((name) => runs.some((r) => r.params[name]?.value !== first.params[name].value));
    const measures = first.report.measures;
    const seeds = runs.some((r) => r.report.seed !== first.report.seed);
    const delta = (r, m) => {
        const mine = r.report.measures.find((x) => x.name === m.name);
        if (!mine) {
            return h("td", {}, "–");
        }
        const change = r !== first && m.value ? ((mine.value - m.value) / Math.abs(m.value)) * 100 : 0;
        return h("td", {}, withUnit(mine.value, mine), m.shift === 0 && Math.abs(change) >= 0.05 && h("small", {}, ` ${change > 0 ? "+" : "−"}${fmt(Math.abs(change), 2)} %`));
    };
    fill(
        el,
        h(
            "table",
            {},
            h("thead", {}, h("tr", {}, h("th", {}, "On scope"), h("th", {}, "Run"), seeds && h("th", {}, "Seed"), varied.map((n) => h("th", {}, n)), h("th", {}, "Changes mid-run"), measures.map((m) => h("th", {}, m.name.replaceAll("_", " "))), h("th", {}, "Expectations"), h("th", {}, "Digest"), h("th", {}))),
            h(
                "tbody",
                {},
                runs.map((r) =>
                    h(
                        "tr",
                        {},
                        h("td", {}, h("input", { type: "checkbox", checked: r.overlay || r.trace === S.trace, disabled: r.trace === S.trace, "aria-label": `Show ${r.name} on the scope`, onchange: (event) => ((r.overlay = event.target.checked), emit("runs")) })),
                        h("td", {}, r.name + (r.trace === S.trace ? " (current)" : "")),
                        seeds && h("td", {}, String(r.report.seed)),
                        varied.map((n) => h("td", {}, r.params[n] ? withUnit(r.params[n].value, r.params[n]) : "–")),
                        h("td", {}, r.changes.map((c) => `${c.name} = ${shownValue(c, Object.values(r.params), r.columns)} at ${fmtTime(c.at / 1e9)}`).join("; ") || "none"),
                        measures.map((m) => delta(r, m)),
                        h("td", {}, r.report.expects.every((x) => x.held) ? "all held" : `${r.report.expects.filter((x) => !x.held).length} missed`),
                        h("td", {}, h("code", {}, r.digest.slice(0, 8))),
                        h("td", {}, h("button", { onclick: () => loadRun(r) }, "Load")),
                    ),
                ),
            ),
        ),
        h("p.hint", {}, `Percentages compare with ${first.name}. Checked runs are drawn dashed on the scope.`),
    );
}

// Brings back everything that made a run: text, seed, values and changes.
function loadRun(r) {
    edit(r.source, `load ${r.name}`);
    Object.assign(S, { sets: r.sets, seed: r.seed, preset: r.changes });
    reopen();
    emit("project");
    toast(`${r.name} is loaded; press Run to repeat it`);
}

// ---- sweep ---------------------------------------------------------------

const sweep = { results: [], running: 0 };

function drawSweepForm() {
    const params = (S.about?.params ?? []).filter((p) => p.literal);
    const pick = $("#sweep-param");
    const was = pick.value;
    fill(pick, params.map((p) => h("option", { value: p.name }, p.name)));
    if (params.some((p) => p.name === was)) {
        pick.value = was;
    }
    const p = params.find((q) => q.name === pick.value);
    const shape = p && [p.name, p.unit, p.low, p.high].join("|");
    if (shape !== drawSweepForm.shape) {
        drawSweepForm.shape = shape;
        sweepRange();
    }
    const measure = $("#sweep-measure");
    const old = measure.value;
    fill(measure, (S.about?.measures ?? []).map((m) => h("option", { value: m.name }, m.name.replaceAll("_", " "))));
    if (S.about?.measures.some((m) => m.name === old)) {
        measure.value = old;
    }
}

function sweepRange() {
    const p = S.about?.params.find((q) => q.name === $("#sweep-param").value);
    if (p) {
        const now = inUnit(p.value, p);
        $("#sweep-low").value = Number((p.low !== undefined ? inUnit(p.low, p) : now * 0.5).toPrecision(4));
        $("#sweep-high").value = Number((p.high !== undefined ? inUnit(p.high, p) : now * 1.5 || 1).toPrecision(4));
        $("#sweep-unit").textContent = p.unit === "1" ? "" : p.unit;
    }
}

const unhex = (bits) => {
    const view = new DataView(new ArrayBuffer(8));
    view.setBigUint64(0, BigInt(`0x${bits}`));
    return view.getFloat64(0);
};
const hex = (x) => {
    const view = new DataView(new ArrayBuffer(8));
    view.setFloat64(0, x);
    return view.getBigUint64(0).toString(16).padStart(16, "0");
};

async function runSweep() {
    if (sweep.running) {
        sweep.cancel?.();
        return;
    }
    const p = S.about?.params.find((q) => q.name === $("#sweep-param").value);
    const [low, high] = [Number($("#sweep-low").value), Number($("#sweep-high").value)];
    const points = Math.round(Number($("#sweep-points").value));
    const seeds = Math.round(Number($("#sweep-seeds").value));
    if (!p || !S.about.measures.length || S.fault || S.source !== S.compiled) {
        toast(S.fault ? "Fix the scenario first" : "A sweep needs a parameter and a `measure`");
        return;
    }
    if (!(high > low) || !(points >= 2 && points <= 200) || !(seeds >= 1 && seeds <= 200)) {
        toast("Use low < high, 2 to 200 points and 1 to 200 seeds");
        return;
    }
    const seed = S.seed ?? S.about.seed;
    const jobs = [];
    for (let i = 0; i < points; i += 1) {
        const value = toSi(low + ((high - low) * i) / (points - 1), p);
        for (let k = 0; k < seeds; k += 1) {
            jobs.push({ type: "trial", id: jobs.length, source: S.source, sets: [S.sets, `${p.name}=#${hex(value)}`].filter(Boolean).join("\n"), seed: seed + k, value });
        }
    }
    sweep.results = [];
    sweep.source = S.source;
    sweep.param = p;
    sweep.total = jobs.length;
    sweep.project = S.project.id;
    const count = Math.min(jobs.length, Math.max(1, Math.min(8, (navigator.hardwareConcurrency || 2) - 1)));
    sweep.running = count;
    const begin = performance.now();
    const pool = [];
    let next = 0;
    let failed = null;
    let over = false;
    await new Promise((done) => {
        sweep.cancel = done;
        for (let i = 0; i < count; i += 1) {
            engine
                .spawn((m) => {
                    if (over) {
                        return;
                    }
                    if (m.fault || m.type === "crash") {
                        failed = m.fault ?? m.message;
                        done();
                        return;
                    }
                    const job = jobs[m.id];
                    sweep.results.push({ value: job.value, seed: job.seed, report: m.report });
                    emit("sweep");
                    if (sweep.results.length === jobs.length) {
                        done();
                    } else if (next < jobs.length) {
                        pool[i].postMessage(jobs[next++]);
                    }
                })
                .then((worker) => {
                    if (over) {
                        worker.terminate();
                        return;
                    }
                    pool[i] = worker;
                    next < jobs.length && worker.postMessage(jobs[next++]);
                }, done);
        }
        emit("sweep");
    });
    over = true;
    pool.forEach((w) => w?.terminate());
    sweep.running = 0;
    sweep.took = performance.now() - begin;
    sweep.workers = count;
    failed && toast(`The sweep stopped: ${failed}`);
    emit("sweep");
}

function drawSweep() {
    const busy = sweep.running > 0;
    $("#sweep-go").textContent = busy ? "Stop" : "Run sweep";
    const el = $("#sweep-chart");
    const { results, param } = sweep;
    if (!results.length || sweep.project !== S.project.id) {
        $("#sweep-state").textContent = busy ? "starting…" : "";
        fill(el, h("p.hint", {}, "Runs the scenario once per value and seed, on separate workers, and plots a measure against the parameter."));
        return;
    }
    $("#sweep-state").textContent = busy ? `${results.length} of ${sweep.total}` : `${results.length} runs in ${fmt(sweep.took / 1000, 3)} s on ${sweep.workers} workers${sweep.source === S.source ? "" : "; the scenario has changed since"}`;
    const name = $("#sweep-measure").value;
    const measure = results[0].report.measures.find((m) => m.name === name) ?? results[0].report.measures[0];
    const dots = results.map((r) => ({ x: inUnit(r.value, param), y: inUnit(r.report.measures.find((m) => m.name === measure.name).value, measure), ok: r.report.expects.every((e) => e.held), r }));
    const groups = new Map();
    dots.forEach((d) => groups.set(d.x, [...(groups.get(d.x) ?? []), d]));
    const means = [...groups].map(([x, list]) => ({ x, y: list.reduce((s, d) => s + d.y, 0) / list.length, list })).sort((p, q) => p.x - q.x);
    const box = el.getBoundingClientRect();
    const W = Math.max(320, box.width);
    const H = Math.max(160, box.height || 220);
    const [x0, x1] = [means[0].x, means.at(-1).x];
    let y0 = Math.min(...dots.map((d) => d.y));
    let y1 = Math.max(...dots.map((d) => d.y));
    const pad = (y1 - y0) * 0.1 || Math.abs(y1) * 0.1 || 1;
    y0 -= pad;
    y1 += pad;
    const x = (v) => 64 + ((v - x0) / (x1 - x0 || 1)) * (W - 88);
    const y = (v) => H - 40 - ((v - y0) / (y1 - y0)) * (H - 64);
    const xs = niceTicks(x0, x1, W / 100);
    const ys = niceTicks(y0, y1, H / 40);
    const unit = (u) => (u.unit && u.unit !== "1" ? ` [${u.unit}]` : "");
    const tip = (m) => `${param.name} ${fmt(m.x)}${unit(param)}\nmean ${fmt(m.y)}${unit(measure)}${m.list.length > 1 ? `\nrange ${fmt(Math.min(...m.list.map((d) => d.y)))} to ${fmt(Math.max(...m.list.map((d) => d.y)))} over ${m.list.length} seeds` : ""}\n${m.list.filter((d) => d.ok).length} of ${m.list.length} held every expectation\nClick to use this value`;
    fill(
        el,
        h(
            "svg",
            { viewBox: `0 0 ${W} ${H}`, width: W, height: H, role: "img", "aria-label": `${measure.name} against ${param.name}` },
            ys.ticks.map((v) => h("g", {}, h("line.grid", { x1: 64, x2: W - 24, y1: y(v), y2: y(v) }), h("text.tick", { x: 57, y: y(v) + 4, "text-anchor": "end" }, fmt(Math.abs(v) < ys.size * 1e-6 ? 0 : v)))),
            xs.ticks.map((v) => h("text.tick", { x: x(v), y: H - 24, "text-anchor": "middle" }, fmt(Math.abs(v) < xs.size * 1e-6 ? 0 : v))),
            h("text.tick", { x: 64, y: 13 }, measure.name.replaceAll("_", " ") + unit(measure)),
            h("text.tick", { x: W - 24, y: H - 6, "text-anchor": "end" }, param.name + unit(param)),
            dots.length > means.length && dots.map((d) => h("circle.seed", { cx: x(d.x), cy: y(d.y), r: 3 })),
            h("path.mean", { d: means.map((m, i) => `${i ? "L" : "M"}${x(m.x)} ${y(m.y)}`).join("") }),
            means.map((m) => {
                const held = m.list.every((d) => d.ok);
                return h(
                    "g.point",
                    { tabindex: 0, role: "button", "aria-label": tip(m), onclick: () => useSwept(param, m.list[0].r.value), onkeydown: (event) => event.key === "Enter" && event.currentTarget.dispatchEvent(new MouseEvent("click")) },
                    h("circle.hit", { cx: x(m.x), cy: y(m.y), r: 12 }),
                    h(held ? "circle.dot" : "circle.dot.missed", { cx: x(m.x), cy: y(m.y), r: 4.5 }),
                    h("title", {}, tip(m)),
                );
            }),
        ),
        h("p.hint", {}, `Line: mean over ${Math.max(...means.map((m) => m.list.length))} seed(s). Small dots: single runs. Hollow: at least one run missed an expectation.`),
    );
}

// Picking a value from a sweep is an edit of the scenario, not of this run.
function useSwept(param, si) {
    if (S.about.params.some((p) => p.name === param.name && p.literal)) {
        S.now = 0;
        setParam(param, si);
    } else {
        toast(`This scenario has no parameter ${param.name} to set`);
    }
}

function sweepCsv() {
    const names = sweep.results[0]?.report.measures.map((m) => `${m.name}${m.unit ? ` [${m.unit}]` : ""}`) ?? [];
    const lines = sweep.results
        .toSorted((a, b) => a.value - b.value || a.seed - b.seed)
        .map((r) => [inUnit(r.value, sweep.param), r.seed, ...r.report.measures.map((m) => m.shown), r.report.expects.every((e) => e.held), r.report.digest].join(","));
    return [[`${sweep.param.name}${sweep.param.unit ? ` [${sweep.param.unit}]` : ""}`, "seed", ...names, "held", "digest"].join(","), ...lines].join("\n") + "\n";
}

// ---- profile -------------------------------------------------------------

const frames = [];
function watchFrames() {
    let last = 0;
    const tick = (now) => {
        if (S.playing && last) {
            frames.push(now - last);
            frames.length > 600 && frames.shift();
        }
        last = S.playing ? now : 0;
        requestAnimationFrame(tick);
    };
    requestAnimationFrame(tick);
}

function drawProfile() {
    if ($("#panel-profile").hidden || !S.stats || !S.about) {
        return;
    }
    const s = S.stats;
    const events = S.report.events;
    const sorted = frames.toSorted((a, b) => a - b);
    const at = (q) => (sorted.length ? `${fmt(sorted[Math.floor(q * (sorted.length - 1))], 3)} ms` : "–");
    const counts = new Map();
    for (const n of S.notes) {
        n.kind === "run" && counts.set(n.who.replace(/\[\d+\]/g, "[…]"), (counts.get(n.who.replace(/\[\d+\]/g, "[…]")) ?? 0) + 1);
    }
    const top = [...counts].sort((a, b) => b[1] - a[1]).slice(0, 12);
    const row = (k, v, hint) => h("div", { title: hint }, h("dt", {}, k), h("dd", {}, v));
    fill(
        $("#profile"),
        h(
            "dl.stats",
            {},
            row("Simulated", fmtTime(S.now), "Virtual time reached"),
            row("Engine time", `${fmt(s.wall, 3)} ms`, "Real time spent inside the engine for this run, replays included"),
            row("Speed", s.wall ? `${fmt(s.covered / (s.wall / 1000), 3)}× real time` : "–", "Virtual time per engine second"),
            row("Handler runs", grouped(events), "Every, when, at and on handlers executed"),
            row("Cost per handler run", s.handled ? `${fmt((s.wall * 1e6) / s.handled, 3)} ns` : "–", "Includes solver, recording and rewind points"),
            row("Solver evaluations", grouped(s.evals), "Times the derivatives were computed"),
            row("Compile", `${fmt(S.compileMs, 3)} ms`, "Scenario text to running world"),
            row("World", fmtBytes(s.bytes), `${S.about.slots} stored values in ${S.about.islands} independent groups`),
            row("Rewind points", `${s.points}, ${fmtBytes(s.held)}`, "Snapshots kept for going back"),
            row("Save / rewind", `${fmt(s.saveMs, 2)} / ${fmt(s.rewindMs, 2)} ms`, "Last snapshot taken, last restore"),
            row("Engine memory", fmtBytes(s.heap), "WebAssembly memory of the worker"),
            row("Frame time p50 / p95", `${at(0.5)} / ${at(0.95)}`, "Between animation frames while playing"),
        ),
        h("h3", {}, "Busiest handlers"),
        top.length
            ? h("ul.busy", {}, top.map(([who, n]) => h("li", {}, h("span", {}, who), h("i", { style: `width:${(100 * n) / top[0][1]}%` }), h("b", {}, grouped(n)))))
            : h("p.hint", {}, "Turn on “Trace every handler” under Events and run again."),
    );
}
