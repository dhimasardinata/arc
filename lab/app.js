// Layout, commands, shortcuts, files and start-up.

// ---- panes and tabs ------------------------------------------------------

// Narrow screens show one pane at a time; wide ones show all.
function show(pane) {
    if (pane === "code" || pane === "system") {
        document.body.dataset.main = pane;
        $("#tab-system").setAttribute("aria-selected", pane === "system");
        $("#tab-code").setAttribute("aria-selected", pane === "code");
        document.body.dataset.pane = "main";
    } else {
        document.body.dataset.pane = pane;
    }
    $$("#pane-nav button").forEach((b) => b.setAttribute("aria-current", b.dataset.pane === document.body.dataset.pane));
    pane === "system" && emit("layout");
    emit("view", "source");
}

const bottomTabs = ["scope", "table", "events", "network", "runs", "sweep", "profile"];
function openTab(name) {
    for (const tab of bottomTabs) {
        const on = tab === name;
        $(`#tab-${tab}`).setAttribute("aria-selected", on);
        $(`#tab-${tab}`).tabIndex = on ? 0 : -1;
        $(`#panel-${tab}`).hidden = !on;
    }
    if (document.body.dataset.pane !== "bottom" && innerWidth < 900) {
        show("bottom");
    }
    emit("tab", "view");
}

function openSide(name) {
    for (const tab of ["projects", "library", "signals"]) {
        $(`#side-${tab}`).setAttribute("aria-selected", tab === name);
        $(`#panel-${tab}`).hidden = tab !== name;
    }
}

function splitters() {
    const root = document.documentElement;
    const sizes = store.get("sizes", {});
    const apply = (name, value) => {
        sizes[name] = value;
        root.style.setProperty(`--${name}`, `${value}px`);
        store.set("sizes", sizes);
    };
    for (const el of $$("[role=separator]")) {
        const { name, axis, sign, min, max } = el.dataset;
        const clampSize = (v) => Math.min(Math.min(Number(max), (axis === "x" ? innerWidth : innerHeight) * 0.7), Math.max(Number(min), v));
        const read = () => parseFloat(getComputedStyle(root).getPropertyValue(`--${name}`));
        sizes[name] && root.style.setProperty(`--${name}`, `${clampSize(sizes[name])}px`);
        el.setAttribute("aria-valuemin", min);
        el.setAttribute("aria-valuemax", max);
        el.setAttribute("aria-valuenow", read());
        const set = (v) => {
            apply(name, clampSize(v));
            el.setAttribute("aria-valuenow", read());
        };
        el.addEventListener("pointerdown", (event) => {
            const from = { at: axis === "x" ? event.clientX : event.clientY, size: read() };
            el.setPointerCapture(event.pointerId);
            const move = (e) => set(from.size + ((axis === "x" ? e.clientX : e.clientY) - from.at) * Number(sign));
            el.addEventListener("pointermove", move);
            el.addEventListener("pointerup", () => el.removeEventListener("pointermove", move), { once: true });
        });
        el.addEventListener("keydown", (event) => {
            const d = { ArrowLeft: -16, ArrowUp: -16, ArrowRight: 16, ArrowDown: 16 }[event.key];
            if (d) {
                set(read() + d * Number(sign));
                event.preventDefault();
            }
        });
    }
}

// ---- theme ---------------------------------------------------------------

function setTheme(theme) {
    document.documentElement.dataset.theme = theme;
    store.set("theme", theme);
    emit("theme");
}
const flipTheme = () => setTheme(document.documentElement.dataset.theme === "dark" ? "light" : "dark");

// ---- transport and status ------------------------------------------------

function drawTransport() {
    const button = $("#play");
    button.textContent = S.playing ? "Pause" : atEnd() ? "Run again" : S.now > 0 ? "Continue" : "Run";
    button.disabled = !ready();
    $("#step").disabled = $("#restart").disabled = !ready();
}

function drawClock() {
    if (!S.about) {
        return;
    }
    $("#clock").textContent = S.now ? fmtTime(S.now) : "0 s";
    $("#span").textContent = `of ${fmtTime(S.about.span)}`;
    const line = $("#timeline");
    if (document.activeElement !== line || !line.matches(":active")) {
        line.value = Math.round((S.now / span()) * 10000);
    }
    line.disabled = !ready();
    line.setAttribute("aria-valuetext", fmtTime(S.now));
    const state = S.fault ? "Does not compile" : S.report?.status === "failed" ? "Failed" : S.playing ? "Running" : S.ended ? "Finished" : S.now ? "Paused" : "Ready";
    $("#state").textContent = state;
    $("#state").dataset.state = state;
    $("#digest").textContent = S.ended ? `digest ${S.report.digest}` : "";
    $("#seed").placeholder = S.about.seed;
}

function drawMarks() {
    const el = $("#marks");
    if (!S.about) {
        return;
    }
    const items = [
        ...S.changes.map((c) => ({ t: c.at / 1e9, kind: "change", text: `${c.name} = ${shownValue(c)}` })),
        ...S.notes.filter((n) => n.kind === "fault on" || n.kind === "fault off" || n.kind === "log").slice(0, 200).map((n) => ({ t: n.t, kind: n.kind === "log" ? "log" : "fault", text: `${n.kind}: ${n.what}` })),
    ];
    const key = items.length + (items.at(-1)?.t ?? 0) + S.key;
    if (el.key === key) {
        return;
    }
    el.key = key;
    fill(el, items.map((m) => h(`i.${m.kind}`, { style: `left:${(100 * m.t) / span()}%`, title: `${fmtTime(m.t)}  ${m.text}` })));
}

// ---- export and import ---------------------------------------------------

const fileName = () => S.project.name.toLowerCase().replace(/[^a-z0-9]+/g, "-").replace(/^-|-$/g, "") || "scenario";

// The same format `arc-sim replay` reads; values are exact bits.
function manifest() {
    const lines = ["arcrun 1", `engine ${S.report.engine}`, `seed ${S.report.seed}`, `until ${hex(S.report.time)}`];
    S.sets && lines.push(...S.sets.split("\n").map((l) => `set ${l}`));
    lines.push(...S.changes.map((c) => `poke ${Math.round(c.at)} ${c.name}=#${hex(c.value)}`), `digest ${S.report.digest}`, "---");
    return `${lines.join("\n")}\n${S.compiled}`;
}

function traceCsv() {
    const head = ["time [s]", ...S.about.columns.map((c) => c.name + (c.unit ? ` [${c.unit}]` : ""))].join(",");
    const out = [head];
    for (let i = 0; i < S.trace.n && S.trace.cols[0][i] <= S.now; i += 1) {
        out.push(S.trace.cols.map((c, k) => (k ? inUnit(c[i], S.about.columns[k - 1]) : c[i])).join(","));
    }
    return `${out.join("\n")}\n`;
}

function needsRun() {
    if (!S.played) {
        toast("Run the scenario first");
        return true;
    }
    return false;
}

async function openFile(file) {
    if (!file) {
        return;
    }
    if (file.size > 1 << 20) {
        toast("That file is over 1 MB; scenarios are text and much smaller");
        return;
    }
    const text = (await file.text()).replaceAll("\r\n", "\n");
    let source = text;
    let sets = [];
    const preset = [];
    let seed = null;
    if (text.startsWith("arcrun 1\n")) {
        const cut = text.indexOf("\n---\n");
        if (cut < 0) {
            toast("This .arcrun file is damaged");
            return;
        }
        source = text.slice(cut + 5);
        const head = text.slice(0, cut).split("\n");
        sets = head.filter((l) => l.startsWith("set ")).map((l) => l.slice(4));
        seed = Number(head.find((l) => l.startsWith("seed "))?.slice(5) ?? NaN);
        seed = Number.isSafeInteger(seed) ? seed : null;
        for (const line of head.filter((l) => l.startsWith("poke "))) {
            const [, at, name, bits] = line.match(/^poke (\d+) ([^=]+)=#([0-9a-f]{16})$/) ?? [];
            if (!name) {
                toast("This .arcrun file is damaged");
                return;
            }
            preset.push({ at: Number(at), name, value: unhex(bits) });
        }
    }
    openProject({ id: `p${Date.now().toString(36)}`, name: file.name.replace(/\.\w+$/, ""), source, sets: sets.join("\n"), seed, preset });
    saveProject();
}

// ---- commands ------------------------------------------------------------

const commands = [
    { name: "Run or pause", keys: "Ctrl+Enter", run: toggle },
    { name: "Step one event", keys: "Ctrl+.", run: step },
    { name: "Back to the start", keys: "Ctrl+Backspace", run: () => seek(0) },
    { name: "Rewind 10 %", keys: "Alt+ArrowLeft", run: () => seek(S.now - span() / 10) },
    { name: "Forward 10 %", keys: "Alt+ArrowRight", run: () => seek(S.now + span() / 10) },
    { name: "Undo", keys: "Ctrl+Z", run: undo },
    { name: "Redo", keys: "Ctrl+Shift+Z", run: redo },
    { name: "Search commands", keys: "Ctrl+K", run: () => openPalette() },
    { name: "Show system", keys: "Alt+1", run: () => show("system") },
    { name: "Show code", keys: "Alt+2", run: () => show("code") },
    ...bottomTabs.map((t, i) => ({ name: `Show ${t}`, keys: `Alt+${i + 3}`, run: () => openTab(t) })),
    { name: "Fit system to view", run: () => fitDiagram() },
    { name: "Arrange system automatically", run: () => (remember("arrange"), (S.layout = {}), (diagram.fitted = null), emit("layout")) },
    { name: "Duplicate selected part", run: () => S.selected && duplicateItem(S.selected) },
    { name: "Remove selected part", run: () => S.selected && removeItem(S.selected) },
    { name: "Reset scope zoom", run: () => ((S.view = null), emit("view")) },
    { name: "Hide all signals", run: () => ((S.shown = []), emit("signals")) },
    { name: "New project", run: () => blankProject() },
    { name: "Open file", run: () => $("#file").click() },
    { name: "Export scenario (.arc)", run: () => download(`${fileName()}.arc`, S.source) },
    { name: "Export this run for replay (.arcrun)", run: () => needsRun() || download(`${fileName()}.arcrun`, manifest()) },
    { name: "Export trace (.csv)", run: () => needsRun() || download(`${fileName()}.csv`, traceCsv(), "text/csv") },
    { name: "Export report (.json)", run: () => needsRun() || download(`${fileName()}-report.json`, JSON.stringify({ ...S.report, changes: S.changes }, null, 1), "application/json") },
    { name: "Export sweep (.csv)", run: () => (sweep.results.length && sweep.project === S.project.id ? download(`${fileName()}-sweep.csv`, sweepCsv(), "text/csv") : toast("Run a sweep first")) },
    { name: "Switch light or dark", run: flipTheme },
];

function keyOf(event) {
    const ctrl = event.ctrlKey || event.metaKey;
    const key = event.key.length === 1 ? event.key.toUpperCase() : event.key;
    return `${ctrl ? "Ctrl+" : ""}${event.altKey ? "Alt+" : ""}${event.shiftKey && ctrl ? "Shift+" : ""}${event.altKey && /^Digit/.test(event.code) ? event.code.slice(5) : key}`;
}

const palette = { list: [], at: 0 };
function openPalette() {
    const dialog = $("#palette");
    dialog.open || dialog.showModal();
    $("#palette-text").value = "";
    drawPalette();
}

function drawPalette() {
    const wanted = $("#palette-text").value.toLowerCase().split(/\s+/).filter(Boolean);
    const all = [
        ...commands,
        ...ARC_SCENARIOS.map((s) => ({ name: `Open ${s.name}`, run: () => openProject(s) })),
        ...(S.about?.items ?? []).map((i) => ({ name: `Select ${i.name}`, run: () => (show("system"), select(i.name)) })),
        ...(S.about?.columns ?? []).map((c) => ({ name: `${S.shown.includes(c.name) ? "Hide" : "Plot"} ${c.name}`, run: () => (openTab("scope"), toggleSignal(c.name)) })),
        ...(S.about?.faults ?? []).map((f) => ({ name: `${valueNow(f.name) > 0 ? "Clear" : "Inject"} fault ${f.name}`, run: () => changeNow(f.name, valueNow(f.name) > 0 ? 0 : 1) })),
    ];
    palette.list = all.filter((c) => wanted.every((w) => c.name.toLowerCase().includes(w))).slice(0, 60);
    palette.at = 0;
    $("#palette-text").setAttribute("aria-activedescendant", "cmd-0");
    fill(
        $("#palette-list"),
        palette.list.map((c, i) => h("li", { role: "option", id: `cmd-${i}`, "aria-selected": i === 0, onclick: () => choose(i) }, h("span", {}, c.name), c.keys && h("kbd", {}, c.keys))),
        !palette.list.length && h("li.hint", {}, "Nothing matches"),
    );
}

function choose(i) {
    $("#palette").close();
    palette.list[i]?.run();
}

function startCommands() {
    const box = $("#palette-text");
    box.addEventListener("input", drawPalette);
    box.addEventListener("keydown", (event) => {
        const move = { ArrowDown: 1, ArrowUp: -1 }[event.key];
        if (move && palette.list.length) {
            const items = $$("#palette-list li");
            items[palette.at].setAttribute("aria-selected", false);
            palette.at = (palette.at + move + palette.list.length) % palette.list.length;
            items[palette.at].setAttribute("aria-selected", true);
            items[palette.at].scrollIntoView({ block: "nearest" });
            box.setAttribute("aria-activedescendant", `cmd-${palette.at}`);
            event.preventDefault();
        } else if (event.key === "Enter") {
            event.preventDefault();
            choose(palette.at);
        }
    });
    $("#palette").addEventListener("click", (event) => event.target.id === "palette" && $("#palette").close());
    addEventListener("keydown", (event) => {
        const key = keyOf(event);
        const command = commands.find((c) => c.keys === key) ?? (key === "Ctrl+Y" ? { run: redo } : null);
        // In other text fields Ctrl+Z belongs to the field.
        const field = event.target.matches?.("input[type=text],input[type=number],input[type=search]");
        if ($("#palette").open) {
            return;
        }
        if (command && !(field && /^Ctrl\+(Shift\+)?[ZY]$|Backspace$/.test(key)) && !(event.target.id === "code" && key === "Ctrl+Backspace")) {
            event.preventDefault();
            command.run();
        } else if (key === " " && (event.target === document.body || event.target.id === "scope")) {
            event.preventDefault();
            toggle();
        }
    });
}

// Arrow keys move within a tab list, as screen-reader users expect.
function tabKeys(list) {
    list.addEventListener("keydown", (event) => {
        const d = { ArrowRight: 1, ArrowLeft: -1 }[event.key];
        if (d) {
            const tabs = $$("[role=tab]", list);
            const next = tabs[(tabs.indexOf(document.activeElement) + d + tabs.length) % tabs.length];
            next.focus();
            next.click();
            event.preventDefault();
        }
    });
}

// ---- start ---------------------------------------------------------------

async function start() {
    setTheme(store.get("theme", matchMedia("(prefers-color-scheme: dark)").matches ? "dark" : "light"));
    splitters();
    startDiagram();
    startScope();
    startCode();
    startEvents();
    startTable();
    startCommands();
    watchFrames();
    $$("[role=tablist]").forEach(tabKeys);
    bottomTabs.forEach((t) => $(`#tab-${t}`).addEventListener("click", () => openTab(t)));
    ["projects", "library", "signals"].forEach((t) => $(`#side-${t}`).addEventListener("click", () => openSide(t)));
    $("#tab-system").addEventListener("click", () => show("system"));
    $("#tab-code").addEventListener("click", () => show("code"));
    $$("#pane-nav button").forEach((b) => b.addEventListener("click", () => show(b.dataset.pane === "main" ? document.body.dataset.main : b.dataset.pane)));
    $("#play").addEventListener("click", toggle);
    $("#step").addEventListener("click", step);
    $("#restart").addEventListener("click", () => seek(0));
    $("#pace").addEventListener("change", () => S.playing && play());
    $("#timeline").addEventListener("change", (event) => seek((event.target.value / 10000) * span()));
    $("#seed").addEventListener("change", (event) => {
        const text = event.target.value.trim();
        const seed = text === "" ? null : Number(text);
        if (seed !== null && (!Number.isSafeInteger(seed) || seed < 0)) {
            toast("A seed is a whole number from 0");
            event.target.value = S.seed ?? "";
            return;
        }
        S.seed = seed;
        reopen();
    });
    $("#commands").addEventListener("click", openPalette);
    $("#theme").addEventListener("click", flipTheme);
    $("#zoom-in").addEventListener("click", () => zoomBy(1.25));
    $("#zoom-out").addEventListener("click", () => zoomBy(0.8));
    $("#zoom-fit").addEventListener("click", fitDiagram);
    $("#scope-reset").addEventListener("click", () => ((S.view = null), (S.cursors = []), emit("view")));
    $("#signal-search").addEventListener("input", drawSignals);
    $("#sweep-param").addEventListener("change", sweepRange);
    $("#sweep-measure").addEventListener("change", drawSweep);
    $("#sweep-go").addEventListener("click", runSweep);
    $("#file").addEventListener("change", (event) => (openFile(event.target.files[0]), (event.target.value = "")));
    addEventListener("dragover", (event) => event.preventDefault());
    addEventListener("drop", (event) => {
        event.preventDefault();
        openFile(event.dataTransfer.files[0]);
    });
    $("#export").addEventListener("click", () => {
        openPalette();
        $("#palette-text").value = "export";
        drawPalette();
    });
    $("#title").addEventListener("change", (event) => {
        const name = event.target.value.trim() || "Untitled";
        event.target.value = name;
        own();
        S.project.name = name;
        saveProject();
        emit("project");
    });
    on("project", () => {
        drawProjects();
        document.activeElement === $("#title") || ($("#title").value = S.project.name);
        $("#seed").value = S.seed ?? "";
        document.title = `${S.project.name} – Arc Lab`;
    });
    on("run about", () => {
        drawTransport();
        drawInspector();
    });
    on("about", () => {
        drawLibrary();
        drawSweepForm();
    });
    on("about signals", drawSignals);
    on("selected signals", drawInspector);
    on("data about run", () => {
        drawClock();
        drawMarks();
        drawResults();
    });
    on("data", () => {
        updateSignals();
        updateInspector();
    });
    on("data tab", drawNetwork);
    on("data tab", drawProfile);
    on("runs project data about", () => $("#panel-runs").hidden || drawRuns());
    on("tab runs", drawRuns);
    on("sweep project tab", drawSweep);
    openSide("projects");
    openTab("scope");
    show("system");
    try {
        await engine.boot();
    } catch (error) {
        $("#state").textContent = `The engine could not start: ${error.message}`;
        return;
    }
    const last = store.get("last", "");
    openProject([...ARC_SCENARIOS, ...projects()].find((p) => p.id === last) ?? ARC_SCENARIOS[0]);
}

start();
