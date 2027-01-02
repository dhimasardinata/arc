// The system canvas: parts, values and the formulas that connect them. It is a
// projection of the scenario text; editing here rewrites the text.

const diagram = { x: 0, y: 0, zoom: 1, nodes: new Map(), drag: null };
const nodeWidth = 176;
const headHeight = 26;
const rowHeight = 18;

// What a node shows: ports for parts, one value for everything else.
function buildNodes() {
    const nodes = new Map();
    const parts = new Map(S.about.parts.map((p) => [p.name, p]));
    for (const item of S.about.items) {
        const node = { item, name: item.name, kind: item.kind, inputs: [], outputs: [], wants: [] };
        if (item.kind === "use") {
            const part = parts.get(item.part);
            node.inputs = (part?.inputs ?? []).map((i) => ({ name: i.name, arg: item.args.find((a) => a.name === i.name) }));
            node.part = part;
        } else {
            node.outputs = [item.name];
            (item.from ?? []).length && (node.inputs = [{ name: "", from: item.from }]);
        }
        nodes.set(item.name, node);
    }
    const edges = [];
    for (const node of nodes.values()) {
        node.inputs.forEach((input, port) => {
            for (const path of new Set(input.arg?.from ?? input.from ?? [])) {
                const [owner, ...rest] = path.replace(/\[[^\]]*\]/g, "").split(".");
                const source = nodes.get(owner);
                if (!source || source === node) {
                    continue;
                }
                const output = source.kind === "use" ? rest.join(".") : owner;
                if (!source.outputs.includes(output)) {
                    source.outputs.push(output);
                }
                edges.push({ from: source, output, to: node, port });
            }
        });
    }
    for (const node of nodes.values()) {
        // A part nobody reads from still shows something worth watching.
        if (node.kind === "use" && !node.outputs.length) {
            node.outputs = (node.part?.outputs ?? []).slice(0, 2);
        }
        node.h = headHeight + Math.max(1, node.inputs.length, node.outputs.length) * rowHeight + 8;
    }
    return { nodes, edges };
}

// Layers by longest path, ignoring the edges that close loops.
function arrange(nodes, edges) {
    const order = [...nodes.values()];
    const depth = new Map(order.map((n) => [n, 0]));
    const into = new Map(order.map((n) => [n, edges.filter((e) => e.to === n).map((e) => e.from)]));
    const state = new Map();
    const visit = (n) => {
        if (state.get(n) === 2) {
            return depth.get(n);
        }
        state.set(n, 1);
        let d = 0;
        for (const from of into.get(n)) {
            if (state.get(from) !== 1) {
                d = Math.max(d, visit(from) + 1);
            }
        }
        state.set(n, 2);
        depth.set(n, d);
        return d;
    };
    order.forEach(visit);
    const layers = [];
    order.forEach((n) => (layers[depth.get(n)] ??= []).push(n));
    const spots = new Map();
    layers.forEach((layer, i) => {
        if (i) {
            const mean = (n) => {
                const ys = into.get(n).map((f) => spots.get(f)?.y).filter((y) => y !== undefined);
                return ys.length ? ys.reduce((a, b) => a + b, 0) / ys.length : 1e9;
            };
            layer.sort((a, b) => mean(a) - mean(b));
        }
        let y = 0;
        // Long layers wrap, so a flat scenario does not become one tall column.
        layer.forEach((n) => {
            spots.set(n, { x: i * (nodeWidth + 72), y });
            y += n.h + 28;
        });
    });
    return spots;
}

const portIn = (n, port) => ({ x: n.x, y: n.y + headHeight + 4 + (port + 0.5) * rowHeight });
const portOut = (n, output) => ({ x: n.x + nodeWidth, y: n.y + headHeight + 4 + (n.outputs.indexOf(output) + 0.5) * rowHeight });

function wire(a, b) {
    if (b.x > a.x + 24) {
        const mid = Math.max(28, (b.x - a.x) / 2);
        return `M${a.x} ${a.y}C${a.x + mid} ${a.y} ${b.x - mid} ${b.y} ${b.x} ${b.y}`;
    }
    // A feedback edge runs below every node it passes.
    const between = [...diagram.nodes.values()].filter((n) => n.x < a.x + 30 && n.x + nodeWidth > b.x - 30);
    const low = Math.max(a.y, b.y, ...between.map((n) => n.y + n.h)) + 24;
    const r = 12;
    return `M${a.x} ${a.y}h${r}q${r} 0 ${r} ${r}V${low - r}q0 ${r} ${-r} ${r}H${b.x - r}q${-r} 0 ${-r} ${-r}V${b.y + r}q0 ${-r} ${r} ${-r}h${r}`;
}

function drawDiagram() {
    const svg = $("#diagram");
    if (!S.about) {
        return;
    }
    const { nodes, edges } = buildNodes();
    const spots = arrange(nodes, edges);
    for (const n of nodes.values()) {
        const at = S.layout[n.name] ?? spots.get(n);
        n.x = at.x;
        n.y = at.y;
    }
    diagram.nodes = nodes;
    diagram.edges = edges;
    const faults = new Set(S.about.faults.map((f) => f.name.split(/[.[]/)[0]));
    const links = new Set(S.about.links.map((l) => l.name.split(/[.[]/)[0]));
    const wires = h("g");
    for (const e of edges) {
        e.path = h("path.wire", { d: wire(portOut(e.from, e.output), portIn(e.to, e.port)) });
        e.path.append(h("title", {}, `${e.from.name}${e.from.kind === "use" ? `.${e.output}` : ""} → ${e.to.name}${e.to.inputs[e.port].name ? `.${e.to.inputs[e.port].name}` : ""}`));
        wires.append(e.path);
    }
    const boxes = h("g");
    for (const n of nodes.values()) {
        n.values = [];
        const count = n.item.count > 1 || n.item.array ? ` ×${n.item.count}` : "";
        const label = n.kind === "use" ? n.item.part : n.kind;
        n.el = h(
            `g.node.${n.kind}`,
            {
                transform: `translate(${n.x} ${n.y})`,
                tabindex: 0,
                role: "button",
                "aria-label": `${n.name}${count}, ${label}`,
                "data-name": n.name,
            },
            h("rect.box", { width: nodeWidth, height: n.h, rx: 3 }),
            h("path.head", { d: `M0 ${headHeight}H${nodeWidth}` }),
            h("text.name", { x: 9, y: 17 }, clip(n.name + count, 15)),
            h("text.kind", { x: nodeWidth - 9, y: 17, "text-anchor": "end" }, clip(label, 11)),
            faults.has(n.name) && h("circle.fault-dot", { cx: nodeWidth - 1, cy: 1, r: 4 }, h("title", {}, "can fail")),
            links.has(n.name) && h("text.link-mark", { x: nodeWidth - 9, y: n.h + 12, "text-anchor": "end" }, "radio / bus"),
        );
        n.inputs.forEach((input, i) => {
            const y = headHeight + 4 + (i + 0.5) * rowHeight;
            n.el.append(
                h("circle.port.in", { cx: 0, cy: y, r: 4, "data-in": input.name }),
                h("text.port-name", { x: 9, y: y + 4 }, clip(input.name, n.outputs.length ? 10 : 22)),
            );
        });
        n.outputs.forEach((output, i) => {
            const y = headHeight + 4 + (i + 0.5) * rowHeight;
            const value = h("text.value", { x: nodeWidth - 9, y: y + 4, "text-anchor": "end" });
            value.path = n.kind === "use" ? `${n.name}.${output}` : n.name;
            value.short = n.kind === "use" ? output : "";
            n.values.push(value);
            n.el.append(h("circle.port.out", { cx: nodeWidth, cy: y, r: 4, "data-out": output }), value);
        });
        boxes.append(n.el);
    }
    diagram.ghost = h("path.wire.ghost", { hidden: true });
    diagram.world = h("g", {}, wires, boxes, diagram.ghost);
    const focused = document.activeElement?.closest?.(".node")?.dataset.name;
    svg.replaceChildren(h("title", {}, "System diagram"), diagram.world);
    focused && nodes.get(focused)?.el.focus({ preventScroll: true });
    if (diagram.fitted !== S.project.id) {
        diagram.fitted = S.project.id;
        fitDiagram();
    }
    place();
    drawValues();
    markSelected();
}

const clip = (text, n) => (text.length > n ? `${text.slice(0, n - 1)}…` : text);

function place() {
    diagram.world?.setAttribute("transform", `translate(${diagram.x} ${diagram.y}) scale(${diagram.zoom})`);
    $("#zoom-level").textContent = `${Math.round(diagram.zoom * 100)} %`;
}

function fitDiagram() {
    const nodes = [...diagram.nodes.values()];
    const box = $("#diagram").getBoundingClientRect();
    if (!nodes.length || !box.width) {
        diagram.fitted = null;
        return;
    }
    const left = Math.min(...nodes.map((n) => n.x)) - 24;
    const top = Math.min(...nodes.map((n) => n.y));
    const right = Math.max(...nodes.map((n) => n.x + nodeWidth)) + 24;
    const low = Math.max(...nodes.map((n) => n.y + n.h)) + 32;
    diagram.zoom = Math.min(1.15, (box.width - 48) / (right - left), (box.height - 56) / (low - top));
    // Stay readable: on a small screen start at the left and let the user pan.
    diagram.zoom = Math.max(0.6, diagram.zoom);
    const wide = (right - left) * diagram.zoom > box.width;
    diagram.x = wide ? 8 - left * diagram.zoom : (box.width - (right + left) * diagram.zoom) / 2;
    diagram.y = (box.height - (low + top) * diagram.zoom) / 2;
    place();
}

function zoomBy(factor, cx, cy) {
    const box = $("#diagram").getBoundingClientRect();
    cx ??= box.width / 2;
    cy ??= box.height / 2;
    const next = Math.min(3, Math.max(0.2, diagram.zoom * factor));
    diagram.x = cx - ((cx - diagram.x) * next) / diagram.zoom;
    diagram.y = cy - ((cy - diagram.y) * next) / diagram.zoom;
    diagram.zoom = next;
    place();
}

function drawValues() {
    for (const n of diagram.nodes.values()) {
        for (const el of n.values ?? []) {
            const at = column(el.path);
            const c = S.about.columns[at];
            const text = c ? withUnit(S.sample?.[at + 1], c, 3) : "";
            const room = n.inputs.some((i) => i.name) ? 15 : 24;
            const name = el.short && el.short.length + text.length + 1 <= room ? `${el.short} ` : "";
            el.textContent = text ? name + text : el.short;
        }
    }
    for (const fault of S.about?.faults ?? []) {
        const node = diagram.nodes.get(fault.name.split(/[.[]/)[0]);
        const active = fault.count === 1 && valueNow(fault.name) > 0;
        node?.el.classList.toggle("failed", Boolean(active));
    }
}

function markSelected() {
    for (const n of diagram.nodes.values()) {
        n.el?.classList.toggle("selected", n.name === S.selected);
    }
    for (const e of diagram.edges ?? []) {
        e.path.classList.toggle("hot", e.from.name === S.selected || e.to.name === S.selected);
    }
}

function moveNode(node, x, y) {
    node.x = x;
    node.y = y;
    node.el.setAttribute("transform", `translate(${x} ${y})`);
    for (const e of diagram.edges) {
        if (e.from === node || e.to === node) {
            e.path.setAttribute("d", wire(portOut(e.from, e.output), portIn(e.to, e.port)));
        }
    }
}

// Pins every node where it is now, so moving one does not reshuffle the rest.
function pinAll() {
    for (const n of diagram.nodes.values()) {
        S.layout[n.name] = { x: Math.round(n.x), y: Math.round(n.y) };
    }
}

function connect(path, node, inputName) {
    if (!inStep()) {
        return;
    }
    const input = node.inputs.find((i) => i.name === inputName);
    if (node.kind !== "use" || !input) {
        toast("Connect to an input of a part; formulas are edited in the code");
        return;
    }
    if (input.arg) {
        replaceSpan(input.arg, `${inputName} = ${path}`, `connect ${path}`);
        return;
    }
    const text = slice(node.item);
    const close = text.lastIndexOf(")");
    const empty = /\(\s*$/.test(text.slice(0, close));
    replaceSpan(node.item, `${text.slice(0, close)}${empty ? "" : ", "}${inputName} = ${path}${text.slice(close)}`, `connect ${path}`);
}

function removeItem(name) {
    if (!inStep()) {
        return;
    }
    const item = S.about?.items.find((i) => i.name === name);
    if (item) {
        S.selected = null;
        delete S.layout[name];
        replaceSpan(item, "", `remove ${name}`);
        emit("selected");
    }
}

function duplicateItem(name) {
    if (!inStep()) {
        return;
    }
    const item = S.about?.items.find((i) => i.name === name);
    if (!item) {
        return;
    }
    const fresh = freeName(name.replace(/\d+$/, ""));
    const text = slice(item).replace(new RegExp(`^(\\w+\\s+)${name}\\b`), `$1${fresh}`);
    const node = diagram.nodes.get(name);
    S.layout[fresh] = { x: node.x + 32, y: node.y + node.h + 24 };
    edit(`${S.source.trimEnd()}\n${text}\n`, `duplicate ${name}`);
    select(fresh);
}

function freeName(base) {
    const used = new Set([...S.source.matchAll(/\b[A-Za-z_]\w*/g)].map((m) => m[0]));
    let n = 2;
    let name = base;
    while (used.has(name)) {
        name = `${base}${n}`;
        n += 1;
    }
    return name;
}

function select(name) {
    S.selected = name;
    emit("selected");
}

function startDiagram() {
    const svg = $("#diagram");
    const at = (event) => {
        const box = svg.getBoundingClientRect();
        return { x: (event.clientX - box.left - diagram.x) / diagram.zoom, y: (event.clientY - box.top - diagram.y) / diagram.zoom };
    };
    const nodeOf = (target) => diagram.nodes.get(target.closest?.(".node")?.dataset.name);
    svg.addEventListener("pointerdown", (event) => {
        if (event.button > 1) {
            return;
        }
        const node = nodeOf(event.target);
        const start = at(event);
        svg.setPointerCapture(event.pointerId);
        if (event.target.dataset.out !== undefined) {
            diagram.drag = { mode: "wire", node, output: event.target.dataset.out };
        } else if (node) {
            diagram.drag = { mode: "node", node, dx: start.x - node.x, dy: start.y - node.y, before: shot(`move ${node.name}`) };
            select(node.name);
            node.el.focus({ preventScroll: true });
        } else {
            diagram.drag = { mode: "pan", x: event.clientX - diagram.x, y: event.clientY - diagram.y };
            S.selected && select(null);
        }
    });
    svg.addEventListener("pointermove", (event) => {
        const d = diagram.drag;
        if (!d) {
            return;
        }
        const p = at(event);
        if (d.mode === "pan") {
            diagram.x = event.clientX - d.x;
            diagram.y = event.clientY - d.y;
            place();
        } else if (d.mode === "node") {
            if (!d.moved && Math.hypot(p.x - d.dx - d.node.x, p.y - d.dy - d.node.y) * diagram.zoom < 4) {
                return;
            }
            d.moved = true;
            moveNode(d.node, Math.round((p.x - d.dx) / 8) * 8, Math.round((p.y - d.dy) / 8) * 8);
        } else {
            diagram.ghost.removeAttribute("hidden");
            diagram.ghost.setAttribute("d", wire(portOut(d.node, d.output), p));
        }
    });
    const finish = (event) => {
        const d = diagram.drag;
        diagram.drag = null;
        if (d?.mode === "node" && d.moved) {
            history.past.push(d.before);
            history.future = [];
            pinAll();
            emit("layout");
        } else if (d?.mode === "wire") {
            diagram.ghost.setAttribute("hidden", "");
            const target = document.elementFromPoint(event.clientX, event.clientY);
            const node = target && nodeOf(target);
            if (node && node !== d.node) {
                const p = at(event);
                const port = target.dataset.in ?? node.inputs[Math.floor((p.y - node.y - headHeight - 4) / rowHeight)]?.name;
                connect(d.node.kind === "use" ? `${d.node.name}.${d.output}` : d.node.name, node, port);
            }
        }
    };
    svg.addEventListener("pointerup", finish);
    svg.addEventListener("pointercancel", finish);
    svg.addEventListener(
        "wheel",
        (event) => {
            event.preventDefault();
            const box = svg.getBoundingClientRect();
            if (event.ctrlKey || event.metaKey || !event.shiftKey) {
                zoomBy(Math.exp(-event.deltaY * 0.0015), event.clientX - box.left, event.clientY - box.top);
            } else {
                diagram.x -= event.deltaY;
                place();
            }
        },
        { passive: false },
    );
    svg.addEventListener("focusin", (event) => {
        const node = nodeOf(event.target);
        if (node && S.selected !== node.name) {
            select(node.name);
        }
    });
    svg.addEventListener("keydown", (event) => {
        const node = nodeOf(event.target);
        const moves = { ArrowLeft: [-8, 0], ArrowRight: [8, 0], ArrowUp: [0, -8], ArrowDown: [0, 8] };
        if (!node) {
            return;
        }
        if (moves[event.key]) {
            remember("nudge");
            moveNode(node, node.x + moves[event.key][0], node.y + moves[event.key][1]);
            pinAll();
            emit("layout");
        } else if (event.key === "Delete" || event.key === "Backspace") {
            removeItem(node.name);
        } else if (event.key === " ") {
            select(node.name);
        } else if (event.key === "Enter") {
            show("code");
            jumpTo(node.item.line);
        } else {
            return;
        }
        event.preventDefault();
        event.stopPropagation();
    });
    svg.addEventListener("dblclick", (event) => {
        const node = nodeOf(event.target);
        if (node) {
            show("code");
            jumpTo(node.item.line);
        } else {
            fitDiagram();
        }
    });
    svg.addEventListener("dragover", (event) => event.preventDefault());
    svg.addEventListener("drop", (event) => {
        const id = event.dataTransfer.getData("text/arc-part");
        if (id) {
            event.preventDefault();
            addPart(id, at(event));
        }
    });
    on("about layout", drawDiagram);
    on("data", drawValues);
    on("selected", markSelected);
    new ResizeObserver(() => diagram.fitted === null && S.about && fitDiagram()).observe(svg);
}
