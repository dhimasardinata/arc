# Decisions

Short records: what was chosen, why, and what would change our mind.

## 1. A separate engine, not an extension of the firmware headers

127 of 220 Arc headers include the SDK, and the old `arc::sim` has pin traces
but no time, queue, physics or snapshots. Bending it would have risked verified
firmware behaviour for little reuse. *Cost:* SDK driver code cannot run in the
engine.

## 2. A small language instead of only a C++ API

The browser cannot compile C++, untrusted C++ cannot be confined, and dependency
analysis needs to see formulas. The C++ API writes the language, so there is one
meaning. *Cost:* a parser to maintain, and no arbitrary code inside a scenario.

## 3. Own elementary functions

`libm` differs between platforms in the last bit, and one bit is enough to break
replay. Ours use only operations IEEE 754 defines exactly. Measured error against
glibc: 1 unit in the last place, `tanh` 4. *Cost:* slower than vector libraries.

## 4. A 4-ary heap for the event queue

`engine/bench/queue_bench.cpp` compares five structures, all with the same pop
order. Nanoseconds per pop and push:

| Workload | Depth | Binary | 4-ary | 8-ary | Radix | Calendar |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| exponential | 1,000 | 70 | 63 | 67 | 51 | 80 |
| exponential | 100,000 | 151 | 111 | 115 | 68 | 95 |
| exponential | 1,000,000 | 664 | 429 | 439 | 90 | 181 |

The calendar queue went quadratic when events cluster or tie, which is the normal
case here. Radix wins from 100,000 pending events on uneven times, but lost on
periodic ones (163 against 137 ns at a million). Cohorts already keep queues
short. Since no. 10, independent timers sit in many short queues, which removes
the case where radix would win.

## 5. Look-ahead for conditions

Checking conditions at each step would tie accuracy to the step. Instead an
island integrates ahead, brackets the crossing and refines lazily. The first
version bisected to 1 ns eagerly and was dominated by work that the next event
threw away. Resolution is now `tol × step`. *Cost:* pulses shorter than a
look-ahead can be missed.

## 6. Observation must not disturb

Reading a state between steps would change step sizes, so a plotted run would
differ from an unplotted one. Reads now integrate on the side and are undone.
*Cost:* repeated work when many samples fall inside one step.

## 7. Plain JavaScript in one file

No framework, package or build server: the lab is a file that will still open in
ten years. *Cost:* more code of our own for lists, history and layout.

## 8. Cause follows change, not access

A condition on a continuous value blames the last event that *changed* something
feeding it. Blaming whoever triggered the recomputation named sensors that had
merely looked.

## 9. Solver error relative to each value's own size

The first version had a floor of 1e-9 in the display unit, so the same model
gave other results in `pF` than in `F`. The floor now follows the largest size
each state has reached. *Cost:* eight more bytes per state in every snapshot, and
snapshots and digests from before this change no longer match.

## 10. Many short queues instead of a faster one

With one queue, a million entities are visited in time order, which is random
order in memory. Most of the time went into waiting for memory, so a better queue
alone could not fix it. Lanes change the order of the work, not of the results,
and give parallelism for free. The split is conservative: whatever cannot be shown
to be independent stays in the main lane. *Cost:* about 600 lines; a main loop
much faster than the elements pays for looking at the lanes (up to 17 % in the worst case
we built); a failed run leaves other parts slightly ahead; old snapshots no longer
load. *Would change it:* scenarios of elements that only talk over links; they need
a look-ahead from link delay, which lanes do not have.
