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
to be independent stays in the main lane. *Cost:* about 600 lines; a failed run
leaves other parts slightly ahead; old snapshots no longer load. *Would change it:*
a faster way to share one queue between cores.

## 11. Lanes run ahead by the delay of their links

Lanes that write to each other advance together by the shortest delay between them,
then swap messages. Running ahead on a guess and rolling back would also work for
links without delay, but needs saved state per event and a bound on memory.
Simultaneous messages keep the order of one queue: it depends on the sender's number
and its own count, both known in the sender's lane. The engine estimates at the start
how many events fit into one delay, and keeps one queue below about 128, where lanes
were slower in measurements. *Cost:* about 800 lines; up to about 15 % slower on one
thread just above that limit; one radio channel shared by all elements still means one
core. *Would change it:* large worlds whose links have hardly any delay.

## 12. More lanes for larger worlds, not larger lanes

A fixed number of lanes let each one outgrow the cache at ten million elements. Now a
lane holds about 2,000 elements, and neighbouring lanes share one delivery of messages,
so that swapping them does not cost more with more lanes. Initial values, first events
and snapshots are computed in pieces that do not depend on the number of threads. If a
piece fails, one thread does the whole step again in order, which keeps the error the
same. *Cost:* snapshots from before this change no longer load; a start that fails takes
longer. *Would change it:* worlds too large for 32-bit sizes, which stop at 134 million
stored values and 4 GB per snapshot today.
