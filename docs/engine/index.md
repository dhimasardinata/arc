# Arc Engine

Simulate devices, control loops, physics and networks without hardware. One
engine runs in the terminal, in C++ and Python programs, in CI and in a browser,
and gives the same answer bit for bit in all of them.

It needs a C++23 compiler. It does not need ESP-IDF, a board or a network.
It is separate from the firmware headers: nothing in `components/arc` changed.

## Five minutes

```sh
git clone https://github.com/dhimasardinata/arc && cd arc
tools/engine.sh build                                # g++ or clang++
build/engine/arc-sim run scenarios/greenhouse.arc    # three days in under 0.1 s
tools/engine.sh lab                                  # needs clang and wasm-ld
```

Open `build/engine/arc-lab.html` in a browser. It is one file, works offline and
sends nothing anywhere. Then:

1. Press **Run**. The scope shows the greenhouse, the right side shows results.
2. Drag the time slider back to day two and press **Inject** beside `fan.jammed`.
3. Press **Continue**. The run branches from there.
4. Open **Runs** and tick *Run 1* to lay the two over each other.
5. Press **Export** and pick *Export this run for replay*.
6. `build/engine/arc-sim replay intelligent-greenhouse.arcrun` reruns it
   natively and compares digests.

## A first scenario

```arc
scenario "Room with a fan"
run 24 h

param outside = 35 degC
var fan = 0
state room = 30 degC rate (outside - room) / 30 min - fan * 8 K / 20 min

when room > 32 degC { fan = 1 }
when room < 28 degC { fan = 0 }

measure hottest = max(room)
expect hottest < 33 degC "the fan keeps up"
```

The same in C++ is [`engine/examples/room.cpp`](https://github.com/dhimasardinata/arc/blob/main/engine/examples/room.cpp).

## Pages

| Page | What it answers |
| --- | --- |
| [Language](./language) | How do I write a scenario? |
| [Semantics](./semantics) | What exactly is guaranteed about time, order and numbers? |
| [Interfaces](./interfaces) | Command line, browser, C++, virtual board, Python, C |
| [Architecture](./architecture) | How is it built, and where does new code go? |
| [Verification](./verification) | How do we know it is right? |
| [Benchmarks](./benchmarks) | How fast is it, measured how? |
| [Security](./security) | What can an untrusted scenario do? |
| [Limits and roadmap](./limits) | What does it not do? What comes next? |
| [Decisions](./decisions) | Why is it like this? |
