// Parts to start from. Each is plain scenario text: adding one pastes its
// definition (once) and a `use` line.

const library = [
    {
        id: "Sine",
        about: "A sine wave around a mean",
        text: `part Sine {
    param mean = 0
    param swing = 1
    param period = 10 s
    let out = mean + swing * sin(2 * pi * time / period)
}`,
        use: "Sine()",
    },
    {
        id: "Pulse",
        about: "A square wave with a duty cycle",
        text: `part Pulse {
    param period = 10 s
    param duty = 50 % in 1 %..99 %
    var out = 0
    every period { out = 1 }
    every period phase period * duty { out = 0 }
}`,
        use: "Pulse()",
    },
    {
        id: "Lag",
        about: "First-order lag: follows its input with a time constant",
        text: `part Lag {
    in input
    param tau = 5 s
    state out = 0 rate (input - out) / tau
}`,
        use: "Lag(input = 1)",
    },
    {
        id: "Spring",
        about: "Mass on a damped spring",
        text: `part Spring {
    in force
    param mass = 1 kg
    param stiffness = 40 N/m
    param damping = 0.8 N*s/m
    state position = 0.1 m rate speed
    state speed = 0 m/s rate (force - stiffness * position - damping * speed) / mass
    let energy = 0.5 * mass * speed ^ 2 + 0.5 * stiffness * position ^ 2
}`,
        use: "Spring(force = 0 N)",
    },
    {
        id: "HeatedBody",
        about: "A mass that heats up and loses heat to its surroundings",
        text: `part HeatedBody {
    in heat
    in around
    param capacity = 500 J/K
    param loss = 0.8 W/K
    state temp = 20 degC rate (heat - loss * (temp - around)) / capacity
}`,
        use: "HeatedBody(heat = 20 W, around = 20 degC)",
    },
    {
        id: "Thermostat",
        about: "On-off control with a dead band",
        text: `part Thermostat {
    in temp
    param target = 40 degC
    param band = 2 K
    var on = 0
    when temp < target - band { on = 1 }
    when temp > target { on = 0 }
}`,
        use: "Thermostat(temp = 20 degC)",
    },
    {
        id: "NoisySensor",
        about: "Samples its input with noise; can get stuck",
        text: `part NoisySensor {
    in value
    param period = 1 s
    param noise = 0.05
    fault stuck
    var reading = 0
    every period { if not stuck { reading = value + normal(0, noise) } }
}`,
        use: "NoisySensor(value = 1)",
    },
    {
        id: "RcFilter",
        about: "Resistor-capacitor low-pass filter",
        text: `part RcFilter {
    in input
    param resistance = 10 kohm
    param capacitance = 100 uF
    state output = 0 V rate (input - output) / (resistance * capacitance)
}`,
        use: "RcFilter(input = 5 V)",
    },
    {
        id: "RadioLink",
        about: "Sends its input over a lossy, delayed link",
        text: `part RadioLink {
    in value
    param period = 1 s
    param loss_rate = 10 %
    var received = 0
    link air {
        rate 50 kbps
        latency 20 ms
        jitter 10 ms
        loss loss_rate
    }
    every period { send air 16 B { received = value } }
}`,
        use: "RadioLink(value = 1)",
    },
];

// A place near the top left of the view that no other part covers.
function freeSpot() {
    const spot = { x: (40 - diagram.x) / diagram.zoom, y: (40 - diagram.y) / diagram.zoom };
    const taken = Object.values(S.layout);
    while (taken.some((p) => Math.abs(p.x - spot.x) < nodeWidth && Math.abs(p.y - spot.y) < 90)) {
        spot.y += 100;
    }
    return spot;
}

function addPart(id, at) {
    const entry = library.find((p) => p.id === id);
    const known = S.about?.parts.some((p) => p.name === id);
    const name = freeName(id[0].toLowerCase() + id.slice(1));
    let use = entry?.use;
    if (known) {
        // Copy the connections of an existing one: their units already fit.
        const other = S.about.items.find((i) => i.part === id);
        use = other ? slice(other).replace(/^[^=]*=\s*/, "") : (use ?? `${id}()`);
    }
    pinAll();
    at ??= freeSpot();
    S.layout[name] = { x: Math.round(at.x / 8) * 8, y: Math.round(at.y / 8) * 8 };
    const body = known ? "" : `\n${entry.text}\n`;
    edit(`${S.source.trimEnd()}\n${body}\nuse ${name} = ${use}\n`, `add ${id}`);
    select(name);
    toast(`Added ${name}`);
}
