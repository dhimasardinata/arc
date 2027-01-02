# Scenario language

A scenario is a text file. Order of declarations does not matter for names, but
it does decide ties: see [Semantics](./semantics). The blocks on this page are
compiled by the test suite.

## Header

```arc
scenario "Tank"            # title
about "One line of context."
seed 7                     # for every random draw; default 1
run 2 h                    # how long
record every 10 s          # trace interval; default is the run length / 500
solver auto tol 1e-6 step 10 s
state level = 0 m rate 1 mm/s
```

`solver auto` uses an exact closed form where a state is linear in itself and
alone, and adaptive RK45 everywhere else. `rk45` and `rk4` force one method.
`tol` is relative. `step` is the largest step and how far conditions look ahead.
`trace a, b.c` limits recording to the named values.

## Values

| Declaration | Meaning |
| --- | --- |
| `param k = 2 W/K in 0 W/K..9 W/K "help"` | Fixed during a run unless changed from outside. A value outside the range is refused. |
| `let p = k * (a - b)` | A formula, always up to date |
| `var n = 0` | Keeps its value until a handler assigns it |
| `state x = 1 m rate v` | Integrated over time; handlers may also assign it |
| `fault stuck at 3 h for 10 min "help"` | 0 or 1; scheduled, injected from outside, or assigned |

Add `[unit]` after a name to choose how it is shown: `let t [degC] = …`.

## Units

Every value has a dimension and the compiler checks it. Stored values are SI;
units only matter in text. Write a unit after a number: `9.6 kbps`, `5.5 W/m2/K`.
`*` and `/` inside a unit take no blanks. Prefixes p n u m k M G work on most.
Besides SI: `min h day degC rpm deg % ppm bar Wh Ah L B bps`.

`degC` is absolute: `20 degC` is 293.15 K. Differences are in `K`.

## Expressions

`+ - * / ^`, `< <= > >= == !=`, `and or not`, `test ? a : b`, and

- `abs sign sqrt exp log log10 sin cos tanh floor round mod(a, b) db undb`
- `min(a, b) max(a, b) clamp(x, low, high)`
- over an array: `sum mean min max count`, as in `mean(node.level)`
- random, only in handlers and initial values: `uniform(a, b) normal(mean, sd)
  exponential(mean) chance(p)`
  `chance` of 1 or more is always true
- `time`, `pi`, and `index` inside an array of parts. An index `row[i]` drops any
  fraction of `i`

## Handlers

```arc
run 10 s
var n = 0
var late = 0
state x = 0 rate 1 / 1 s

every 1 s phase 200 ms { n += 1 }       # first run at the phase, default 0
at 5 s { x = 0; log "reset", n }
when x > 3 { late += 1 }                # once each time it becomes true
when n >= 8 { if late > 9 { stop } else { require n < 9 "n stays small" } }
```

`when` also fires at the start if its condition already holds. `on x { … }` runs
when a message delivers `x`, even with the same value; see *Links*. `require`
fails the run if its condition is false.

## Parts

```arc
run 1 min
part Tank {
    in flow                      # must be given
    in leak = 0 L/s              # has a default
    param area = 0.5 m2
    state level = 0 m rate (flow - leak) / area
    let full = level > 1 m
}
use first = Tank(flow = 2 L/s)
use row[3] = Tank(flow = (1 + index) * 1 L/s, leak = index > 0 ? row[index - 1].level * 1 L/(m*s) : 0 L/s)
measure deepest = max(max(row.level))
expect first.full == 0
```

## Links

A link is a shared, serial channel. A message occupies it for size / rate, then
arrives after latency and jitter, or is lost.

```arc
run 1 min
var seen = 0
link radio {
    rate 20 kbps
    latency 80 ms
    jitter 40 ms      # uniform extra delay, 0 to this
    loss 10 %         # may be a formula
    queue 8           # longest wait, counted in messages of this size
    retry 2           # attempts after a loss
    timeout 200 ms    # before each retry
}
every 1 s { send radio 24 B { seen = time / 1 s } }
var received = 0
on seen { received += 1 }
measure delivered [%] = final(radio.arrived / max(radio.sent, 1))
```

A message is dropped when it would have to wait longer than `queue` times its own
airtime. With messages of one size that is the number waiting; a small message
behind a big one is dropped sooner.

The assignments are evaluated when sending and applied on arrival. Up to four
per message. `sent arrived lost dropped airtime` can be read.

## Results

`measure name = max|min|mean|final(expression)` is sampled at every record
instant, so a spike between two samples is not seen; use a `when` for those.
`expect condition "why"` is judged at the end and sets the exit status.
