#pragma once

// A running scenario: virtual time, events, islands, links, snapshots.
//
// Every mutable value lives in a flat array, so copying a world is a handful of
// memory copies. Continuous states advance only when an event touches them.
// Observation never feeds back: reading a world cannot change its future.

#include "arc/engine/compile.hpp"
#include "arc/engine/queue.hpp"

namespace arc::engine {

enum class Status : u8 {
    ok,       // reached the requested time
    drain,    // the trace buffer is full; take the rows and continue
    budget,   // used up the handler runs allowed for this call
    stopped,  // the scenario executed `stop`
    failed,   // see World::why
};

// Slower settings that must not change results. The tests rely on them.
struct Oracle {
    bool scan{};       // linear-search queue instead of the heap
    bool split{};      // one queue entry per element instead of cohorts
    bool eager{};      // advance every island at every event
    u32 solver{none};  // replace the scenario's solver
};

enum class Mark : u32 { note,
                        raise,
                        clear,
                        lost,
                        dropped,
                        arrived,
                        fire,
                        poke,
                        failed };

struct Note {
    i64 time{};
    double value{};
    u32 id{};
    u32 cause{};
    u32 unit{};
    u32 item{};
    Mark mark{};
    u32 ref{};  // syntax node, link or symbol, by mark
};

struct Load {
    double value[4]{};
    u32 slot[4]{};
    u32 on[4]{none, none, none, none};
    u32 count{};
    u32 link{none};
    u32 link_item{};
    u32 next{none};  // free list
};

struct Core {
    i64 now{};
    u64 events{};
    u64 work{};
    u64 seed{};
    u32 id{};
    u32 seq{};
    u32 pokes{};
    u32 free{none};
    u32 delta{};
    u32 stopped{};
    u32 begun{};
    u32 failed{};
};

inline constexpr u32 delta_plan = delta_last - 1U;
inline constexpr u32 unit_poke = 0U;
inline constexpr u32 unit_arrive = unit_limit;
inline constexpr u32 unit_step = unit_limit + 1U;

[[nodiscard]] constexpr double seconds(const i64 ns) noexcept
{
    return static_cast<double>(ns) * 1e-9;
}

[[nodiscard]] inline i64 nanos(const double s) noexcept
{
    return static_cast<i64>(math::floor(s * 1e9 + 0.5));
}

struct World {
    const Program& p;
    Limits limits{};
    Oracle oracle{};
    bool recording{true};
    bool noting{true};
    bool chatty{};  // also note every handler run and arrival

    // Snapshot state.
    Core core{};
    Vec<double> v{};
    Vec<i64> clock{};    // island -> time its states are valid at
    Vec<double> pace{};  // island -> next step the solver will try
    Vec<i64> reach{};    // island -> how far its next look-ahead goes
    Vec<u32> stamp{};    // island -> version of its pending plan
    Vec<double> peak{};  // state -> largest magnitude so far, island by island
    Vec<u32> blame{};    // island -> last event that changed its course
    Vec<u8> level{};     // guard -> last value of its condition
    Vec<i64> busy{};     // link -> time its transmitter is free
    Vec<u32> draws{};
    Vec<Load> loads{};
    Heap<4> heap{};
    ScanQueue scan{};

    // Output.
    Vec<double> rows{};  // time, then one value per column
    Vec<Note> notes{};
    u64 notes_lost{};
    Text why{};

    // Scratch.
    Vec<u32> peak_at{};  // island -> its first entry in `peak`
    Vec<double> regs{};
    Vec<double> work_x{};
    Vec<double> work_k{};
    Vec<double> hold{};
    Vec<double> undo_v{};
    struct Undo {
        u32 island{};
        i64 clock{};
        double pace{};
    };
    Vec<Undo> undo{};
    Vec<u32> dirty{};
    Vec<u8> island_mark{};
    Vec<u8> guard_mark{};
    double t{};
    double* rates{};
    double* out{};
    u32 task{none};
    u32 item{};
    u64 stream{};
    u32* draw{};
    u32 init_draw{};
    bool observing{};
    i64 horizon{};
    u32 solver{};
    u32 evals{};

    explicit World(const Program& program, const u64 seed, const Limits& bounds = {}, const Oracle& slow = {}) noexcept
        : p(program)
        , limits(bounds)
        , oracle(slow)
    {
        core.seed = seed;
        solver = slow.solver == none ? p.syntax.solver : slow.solver;
        horizon = nanos(p.syntax.step);
        v.resize(p.slots, 0.0);
        clock.resize(p.islands(), 0);
        pace.resize(p.islands(), p.syntax.step);
        reach.resize(p.islands(), horizon);
        stamp.resize(p.islands(), 0U);
        blame.resize(p.islands(), 0U);
        level.resize(p.guard_count, u8{0U});
        busy.resize(p.link_count, 0);
        draws.resize(p.draws, 0U);
        // Three windows: handlers, link settings, rates. A handler that reads a
        // state runs rate code mid-expression, so the windows must not overlap.
        regs.resize(p.regs * 3U + 1U, 0.0);
        work_x.resize(p.widest * 2U + 1U, 0.0);
        work_k.resize(p.widest * 7U + 1U, 0.0);
        peak_at.resize(p.islands() + 1U, 0U);
        for (u32 i = 0U; i < p.islands(); ++i) {
            u32 count = 0U;
            each_state(i, [&](const double, const u32) { ++count; });
            peak_at[i + 1U] = peak_at[i] + count;
        }
        peak.resize(peak_at[p.islands()], 0.0);
        island_mark.resize(p.islands(), u8{0U});
        guard_mark.resize(p.guard_count, u8{0U});
        start();
    }

    // ---- interpreter -----------------------------------------------------

    void fail(const Str text, const u32 where = none) noexcept
    {
        if (core.failed != 0U) {
            return;
        }
        core.failed = 1U;
        why.buf.clear();
        why.put(text);
        if (task != none) {
            why.put(Str{" in "});
            put_task(why, task, item);
        }
        u32 line = 0U;
        if (where != none && where != 0U) {
            line = line_of(where);
        } else if (task != none && p.tasks[task].node != 0U) {
            line = line_of(p.node(p.tasks[task].node).at);
        }
        if (line != 0U) {
            why.put(Str{" (line "}).put(u64{line}).put(')');
        }
        why.put(Str{" at "}).put(seconds(core.now)).put(Str{" s"});
        put_note(Mark::failed, 0U, 0.0);
    }

    [[nodiscard]] u32 line_of(const u32 at) const noexcept
    {
        u32 line = 1U;
        for (u32 i = 0U; i < at && i < p.source.len; ++i) {
            line += p.source[i] == '\n' ? 1U : 0U;
        }
        return line;
    }

    void put_task(Text& text, const u32 at, const u32 element) const noexcept
    {
        constexpr Str names[] = {"every", "at", "when", "on", "fault", "fault", "record"};
        const Task& job = p.tasks[at];
        p.put_scope(text, job.scope, element);
        text.put(names[static_cast<u32>(job.job)]);
    }

    void put_note(const Mark mark, const u32 ref, const double value, const u32 cause = none) noexcept
    {
        if (!noting || observing) {
            return;
        }
        if (notes.len >= limits.notes) {
            ++notes_lost;
            return;
        }
        notes.push(Note{.time = core.now, .value = value, .id = core.id, .cause = cause == none ? running_cause : cause, .unit = task, .item = item, .mark = mark, .ref = ref});
    }

    u32 running_cause{};
    u32 origin{};  // what new events blame: this event, or for the solver's own steps, whatever disturbed it

    [[nodiscard]] double draw_unit() noexcept
    {
        return random::unit(core.seed, random::fold(stream, item), (*draw)++);
    }

    // Brings a state's island to the present before it is read or written.
    void ensure(const u32 slot) noexcept
    {
        const u32 island = p.home[slot];
        if (island != none && clock[island] != core.now) {
            refresh(island);
        }
    }

    void exec(const u32 routine, const u32 at, double* r) noexcept
    {
        const Routine& job = p.routines[routine];
        const Block& block = p.blocks[job.block];
        const u32 base = block.base + at * block.stride;
        const Ins* const code = p.code.ptr + job.start;
        double* const slots = v.ptr;
        core.work += job.count;
        for (u32 pc = 0U;; ++pc) {
            const Ins ins = code[pc];
            switch (ins.op) {
                case Op::end:
                    return;
                case Op::num:
                    r[ins.d] = real(u64{ins.b} | (u64{ins.c} << 32U));
                    break;
                case Op::time:
                    r[ins.d] = t;
                    break;
                case Op::index:
                    r[ins.d] = at;
                    break;
                case Op::lds:
                    ensure(ins.b);
                    [[fallthrough]];
                case Op::ld:
                    r[ins.d] = slots[ins.b];
                    break;
                case Op::ldsr:
                    ensure(base + ins.b);
                    [[fallthrough]];
                case Op::ldr:
                    r[ins.d] = slots[base + ins.b];
                    break;
                case Op::ldx:
                case Op::ldsx: {
                    u32 slot = 0U;
                    if (!locate(ins.c, r[ins.a], ins.b, slot, job.start + pc)) {
                        return;
                    }
                    if (ins.op == Op::ldsx) {
                        ensure(slot);
                    }
                    r[ins.d] = slots[slot];
                    break;
                }
                case Op::st:
                    write(ins.b, r[ins.a], job.start + pc);
                    break;
                case Op::str:
                    write(base + ins.b, r[ins.a], job.start + pc);
                    break;
                case Op::stx: {
                    u32 slot = 0U;
                    if (!locate(ins.c, r[ins.d], ins.b, slot, job.start + pc)) {
                        return;
                    }
                    write(slot, r[ins.a], job.start + pc);
                    break;
                }
                case Op::mov:
                    r[ins.d] = r[ins.a];
                    break;
                case Op::neg:
                    r[ins.d] = -r[ins.a];
                    break;
                case Op::add:
                    r[ins.d] = r[ins.a] + r[ins.b];
                    break;
                case Op::sub:
                    r[ins.d] = r[ins.a] - r[ins.b];
                    break;
                case Op::mul:
                    r[ins.d] = r[ins.a] * r[ins.b];
                    break;
                case Op::div:
                    r[ins.d] = r[ins.a] / r[ins.b];
                    break;
                case Op::jump:
                    pc = ins.b - 1U;
                    break;
                case Op::skip:
                    if (r[ins.a] == 0.0) {
                        pc = ins.b - 1U;
                    }
                    break;
                case Op::uniform:
                    r[ins.d] = r[ins.a] + (r[ins.b] - r[ins.a]) * draw_unit();
                    break;
                case Op::normal:
                    if (r[ins.b] < 0.0) {
                        fail("a standard deviation cannot be negative", p.where[job.start + pc]);
                        return;
                    }
                    r[ins.d] = r[ins.a] + r[ins.b] * math::probit(draw_unit());
                    break;
                case Op::chance:
                    r[ins.d] = draw_unit() < r[ins.a] ? 1.0 : 0.0;
                    break;
                case Op::expo:
                    if (r[ins.a] < 0.0) {
                        fail("the mean of `exponential` cannot be negative", p.where[job.start + pc]);
                        return;
                    }
                    r[ins.d] = -r[ins.a] * math::log(draw_unit());
                    break;
                case Op::rate:
                    rates[ins.b] = r[ins.a];
                    break;
                case Op::out:
                    out[ins.b] = r[ins.a];
                    break;
                case Op::call: {
                    const double want = r[ins.a];
                    if (!(want >= 0.0 && want < p.blocks[ins.c].count)) {
                        fail("array index out of range", p.where[job.start + pc]);
                        return;
                    }
                    double* const window = r + job.regs - p.routines[ins.b].regs;
                    exec(ins.b, static_cast<u32>(want), window);
                    r[ins.d] = window[0];
                    break;
                }
                case Op::sum:
                case Op::mean:
                case Op::least:
                case Op::most: {
                    double* const window = r + job.regs - p.routines[ins.b].regs;
                    const u32 count = p.blocks[ins.c].count;
                    exec(ins.b, 0U, window);
                    double total = window[0];
                    for (u32 k = 1U; k < count; ++k) {
                        exec(ins.b, k, window);
                        const double x = window[0];
                        total = ins.op == Op::least ? (x < total ? x : total) : ins.op == Op::most ? (x > total ? x : total)
                                                                                                   : total + x;
                    }
                    r[ins.d] = ins.op == Op::mean ? total / count : total;
                    break;
                }
                case Op::send:
                    transmit(p.sends[ins.b], at, r);
                    break;
                case Op::note:
                    put_note(Mark::note, ins.b, ins.a == none ? 0.0 : r[ins.a]);
                    break;
                case Op::need:
                    if (r[ins.a] == 0.0) {
                        Text text{};
                        text.put(Str{"requirement not met: "}).put(p.node(ins.b).text);
                        fail(text.view(), p.where[job.start + pc]);
                        return;
                    }
                    break;
                case Op::stop:
                    core.stopped = 1U;
                    return;
                default:
                    r[ins.d] = apply(ins.op, r[ins.a], r[ins.b]);
                    break;
            }
            if (core.failed != 0U) {
                return;
            }
        }
    }

    [[nodiscard]] bool locate(const u32 block, const double index, const u32 off, u32& slot, const u32 pc) noexcept
    {
        const Block& b = p.blocks[block];
        if (!(index >= 0.0 && index < b.count)) {
            fail("array index out of range", p.where[pc]);
            return false;
        }
        slot = b.base + static_cast<u32>(index) * b.stride + off;
        return true;
    }

    // ---- continuous states -----------------------------------------------

    void derive(const u32 island, double* k) noexcept
    {
        ++evals;
        for (u32 m = p.member_at[island]; m < p.member_at[island + 1U]; ++m) {
            const Member& member = p.members[m];
            rates = k;
            exec(p.clusters[member.cluster].routine, member.item, regs.ptr + 2U * p.regs);
            k += p.clusters[member.cluster].count;
        }
    }

    template <typename Fn>
    void each_state(const u32 island, const Fn& fn) noexcept
    {
        u32 at = 0U;
        for (u32 m = p.member_at[island]; m < p.member_at[island + 1U]; ++m) {
            const Member& member = p.members[m];
            const Cluster& cluster = p.clusters[member.cluster];
            const Block& block = p.blocks[cluster.block];
            const u32 base = block.base + member.item * block.stride;
            for (u32 k = 0U; k < cluster.count; ++k) {
                fn(v[base + p.state_off[cluster.first + k]], at++);
            }
        }
    }

    [[nodiscard]] u32 linear(const u32 island) const noexcept
    {
        const u32 first = p.member_at[island];
        if (solver != 0U || p.member_at[island + 1U] - first != 1U) {
            return none;
        }
        return p.clusters[p.members[first].cluster].slope;
    }

    // Moves an island forward by `dt`. A pure function of its states, its
    // inputs, its pace and dt: a trial step and the real one agree bit for bit.
    void advance(const u32 island, const i64 dt) noexcept
    {
        const double t0 = seconds(clock[island]);
        const double span = seconds(dt);
        const double keep = t;
        clock[island] += dt;
        u32 count = 0U;
        each_state(island, [&](const double x, const u32 i) {
            work_x[i] = x;
            count = i + 1U;
        });
        if (count == 0U) {
            return;
        }
        double* const x = work_x.ptr;
        double* const k = work_k.ptr;
        for (u32 i = 0U; i < count; ++i) {
            x[count + i] = most(peak[peak_at[island] + i], math::abs(x[i]));
        }
        if (const u32 slope = linear(island); slope != none) {
            // x' = a x + b with a and b frozen between events has a closed form.
            t = t0;
            derive(island, k);
            double* const window = regs.ptr + 2U * p.regs;
            exec(slope, p.members[p.member_at[island]].item, window);
            const double z = window[0] * span;
            const double grow = z == 0.0 ? 1.0 : math::expm1(z) / z;
            const double next = x[0] + k[0] * span * grow;
            if (math::abs(next) * 16.0 < math::abs(x[0])) {
                // Deep decay: the sum above cancels. Start from b, the rate at 0.
                each_state(island, [&](double& state, const u32) { state = 0.0; });
                derive(island, k);
                each_state(island, [&](double& state, const u32) { state = x[0] * math::exp(z) + k[0] * span * grow; });
            } else {
                each_state(island, [&](double& state, const u32) { state = next; });
            }
        } else if (solver == 2U) {
            const double steps = -math::floor(-span / p.syntax.step);
            const double h = span / steps;
            for (double i = 0.0; i < steps && core.failed == 0U && !spent(); i += 1.0) {
                rk4(island, x, k, count, t0 + i * h, h);
            }
        } else {
            rk45(island, x, k, count, t0, span);
        }
        t = keep;
        each_state(island, [&](const double state, const u32) {
            if (!finite(state)) {
                fail("a state stopped being finite; check its rate or shorten the solver step");
            }
        });
    }

    void rk4(const u32 island, double* x, double* k, const u32 n, const double t0, const double h) noexcept
    {
        constexpr double at[4] = {0.0, 0.5, 0.5, 1.0};
        for (u32 stage = 0U; stage < 4U; ++stage) {
            t = t0 + at[stage] * h;
            if (stage != 0U) {
                const double* const last = k + (stage - 1U) * n;
                each_state(island, [&](double& state, const u32 i) { state = x[i] + at[stage] * h * last[i]; });
            }
            derive(island, k + stage * n);
        }
        each_state(island, [&](double& state, const u32 i) {
            state = x[i] + h / 6.0 * (k[i] + 2.0 * k[n + i] + 2.0 * k[2U * n + i] + k[3U * n + i]);
            x[i] = state;
        });
    }

    // Dormand-Prince 5(4) with proportional step control.
    void rk45(const u32 island, double* x, double* k, const u32 n, const double t0, const double span) noexcept
    {
        static constexpr double at[7] = {0.0, 1.0 / 5.0, 3.0 / 10.0, 4.0 / 5.0, 8.0 / 9.0, 1.0, 1.0};
        static constexpr double a[7][6] = {
            {},
            {1.0 / 5.0},
            {3.0 / 40.0, 9.0 / 40.0},
            {44.0 / 45.0, -56.0 / 15.0, 32.0 / 9.0},
            {19372.0 / 6561.0, -25360.0 / 2187.0, 64448.0 / 6561.0, -212.0 / 729.0},
            {9017.0 / 3168.0, -355.0 / 33.0, 46732.0 / 5247.0, 49.0 / 176.0, -5103.0 / 18656.0},
            {35.0 / 384.0, 0.0, 500.0 / 1113.0, 125.0 / 192.0, -2187.0 / 6784.0, 11.0 / 84.0},
        };
        static constexpr double e[7] = {71.0 / 57600.0, 0.0, -71.0 / 16695.0, 71.0 / 1920.0, -17253.0 / 339200.0, 22.0 / 525.0, -1.0 / 40.0};
        double done = 0.0;
        // A jump in a rate has no smooth step that meets the tolerance. Below this
        // floor the solver steps across it; the error is at most floor * |jump|.
        const double floor = p.syntax.step * 1e-9;
        double h = pace[island];
        t = t0;
        derive(island, k);
        for (u32 tries = 0U; done < span && core.failed == 0U && !spent(); ++tries) {
            const double left = span - done;
            const bool last = h >= left;
            const double step = last ? left : h;
            for (u32 stage = 1U; stage < 7U; ++stage) {
                t = t0 + done + at[stage] * step;
                each_state(island, [&](double& state, const u32 i) {
                    double sum = 0.0;
                    for (u32 j = 0U; j < stage; ++j) {
                        sum += a[stage][j] * k[j * n + i];
                    }
                    state = x[i] + step * sum;
                });
                derive(island, k + stage * n);
            }
            double worst = 0.0;
            each_state(island, [&](const double state, const u32 i) {
                double error = 0.0;
                for (u32 j = 0U; j < 7U; ++j) {
                    error += e[j] * k[j * n + i];
                }
                // Relative to the value and its change. A value passing through or
                // settling at zero is measured against the largest it has been.
                const double scale = p.syntax.tol * (most(math::abs(x[i]), math::abs(state)) + math::abs(step * k[i]) + 1e-6 * x[n + i]) + 1e-15 * x[n + i] + 1e-300;
                const double ratio = math::abs(step * error) / scale;
                worst = ratio <= worst ? worst : ratio;  // keeps a NaN ratio
            });
            if (worst <= 1.0 || (step <= floor && worst < 1e300)) {
                done = last ? span : done + step;
                each_state(island, [&](const double state, const u32 i) { x[i] = state; });
                for (u32 i = 0U; i < n; ++i) {
                    k[i] = k[6U * n + i];  // first same as last
                }
                const double grow = worst < 1e-5 ? 5.0 : least(5.0, 0.9 * math::exp(-0.2 * math::log(worst)));
                const double next = least(step * most(0.2, grow), p.syntax.step);
                // The last step was cut to fit; do not let it shrink the pace.
                h = last ? most(h, next) : next;
            } else {
                h = worst < 1e6 ? step * most(0.1, 0.9 * math::exp(-0.2 * math::log(worst))) : step * 0.1;
                each_state(island, [&](double& state, const u32 i) { state = x[i]; });
                h = worst < 1e300 ? most(h, floor * 0.5) : h;
                if (h < floor * 1e-3) {
                    fail("the solver cannot find a finite step; a rate is undefined or blows up");
                }
            }
            if (tries == 2000000U) {
                fail("a rate changes too fast for this solver step; shorten `step` in the `solver` line");
            }
        }
        pace[island] = least(h, p.syntax.step);
    }

    // Work is counted per routine; long integrations check it as they go.
    [[nodiscard]] bool spent() noexcept
    {
        if (core.work > limits.work) {
            fail("the compute limit was reached");
            return true;
        }
        return false;
    }

    void extend(const u32 island) noexcept
    {
        each_state(island, [&](const double x, const u32 i) {
            double& top = peak[peak_at[island] + i];
            top = most(top, math::abs(x));
        });
    }

    // Brings an island to `core.now`. Whole horizons are committed: any later
    // read would take the same steps. While observing, the rest is undone.
    void refresh(const u32 island) noexcept
    {
        const bool exact = linear(island) != none;
        while (!exact && core.now - clock[island] >= horizon && core.failed == 0U && !spent()) {
            extend(island);
            advance(island, horizon);
            extend(island);
        }
        if (core.failed != 0U) {
            return;
        }
        const i64 rest = core.now - clock[island];
        if (rest == 0) {
            return;
        }
        if (observing) {
            undo.push(Undo{.island = island, .clock = clock[island], .pace = pace[island]});
            each_state(island, [&](const double x, const u32) { undo_v.push(x); });
        }
        if (observing) {
            advance(island, rest);
            return;
        }
        extend(island);
        advance(island, rest);
        extend(island);
        if (guarded(island)) {
            // Look about twice as far as the last quiet spell lasted.
            reach[island] = rest < horizon / 2 ? most<i64>(2 * rest, horizon / 64 + 1) : horizon;
            touch(island);
        }
    }

    void look() noexcept
    {
        observing = true;
        t = seconds(core.now);
    }

    void unlook() noexcept
    {
        observing = false;
        u32 at = undo_v.len;
        for (u32 i = undo.len; i != 0U; --i) {
            const Undo& u = undo[i - 1U];
            u32 count = 0U;
            each_state(u.island, [&](const double, const u32) { ++count; });
            at -= count;
            each_state(u.island, [&](double& x, const u32 k) { x = undo_v[at + k]; });
            clock[u.island] = u.clock;
            pace[u.island] = u.pace;
        }
        undo.clear();
        undo_v.clear();
    }

    // ---- conditions ------------------------------------------------------

    [[nodiscard]] bool guarded(const u32 island) const noexcept
    {
        return p.island_guard_at[island] != p.island_guard_at[island + 1U];
    }

    void touch(const u32 island) noexcept
    {
        if (island_mark[island] == 0U) {
            island_mark[island] = 1U;
            dirty.push(island);
        }
    }

    [[nodiscard]] bool truth(const u32 guard, u32& owner, u32& element) noexcept
    {
        // Guards are numbered task by task; find the owner by bisection.
        u32 low = 0U;
        u32 high = p.tasks.len;
        owner = none;
        while (low < high) {
            const u32 mid = (low + high) / 2U;
            u32 probe = mid;
            while (probe < high && p.tasks[probe].job != Job::when) {
                ++probe;
            }
            if (probe == high || p.tasks[probe].guard > guard) {
                high = mid;
            } else {
                owner = probe;
                low = probe + 1U;
            }
        }
        element = guard - p.tasks[owner].guard;
        double* const window = regs.ptr + 2U * p.regs;
        exec(p.tasks[owner].timer, element, window);
        return window[0] != 0.0;
    }

    void edge(const u32 guard) noexcept
    {
        u32 owner = 0U;
        u32 element = 0U;
        const bool now_true = truth(guard, owner, element);
        if (now_true && level[guard] == 0U) {
            schedule(core.now, core.delta + 1U, owner + 1U, element);
        }
        level[guard] = now_true ? 1U : 0U;
    }

    // Re-evaluates an island's conditions after a disturbance and books one
    // look-ahead for when this instant has settled. Older plans are superseded.
    void replan(const u32 island) noexcept
    {
        ++stamp[island];
        // Reading a state can trigger this too, but a reader changes nothing.
        const u32 was = origin;
        origin = blame[island];
        t = seconds(core.now);
        for (u32 i = p.island_guard_at[island]; i < p.island_guard_at[island + 1U]; ++i) {
            edge(p.island_guards[i]);
        }
        if (core.failed == 0U) {
            push(Event{.time = core.now, .rank = rank(delta_plan, unit_step, island), .cause = origin, .stamp = stamp[island]});
        }
        origin = was;
    }

    // Integrates ahead with inputs frozen. If a condition turns true within
    // reach, books a visit just short of it and remembers the bracket; each
    // visit narrows it down to the solver's own resolution. Most plans are disturbed
    // before they mature, so a plan starts short and doubles while nothing
    // interferes: wasted work stays within a constant factor of useful work.
    void plan(const u32 island) noexcept
    {
        const i64 from = clock[island];
        const double speed = pace[island];
        hold.clear();
        each_state(island, [&](const double x, const u32) { hold.push(x); });
        const auto trips = [&](const i64 dt) {
            const bool keep = noting;
            noting = false;
            advance(island, dt);
            t = seconds(clock[island]);
            bool hit = core.failed != 0U;
            for (u32 i = p.island_guard_at[island]; i < p.island_guard_at[island + 1U] && !hit; ++i) {
                u32 owner = 0U;
                u32 element = 0U;
                hit = level[p.island_guards[i]] == 0U && truth(p.island_guards[i], owner, element);
            }
            noting = keep;
            if (core.failed != 0U && core.work <= limits.work) {
                // Trouble ahead is not trouble yet: an event may come first.
                // The look-ahead stops short of it and the run decides.
                core.failed = 0U;
                why.buf.clear();
                hit = true;
            }
            clock[island] = from;
            pace[island] = speed;
            each_state(island, [&](double& x, const u32 k) { x = hold[k]; });
            return hit;
        };
        i64 high = least<i64>(least(reach[island], horizon), 9000000000000000000LL - core.now);
        reach[island] = high < horizon / 2 ? 2 * high : horizon;
        if (high <= 0) {
            reach[island] = 1;
            return;
        }
        if (trips(high)) {
            // The solver cannot tell instants apart more finely than this.
            const i64 grain = hold.empty() ? 1 : most<i64>(1, static_cast<i64>(static_cast<double>(horizon) * p.syntax.tol));
            i64 low = 0;
            for (u32 cuts = 0U; high - low > grain && (low == 0 || cuts < 4U) && core.failed == 0U; ++cuts) {
                const i64 mid = low + (high - low) / 2;
                (trips(mid) ? high : low) = mid;
            }
            if (high - low > grain) {
                reach[island] = high - low;
                high = low;
            } else {
                reach[island] = horizon;
            }
        }
        t = seconds(core.now);
        if (core.failed == 0U) {
            push(Event{.time = core.now + high, .rank = rank(0U, unit_step, island), .cause = origin, .stamp = stamp[island]});
        }
    }

    void settle() noexcept
    {
        for (u32 i = 0U; i < dirty.len && core.failed == 0U; ++i) {
            const u32 at = dirty[i];
            if ((at & guard_bit) != 0U) {
                guard_mark[at & ~guard_bit] = 0U;
                t = seconds(core.now);
                edge(at & ~guard_bit);
            } else {
                island_mark[at] = 0U;
                replan(at);
            }
        }
        dirty.clear();
    }

    void write(const u32 slot, const double value, const u32 pc = none) noexcept
    {
        if (!finite(value)) {
            fail("a value stopped being finite (division by zero or overflow)", pc == none ? none : p.where[pc]);
            return;
        }
        const u32 island = p.home[slot];
        if (island != none) {
            ensure(slot);
            v[slot] = value;
            pace[island] = p.syntax.step;
            if (guarded(island)) {
                blame[island] = core.id;
                touch(island);
            }
            return;
        }
        if (bits(v[slot]) == bits(value)) {
            return;
        }
        const u32 first = p.watch_at[slot];
        const u32 last = p.watch_at[slot + 1U];
        for (u32 i = first; i < last; ++i) {
            const u32 reader = p.watchers[i];
            if ((reader & guard_bit) == 0U) {
                if (clock[reader] != core.now) {
                    refresh(reader);
                }
                if (guarded(reader)) {
                    blame[reader] = core.id;
                    touch(reader);
                }
            } else if (guard_mark[reader & ~guard_bit] == 0U) {
                guard_mark[reader & ~guard_bit] = 1U;
                dirty.push(reader);
            }
        }
        v[slot] = value;
    }

    // ---- links -----------------------------------------------------------

    [[nodiscard]] bool setting(const LinkPlan& link, const u32 field, const u32 at, const double base, const double low, const double high, double& value, double* r) noexcept
    {
        value = base;
        if (link.routine[field] == none) {
            return true;
        }
        exec(link.routine[field], at, r);
        value = r[0];
        if (!(value >= low && value <= high)) {
            fail("a link setting is out of range");
            return false;
        }
        return core.failed == 0U;
    }

    void transmit(const SendPlan& plan, const u32 at, double* r) noexcept
    {
        const LinkPlan& link = p.links[plan.link];
        u32 who = link.block == 0U ? 0U : at;
        Load load{.count = plan.count, .link = plan.link};
        const auto element = [&](const u32 reg, const u32 block, u32& chosen) {
            if (reg == none) {
                chosen = block == 0U ? 0U : at;
                return true;
            }
            if (!(r[reg] >= 0.0 && r[reg] < p.blocks[block].count)) {
                fail("array index out of range in `send`");
                return false;
            }
            chosen = static_cast<u32>(r[reg]);
            return true;
        };
        if (!element(plan.index, link.block, who)) {
            return;
        }
        load.link_item = who;
        for (u32 i = 0U; i < plan.count; ++i) {
            const Target& target = plan.target[i];
            u32 k = 0U;
            if (!element(target.index, target.block, k)) {
                return;
            }
            load.slot[i] = p.blocks[target.block].base + k * p.blocks[target.block].stride + target.off;
            load.value[i] = r[target.value];
            load.on[i] = target.on;
        }
        const double size = plan.size == none ? 0.0 : r[plan.size];
        double* const window = regs.ptr + p.regs;
        double speed = 0.0;
        double latency = 0.0;
        double jitter = 0.0;
        double loss = 0.0;
        double queue = 0.0;
        double retry = 0.0;
        double timeout = 0.0;
        constexpr double top = 9e9;
        if (!setting(link, link_rate, who, 0.0, 1e-9, 1e18, speed, window) || !setting(link, link_latency, who, 0.0, 0.0, top, latency, window) || !setting(link, link_jitter, who, 0.0, 0.0, top, jitter, window) || !setting(link, link_loss, who, 0.0, 0.0, 1.0, loss, window) || !setting(link, link_queue, who, 1e18, 0.0, 1e18, queue, window) || !setting(link, link_retry, who, 0.0, 0.0, 100.0, retry, window) || !setting(link, link_timeout, who, 2.0 * latency + jitter, 0.0, top, timeout, window)) {
            return;
        }
        if (!(size >= 0.0)) {
            fail("a message size cannot be negative");
            return;
        }
        const u32 stats = p.blocks[link.block].base + who * p.blocks[link.block].stride + link.off;
        const double air = speed > 0.0 ? size / speed : 0.0;
        if (air + latency + jitter + (retry + 1.0) * (air + timeout) > top) {
            fail("a message would take longer than the simulated horizon");
            return;
        }
        i64& free = busy[link.first + who];
        if (seconds(most(free, core.now)) + (retry + 1.0) * (air + timeout) + latency + jitter > top) {
            fail("messages pile up beyond the longest possible run; give the link a `queue` limit");
            return;
        }
        write(stats + stat_sent, v[stats + stat_sent] + 1.0);
        const i64 begin = most(free, core.now);
        // The queue limit is a waiting time, in units of this message's airtime:
        // for messages of one size, the number waiting.
        if (air > 0.0 && seconds(begin - core.now) > queue * air) {
            write(stats + stat_dropped, v[stats + stat_dropped] + 1.0);
            put_note(Mark::dropped, plan.link, v[load.slot[0]]);
            return;
        }
        const i64 on_air = nanos(air);
        i64 depart = begin;
        for (double attempt = 0.0;; attempt += 1.0) {
            depart += on_air;
            write(stats + stat_airtime, v[stats + stat_airtime] + air);
            if (loss <= 0.0 || draw_unit() >= loss) {
                break;
            }
            if (attempt >= retry) {
                free = depart;
                write(stats + stat_lost, v[stats + stat_lost] + 1.0);
                put_note(Mark::lost, plan.link, load.value[0]);
                return;
            }
            depart += nanos(timeout);
        }
        free = depart;
        const i64 arrive = depart + nanos(latency) + (jitter > 0.0 ? nanos(jitter * draw_unit()) : 0);
        if (arrive > 9000000000000000000LL) {
            return;
        }
        u32 slot = core.free;
        if (slot == none) {
            slot = loads.push(load);
        } else {
            core.free = loads[slot].next;
            loads[slot] = load;
        }
        const u32 delta = arrive == core.now ? core.delta + 1U : 0U;
        if (deep(delta)) {
            return;
        }
        push(Event{.time = arrive, .rank = rank(delta, unit_arrive, item), .seq = core.seq++, .load = slot, .cause = origin});
    }

    // ---- events ----------------------------------------------------------

    void push(const Event& event) noexcept
    {
        const u32 size = oracle.scan ? scan.size() : heap.size();
        if (size >= limits.queue) {
            fail("too many pending events");
            return;
        }
        oracle.scan ? scan.push(event) : heap.push(event);
    }

    [[nodiscard]] bool deep(const u32 delta) noexcept
    {
        if (delta >= least(limits.deltas, delta_plan)) {
            fail("handlers keep triggering each other without time passing");
            return true;
        }
        return false;
    }

    void schedule(const i64 time, const u32 delta, const u32 unit, const u32 element) noexcept
    {
        if (!deep(delta)) {
            push(Event{.time = time, .rank = rank(delta, unit, element), .cause = origin});
        }
    }

    void begin(const u32 at, const u32 element) noexcept
    {
        task = at;
        item = element;
        stream = p.tasks[at].stream;
        draw = draws.ptr + p.tasks[at].draw + element;
        t = seconds(core.now);
    }

    [[nodiscard]] double timer(const u32 routine) noexcept
    {
        exec(routine, item, regs.ptr);
        return regs[0];
    }

    // Books a handler `wait` seconds from now; beyond the horizon means never.
    void book(const u32 at, const u32 element, const double wait) noexcept
    {
        if (core.failed != 0U) {
            return;
        }
        if (!(wait >= 0.0)) {
            fail("a handler was scheduled in the past");
            return;
        }
        if (wait <= 9e9 - seconds(core.now)) {
            push(Event{.time = core.now + nanos(wait), .rank = rank(0U, at + 1U, element)});
        }
    }

    void start() noexcept
    {
        for (const auto& init : p.inits) {
            const Symbol& sym = p.symbols[init.symbol];
            const Block& block = p.blocks[sym.block];
            stream = init.stream;
            for (item = 0U; item < block.count && core.failed == 0U; ++item) {
                init_draw = 0U;
                draw = &init_draw;
                exec(init.routine, item, regs.ptr);
                double value = regs[0];
                if (!p.overrides.empty()) {
                    replace(init.symbol, item, value);
                }
                if (!finite(value)) {
                    fail("an initial value is not finite", p.node(sym.node).at);
                }
                if (!(value >= sym.low && value <= sym.high) && core.failed == 0U) {
                    Text text{};
                    text.put('`');
                    p.put_symbol(text, init.symbol, item);
                    text.put(Str{"` is outside its declared range"});
                    fail(text.view(), p.node(sym.node).at);
                }
                v[block.base + item * block.stride + sym.off] = value;
            }
        }
        for (u32 at = 0U; at < p.tasks.len && core.failed == 0U; ++at) {
            const Task& job = p.tasks[at];
            if (job.job == Job::on || job.job == Job::when || job.job == Job::clear) {
                continue;
            }
            if (job.job == Job::record) {
                push(Event{.rank = rank(delta_last, at + 1U, 0U)});
                continue;
            }
            const u32 count = job.cohort && !oracle.split ? 1U : p.blocks[job.block].count;
            for (u32 element = 0U; element < count && core.failed == 0U; ++element) {
                begin(at, element);
                const u32 first = job.job == Job::every ? job.phase : job.timer;
                book(at, element, first == none ? 0.0 : timer(first));
            }
        }
        task = none;
        for (u32 g = 0U; g < p.guard_count; ++g) {
            if (p.guard_home[g] == none) {
                guard_mark[g] = 1U;
                dirty.push(g | guard_bit);
            } else {
                touch(p.guard_home[g]);
            }
        }
        settle();
    }

    void replace(const u32 symbol, const u32 element, double& value) noexcept
    {
        Text name{};
        p.put_symbol(name, symbol, element);
        for (const auto& o : p.overrides) {
            if (Str{p.override_names.buf.ptr + o.name, o.size} == name.view()) {
                value = o.value;
            }
        }
    }

    void fire(const Event& event, const u32 at, const u32 element) noexcept
    {
        const Task& job = p.tasks[at];
        ++core.events;
        begin(at, element);
        running_cause = event.cause;
        if (job.job == Job::raise || job.job == Job::clear) {
            const Block& block = p.blocks[job.block];
            const bool up = job.job == Job::raise;
            put_note(up ? Mark::raise : Mark::clear, job.node, up ? 1.0 : 0.0);
            write(block.base + element * block.stride + job.off, up ? 1.0 : 0.0);
            // A fault's end is booked by its start, so it lasts what it says.
            if (const u32 off = at + 1U; up && off < p.tasks.len && p.tasks[off].job == Job::clear && core.failed == 0U) {
                if (!p.tasks[off].cohort || oracle.split || element == 0U) {
                    begin(off, element);
                    book(off, element, timer(p.tasks[off].phase));
                    begin(at, element);
                }
            }
        } else {
            if (chatty) {
                put_note(Mark::fire, job.node, 0.0);
            }
            exec(job.body, element, regs.ptr);
        }
        if (!dirty.empty()) {
            settle();
        }
    }

    void arrive(const Event& event) noexcept
    {
        const Load load = loads[event.load];
        loads[event.load].next = core.free;
        core.free = event.load;
        ++core.events;
        running_cause = event.cause;
        task = none;
        item = static_cast<u32>(event.rank);
        if (load.link == none) {
            put_note(Mark::poke, load.slot[0], load.value[0]);
        } else {
            const LinkPlan& link = p.links[load.link];
            const Block& block = p.blocks[link.block];
            const u32 stat = block.base + load.link_item * block.stride + link.off + stat_arrived;
            write(stat, v[stat] + 1.0);
            if (chatty) {
                put_note(Mark::arrived, load.link, load.value[0]);
            }
        }
        for (u32 i = 0U; i < load.count && core.failed == 0U; ++i) {
            write(load.slot[i], load.value[i]);
        }
        for (u32 i = 0U; i < load.count && core.failed == 0U; ++i) {
            if (load.on[i] != none) {
                const Block& block = p.blocks[p.tasks[load.on[i]].block];
                begin(load.on[i], (load.slot[i] - block.base) / block.stride);
                exec(p.tasks[load.on[i]].body, item, regs.ptr);
            }
        }
        if (!dirty.empty()) {
            settle();
        }
    }

    void record() noexcept
    {
        look();
        task = none;
        for (const auto& measure : p.measures) {
            exec(measure.routine, 0U, regs.ptr);
            const double x = regs[0];
            double& held = v[p.symbols[measure.symbol].off];
            double& count = v[p.symbols[measure.symbol].off + 1U];
            count += 1.0;
            held = count == 1.0 || measure.kind == 4U ? x : measure.kind == 1U ? most(held, x)
                : measure.kind == 2U                                           ? least(held, x)
                                                                               : held + (x - held) / count;
        }
        if (recording) {
            const u32 at = rows.len;
            rows.resize(at + 1U + p.columns.len, 0.0);
            rows[at] = seconds(core.now);
            out = rows.ptr + at + 1U;
            exec(p.record, 0U, regs.ptr);
        }
        unlook();
    }

    // Writes time and every column as of now, without disturbing the run.
    void sample(Vec<double>& row) noexcept
    {
        row.clear();
        row.resize(1U + p.columns.len, 0.0);
        if (core.failed != 0U) {
            return;
        }
        look();
        task = none;
        row[0] = t;
        out = row.ptr + 1U;
        exec(p.record, 0U, regs.ptr);
        unlook();
    }

    [[nodiscard]] bool idle() const noexcept
    {
        return oracle.scan ? scan.size() == 0U : heap.size() == 0U;
    }

    // Processes every event up to and including `until`.
    Status run(const i64 until, u64 budget = ~u64{0U}) noexcept
    {
        const u32 width = p.columns.len + 1U;
        while (core.failed == 0U && core.stopped == 0U && !idle()) {
            const Event event = oracle.scan ? scan.top() : heap.top();
            if (event.time > until) {
                break;
            }
            if (rows.len / width >= limits.rows) {
                return Status::drain;
            }
            if (budget == 0U) {
                return Status::budget;
            }
            --budget;
            oracle.scan ? scan.pop() : heap.pop();
            core.now = event.time;
            core.begun = 1U;
            core.delta = static_cast<u32>(event.rank >> 52U);
            const u32 unit = static_cast<u32>(event.rank >> 32U) & 0xfffffU;
            const u32 element = static_cast<u32>(event.rank);
            ++core.id;
            origin = unit == unit_step ? event.cause : core.id;
            if (oracle.eager) {
                for (u32 i = 0U; i < p.islands(); ++i) {
                    if (clock[i] != core.now && !guarded(i)) {
                        refresh(i);
                    }
                }
            }
            if (unit == unit_step) {
                if (event.stamp == stamp[element]) {
                    task = none;
                    if (core.delta == delta_plan) {
                        plan(element);
                    } else {
                        const i64 bracket = reach[element];
                        refresh(element);
                        touch(element);
                        reach[element] = bracket;
                        settle();
                    }
                } else {
                    --core.id;
                }
            } else if (unit == unit_arrive || unit == unit_poke) {
                arrive(event);
            } else {
                dispatch(event, unit - 1U, element);
            }
            if (core.events > limits.events || core.work > limits.work) {
                fail(core.events > limits.events ? "the event limit was reached" : "the compute limit was reached");
            }
        }
        if (core.failed != 0U) {
            return Status::failed;
        }
        if (core.stopped != 0U) {
            return Status::stopped;
        }
        core.now = most(core.now, until);
        return Status::ok;
    }

    void dispatch(const Event& event, const u32 at, const u32 element) noexcept
    {
        const Task& job = p.tasks[at];
        if (job.job == Job::record) {
            record();
            if (p.syntax.sample <= 9e9 - seconds(core.now)) {
                push(Event{.time = core.now + nanos(p.syntax.sample), .rank = event.rank});
            }
            return;
        }
        const bool group = job.cohort && !oracle.split;
        const u32 count = group ? p.blocks[job.block].count : 1U;
        for (u32 i = 0U; i < count && core.failed == 0U && core.stopped == 0U; ++i) {
            fire(event, at, group ? i : element);
        }
        if (job.job == Job::every && core.failed == 0U) {
            begin(at, element);
            const double wait = timer(job.timer);
            if (!(wait >= 1e-9)) {
                fail("a period must be at least 1 ns");
                return;
            }
            book(at, element, wait);
        }
    }

    // ---- the outside world -------------------------------------------------

    [[nodiscard]] bool resolve(const Str name, u32& symbol, u32& element) const noexcept
    {
        return p.resolve(name, symbol, element);
    }

    [[nodiscard]] bool stored(const u32 symbol) const noexcept
    {
        const Kind kind = p.symbols[symbol].kind;
        return kind == Kind::param || kind == Kind::var || kind == Kind::state || kind == Kind::fault || kind == Kind::measure;
    }

    [[nodiscard]] u32 slot_of(const u32 symbol, const u32 element) const noexcept
    {
        const Symbol& sym = p.symbols[symbol];
        return p.blocks[sym.block].base + element * p.blocks[sym.block].stride + sym.off;
    }

    // Reads a stored value as of now without disturbing the run.
    [[nodiscard]] double peek(const u32 symbol, const u32 element) noexcept
    {
        look();
        const u32 slot = slot_of(symbol, element);
        ensure(slot);
        const double value = v[slot];
        unlook();
        return value;
    }

    // Changes a stored value from outside at a strictly later instant (or at
    // time zero before the run begins). Being an event, it replays exactly.
    [[nodiscard]] bool poke(const u32 symbol, const u32 element, const double value, const i64 at) noexcept
    {
        const Symbol& sym = p.symbols[symbol];
        const bool open = (sym.kind == Kind::param && !sym.fixed) || sym.kind == Kind::var || sym.kind == Kind::state || sym.kind == Kind::fault;
        const bool fits = value >= sym.low && value <= sym.high && (sym.kind != Kind::fault || value == 0.0 || value == 1.0);
        if (!open || !fits || !finite(value) || at < core.now || (at == core.now && core.begun != 0U) || element >= p.blocks[sym.block].count) {
            return false;
        }
        Load load{};
        load.count = 1U;
        load.slot[0] = slot_of(symbol, element);
        load.value[0] = value;
        u32 slot = core.free;
        if (slot == none) {
            slot = loads.push(load);
        } else {
            core.free = loads[slot].next;
            loads[slot] = load;
        }
        push(Event{.time = at, .rank = rank(0U, unit_poke, 0U), .seq = core.pokes++, .load = slot});
        return core.failed == 0U;
    }

    [[nodiscard]] bool expect(const u32 at) noexcept
    {
        look();
        task = none;
        exec(p.expects[at], 0U, regs.ptr);
        const bool held = regs[0] != 0.0;
        unlook();
        return held;
    }

    // ---- snapshots -------------------------------------------------------

    static constexpr u64 magic = 0x33305041'4e534341ULL;  // "ACSNAP03"

    // In the order sections() visits them: arrays of fixed size, then the rest.
    static constexpr u32 fixed_sections = 10U;
    static constexpr u32 load_section = fixed_sections;
    static constexpr u32 queue_section = fixed_sections + 1U;
    static constexpr u32 section_count = fixed_sections + 2U;

    template <typename Fn>
    void sections(Fn&& fn) noexcept
    {
        fn(v);
        fn(clock);
        fn(pace);
        fn(stamp);
        fn(reach);
        fn(level);
        fn(busy);
        fn(draws);
        fn(blame);
        fn(peak);
        fn(loads);
        fn(oracle.scan ? scan.items : heap.items);
    }

    void save(Vec<u8>& to) noexcept
    {
        to.clear();
        u64 total = 24U + sizeof(Core);
        sections([&](const auto& part) { total += 8U + u64{part.len} * sizeof(*part.ptr) + 7U; });
        if (total > 0xfffffff0ULL) {
            return;
        }
        to.reserve(static_cast<u32>(total));
        const auto put = [&to](const void* from, const size_t bytes) {
            copy(to.ptr + to.len, from, bytes);
            to.len += static_cast<u32>(bytes);
        };
        const u64 head[3] = {magic, p.hash, 0U};
        put(head, sizeof(head));
        put(&core, sizeof(core));
        sections([&](const auto& part) {
            const u64 count = part.len;
            put(&count, 8U);
            put(part.ptr, size_t{part.len} * sizeof(*part.ptr));
            while (to.len % 8U != 0U) {
                to.ptr[to.len++] = 0U;
            }
        });
        const u64 sum = digest(to.ptr + 24U, to.len - 24U);
        copy(to.ptr + 16U, &sum, 8U);
    }

    [[nodiscard]] static u64 digest(const u8* data, const u32 bytes) noexcept
    {
        u64 state = bytes;
        u32 at = 0U;
        for (; at + 8U <= bytes; at += 8U) {
            u64 word = 0U;
            copy(&word, data + at, 8U);
            state = (state ^ word) * 0x9e3779b97f4a7c15ULL;
            state ^= state >> 32U;
        }
        return random::mix(state);
    }

    // Accepts only bytes written by save() for this very program. Indices are
    // range-checked as well: the digest finds accidents, not attackers.
    [[nodiscard]] bool restore(const u8* from, const u32 bytes) noexcept
    {
        u64 head[3]{};
        if (bytes < 24U + sizeof(Core) || bytes % 8U != 0U) {
            return false;
        }
        copy(head, from, 24U);
        if (head[0] != magic || head[1] != p.hash || head[2] != digest(from + 24U, bytes - 24U)) {
            return false;
        }
        Core next{};
        copy(&next, from + 24U, sizeof(Core));
        u32 at = 24U + sizeof(Core);
        bool good = true;
        const u32 fixed[fixed_sections] = {v.len, clock.len, pace.len, stamp.len, reach.len, level.len, busy.len, draws.len, blame.len, peak.len};
        u32 section = 0U;
        const u8* spots[section_count]{};
        u32 counts[section_count]{};
        sections([&](const auto& part) {
            u64 count = 0U;
            if (good && bytes - at >= 8U) {
                copy(&count, from + at, 8U);
                at += 8U;
                const u64 need = (count * sizeof(*part.ptr) + 7U) & ~u64{7U};
                good = count < 0xffffffffU && need <= bytes - at && (section >= fixed_sections || count == fixed[section]);
                if (good) {
                    spots[section] = from + at;
                    counts[section] = static_cast<u32>(count);
                    at += static_cast<u32>(need);
                }
            } else {
                good = false;
            }
            ++section;
        });
        good = good && at == bytes && counts[queue_section] <= limits.queue && next.now >= 0 && (next.free == none || next.free < counts[load_section]);
        for (u32 i = 0U; good && i < counts[load_section]; ++i) {
            Load load{};
            copy(&load, spots[load_section] + size_t{i} * sizeof(Load), sizeof(Load));
            good = load.count <= 4U && (load.next == none || load.next < counts[load_section]) && (load.link == none || (load.link < p.links.len && load.link_item < p.blocks[p.links[load.link].block].count));
            for (u32 k = 0U; good && k < load.count; ++k) {
                good = load.slot[k] < p.slots;
                if (good && load.on[k] != none) {
                    good = load.on[k] < p.tasks.len && p.tasks[load.on[k]].job == Job::on;
                    if (good) {
                        const Block& block = p.blocks[p.tasks[load.on[k]].block];
                        good = load.slot[k] >= block.base && load.slot[k] - block.base < block.count * block.stride;
                    }
                }
            }
        }
        for (u32 i = 0U; good && i < counts[queue_section]; ++i) {
            Event event{};
            copy(&event, spots[queue_section] + size_t{i} * sizeof(Event), sizeof(Event));
            const u32 unit = static_cast<u32>(event.rank >> 32U) & 0xfffffU;
            const u32 element = static_cast<u32>(event.rank);
            good = event.time >= next.now;
            if (unit == unit_step) {
                good = good && element < p.islands();
            } else if (unit == unit_arrive || unit == unit_poke) {
                good = good && event.load < counts[load_section];
            } else {
                good = good && unit <= p.tasks.len && element < p.blocks[p.tasks[unit - 1U].block].count && p.tasks[unit - 1U].job != Job::on;
            }
        }
        for (u32 i = 0U; good && i < counts[1]; ++i) {
            i64 when = 0;
            copy(&when, spots[1] + size_t{i} * 8U, 8U);
            good = when >= 0 && when <= next.now;
        }
        for (u32 i = 0U; good && i < counts[4]; ++i) {
            i64 bracket = 0;
            copy(&bracket, spots[4] + size_t{i} * 8U, 8U);
            good = bracket > 0 && bracket <= horizon;
        }
        const auto within = [&](const u32 which, const double low, const double high) {
            for (u32 i = 0U; good && i < counts[which]; ++i) {
                double x = 0.0;
                copy(&x, spots[which] + size_t{i} * 8U, 8U);
                good = x >= low && x <= high;
            }
        };
        within(0U, -1.7976931348623157e308, 1.7976931348623157e308);
        within(2U, p.syntax.step * 1e-15, p.syntax.step);
        within(9U, 0.0, 1.7976931348623157e308);
        for (u32 i = 0U; good && i < counts[6]; ++i) {
            i64 when = 0;
            copy(&when, spots[6] + size_t{i} * 8U, 8U);
            good = when >= 0 && when <= 9000000000000000000LL;
        }
        if (!good) {
            return false;
        }
        section = 0U;
        sections([&](auto& part) {
            part.resize(counts[section]);
            copy(part.ptr, spots[section], size_t{counts[section]} * sizeof(*part.ptr));
            ++section;
        });
        if (oracle.scan) {
            scan.best = none;
        }
        core = next;
        rows.clear();
        notes.clear();
        why.buf.clear();
        return true;
    }

    // A digest of everything that decides the future. Independent of how the
    // queue happens to be laid out and of payload slot numbers.
    [[nodiscard]] u64 hash() const noexcept
    {
        u64 state = random::fold(p.hash, core.seed);
        state = random::fold(state, static_cast<u64>(core.now));
        state = random::fold(state, core.events);
        state = random::fold(state, core.stopped | (core.failed << 1U));
        for (const double x : v) {
            state = random::fold(state, bits(x));
        }
        for (const i64 x : clock) {
            state = random::fold(state, static_cast<u64>(x));
        }
        for (const double x : pace) {
            state = random::fold(state, bits(x));
        }
        for (const double x : peak) {
            state = random::fold(state, bits(x));
        }
        for (const i64 x : reach) {
            state = random::fold(state, static_cast<u64>(x));
        }
        for (const u8 x : level) {
            state = random::fold(state, x);
        }
        for (const i64 x : busy) {
            state = random::fold(state, static_cast<u64>(x));
        }
        for (const u32 x : draws) {
            state = random::fold(state, x);
        }
        u64 pending = 0U;
        for (const auto& event : oracle.scan ? scan.items : heap.items) {
            const u32 unit = static_cast<u32>(event.rank >> 32U) & 0xfffffU;
            if (unit == unit_step && event.stamp != stamp[static_cast<u32>(event.rank)]) {
                continue;  // superseded plan
            }
            if (oracle.split && unit != unit_arrive && unit != unit_poke && unit != unit_step && p.tasks[unit - 1U].cohort && static_cast<u32>(event.rank) != 0U) {
                continue;  // the cohort form books one entry for the group
            }
            u64 one = random::fold(static_cast<u64>(event.time), event.rank);
            if (unit == unit_arrive || unit == unit_poke) {
                const Load& load = loads[event.load];
                for (u32 i = 0U; i < load.count; ++i) {
                    one = random::fold(random::fold(one, load.slot[i]), bits(load.value[i]));
                }
            }
            pending += one;
        }
        return random::fold(state, pending);
    }

    [[nodiscard]] u64 bytes() const noexcept
    {
        u64 total = sizeof(World);
        const_cast<World*>(this)->sections([&](const auto& part) { total += u64{part.cap} * sizeof(*part.ptr); });
        return total;
    }
};

}  // namespace arc::engine
