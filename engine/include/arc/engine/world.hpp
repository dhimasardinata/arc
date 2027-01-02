#pragma once

// A running scenario: virtual time, events, islands, links, snapshots.
//
// Every mutable value lives in a flat array, so copying a world is a handful of
// memory copies. Continuous states advance only when an event touches them.
// Observation never feeds back: reading a world cannot change its future.
//
// A `Lane` runs events. A `World` is the main lane plus, when the scenario falls
// apart into independent groups, side lanes that run ahead between two events of
// the main one. See lanes.hpp for why that changes no result.

#include "arc/engine/compile.hpp"
#include "arc/engine/lanes.hpp"
#include "arc/engine/queue.hpp"

// Where the interpreter starts within a cache line changes its speed by up to a
// third, and any edit elsewhere moves it. So it is pinned.
#define ARC_ENGINE_HOT __attribute__((aligned(64), noinline))
// Used from both kinds of lanes, which makes compilers stop inlining them.
#define ARC_ENGINE_FLAT __attribute__((always_inline)) inline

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
    u32 lanes{};       // most side lanes; 1 keeps everything in one, 0 chooses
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

inline constexpr u32 part_count = 1U << 4U;  // counts the arrival; the bits below are targets
inline constexpr u32 all_parts = 31U;

// A message about to leave or just arrived, with all its targets.
struct Load {
    double value[4]{};
    u32 slot[4]{};
    u32 on[4]{none, none, none, none};
    u32 count{};
    u32 link{none};
    u32 link_item{};
    u32 part{all_parts};  // which targets this lane serves, and the arrival itself
    u32 id{};             // number of the arrival if it was sent between lanes
};

// How a message waits in memory: most have one target, and a million of them
// should fit into caches. Further targets follow in slips of their own.
struct Slip {
    double value{};
    u32 slot{none};
    u32 on{none};
    u32 route{};  // link and part; only in the first slip, as the two below
    u32 link_item{};
    u32 id{};
    u32 next{none};  // next target, or next free slip

    static constexpr u32 no_link = 0x7ffffffU;
};
static_assert(sizeof(Slip) == 32U);

// Collects a message from its slips.
template <typename Fn>
[[nodiscard]] Load unfold(const u32 first, const Fn& read) noexcept
{
    Load load{};
    for (u32 at = first; at != none && load.count < 4U;) {
        const Slip& slip = read(at);
        if (load.count == 0U) {
            load.link = slip.route >> 5U == Slip::no_link ? none : slip.route >> 5U;
            load.part = slip.route & all_parts;
            load.link_item = slip.link_item;
            load.id = slip.id;
        }
        if (slip.slot == none) {
            break;  // a message without targets
        }
        load.value[load.count] = slip.value;
        load.slot[load.count] = slip.slot;
        load.on[load.count++] = slip.on;
        at = slip.next;
    }
    return load;
}

// A message on its way to another lane.
struct Mail {
    Event event{};
    Load load{};
    u32 to{};
    u32 next{none};  // from the same lane to the same group of lanes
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

template <typename T>
void trade(Vec<T>& a, Vec<T>& b) noexcept
{
    T* const ptr = a.ptr;
    const u32 len = a.len;
    const u32 cap = a.cap;
    a.ptr = b.ptr;
    a.len = b.len;
    a.cap = b.cap;
    b.ptr = ptr;
    b.len = len;
    b.cap = cap;
}

// Runs job(context, i) for every i below count, on as many threads as it likes.
// The engine has no threads of its own; a host may lend it some.
struct Crew {
    void* self{};
    void (*run)(void* self, u32 count, void* context, void (*job)(void*, u32)){};
};

// A borrowed array of fixed length.
template <typename T>
struct View {
    T* ptr{};
    u32 len{};

    void bind(Vec<T>& to) noexcept
    {
        ptr = to.ptr;
        len = to.len;
    }
    [[nodiscard]] T& operator[](const u32 at) const noexcept
    {
#if defined(ARC_ENGINE_CHECKED)
        if (at >= len) {
            panic("index past the end of an engine array");
        }
#endif
        return ptr[at];
    }
    [[nodiscard]] T* begin() const noexcept
    {
        return ptr;
    }
    [[nodiscard]] T* end() const noexcept
    {
        return ptr + len;
    }
};

struct Lane {
    const Program& p;
    Limits limits{};
    Oracle oracle{};
    bool recording{true};
    bool noting{true};
    bool chatty{};  // also note every handler run and arrival

    // Snapshot state.
    Core core{};
    View<double> v{};
    View<i64> clock{};    // island -> time its states are valid at
    View<double> pace{};  // island -> next step the solver will try
    View<i64> reach{};    // island -> how far its next look-ahead goes
    View<u32> stamp{};    // island -> version of its pending plan
    View<double> peak{};  // state -> largest magnitude so far, island by island
    View<u32> blame{};    // island -> last event that changed its course
    View<u8> level{};     // guard -> last value of its condition
    View<i64> busy{};     // link -> time its transmitter is free
    View<u32> draws{};
    Vec<Slip> loads{};
    Heap<4> heap{};
    ScanQueue scan{};

    // Output.
    Vec<double> rows{};  // time, then one value per column
    Vec<Note> notes{};
    u64 notes_lost{};
    Text why{};

    // Scratch.
    View<u32> peak_at{};  // island -> its first entry in `peak`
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
    View<u8> island_mark{};
    View<u8> guard_mark{};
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
    u64 evals{};

    // Lanes.
    const Split* split{};  // none while one lane does everything
    Lane* sides{};         // on the main lane only
    u32 number{};
    u32 gap{1U};  // distance between event numbers, so that lanes never share one
    u64 turn_rank{};
    struct Place {  // what decides the order of a note among those of one instant
        u64 rank{};
        u32 seq{};
        u32 part{};
    };
    Vec<Place> ranks{};  // on side lanes: one for each note
    u32 turn_seq{};
    u32 turn_part{};
    u32 me{};  // number of the running event; core.id is the last one given out
    Vec<Mail> outbox{};
    bool placing{};    // on the main lane: notes need places
    Vec<u32> heads{};  // main lane, then groups of lanes -> last mail to them
    bool poked{};      // someone outside changed a value
    struct Others {    // what all other lanes hold, as of the last meeting
        u64 events{};
        u64 work{};
        u64 queue{};
    } others{};
    u32 queued{};
    bool more{};
    i64 soon{};          // no side lane has anything to do before
    i64* tops{};         // side lane -> time of its next event
    bool stirred{true};  // the order of side lanes in World::first is out of date

    Lane(const Program& program, const Limits& bounds, const Oracle& slow) noexcept
        : p(program)
        , limits(bounds)
        , oracle(slow)
    {
        solver = slow.solver == none ? p.syntax.solver : slow.solver;
        horizon = nanos(p.syntax.step);
    }

    void stock(const u32 widest) noexcept
    {
        // Three windows: handlers, link settings, rates. A handler that reads a
        // state runs rate code mid-expression, so the windows must not overlap.
        regs.resize(p.regs * 3U + 1U, 0.0);
        work_x.resize(widest * 2U + 1U, 0.0);
        work_k.resize(widest * 7U + 1U, 0.0);
    }

    [[nodiscard]] static constexpr i64 never() noexcept
    {
        return 0x7fffffffffffffffLL;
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
        if (number != 0U || placing) {
            ranks.push(Place{.rank = turn_rank, .seq = turn_seq, .part = turn_part});
        }
        notes.push(Note{.time = core.now, .value = value, .id = me, .cause = cause == none ? running_cause : cause, .unit = task, .item = item, .mark = mark, .ref = ref});
    }

    u32 running_cause{};
    u32 origin{};  // what new events blame: this event, or for the solver's own steps, whatever disturbed it

    [[nodiscard]] double draw_unit() noexcept
    {
        return random::unit(core.seed, random::fold(stream, item), (*draw)++);
    }

    // Side lanes may only touch what is theirs. Checked builds make sure.
    void mine([[maybe_unused]] const u32 island) const noexcept
    {
#if defined(ARC_ENGINE_CHECKED)
        if (number != 0U && island != none && split->island_lane[island] != number) {
            panic("a side lane reached into another");
        }
#endif
    }

    // Brings a state's island to the present before it is read or written.
    void ensure(const u32 slot) noexcept
    {
        const u32 island = p.island(slot);
        mine(island);
        if (island != none && clock[island] != core.now) {
            refresh(island);
        }
    }

    ARC_ENGINE_HOT void exec(const u32 routine, const u32 at, double* r) noexcept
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
        if (core.work + others.work > limits.work) {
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
            if (core.failed != 0U && core.work + others.work <= limits.work) {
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
        const u32 island = p.island(slot);
        if (island != none) {
            ensure(slot);
            v[slot] = value;
            pace[island] = p.syntax.step;
            if (guarded(island)) {
                blame[island] = me;
                touch(island);
            }
            return;
        }
        if (bits(v[slot]) == bits(value)) {
            return;
        }
        const u32 first = p.watchers.len == 0U ? 0U : p.watch_at[slot];
        const u32 last = p.watchers.len == 0U ? 0U : p.watch_at[slot + 1U];
        for (u32 i = first; i < last; ++i) {
            const u32 reader = p.watchers[i];
            if ((reader & guard_bit) == 0U) {
                mine(reader);
                if (clock[reader] != core.now) {
                    refresh(reader);
                }
                if (guarded(reader)) {
                    blame[reader] = me;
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
            put_note(Mark::dropped, plan.link, load.value[0]);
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
        if (number != 0U && !split->hops.empty()) {
            address(Event{.time = arrive, .rank = rank(0U, unit_arrive, item), .seq = core.seq++, .cause = origin}, load, plan);
            return;
        }
        const u32 slot = keep(load);
        const u32 delta = arrive == core.now ? core.delta + 1U : 0U;
        if (deep(delta)) {
            return;
        }
        push(Event{.time = arrive, .rank = rank(delta, unit_arrive, item), .seq = ticket(), .load = slot, .cause = origin});
    }

    // Messages of one sender keep their order, whichever lane runs the sender.
    [[nodiscard]] u32 ticket() noexcept
    {
        if (number != 0U || split == nullptr) {
            return core.seq++;
        }
        const u32 block = p.tasks[task].block;
        const u32 lane = p.blocks[block].count == 1U ? split->zero : split->main_only[task] != 0U ? 0U
                                                                                                  : split->atom_lane[split->atom_at[block] + item];
        return lane == 0U ? core.seq++ : sides[lane - 1U].core.seq++;
    }

    [[nodiscard]] u32 keep(const Load& load) noexcept
    {
        u32 next = none;
        for (u32 i = load.count == 0U ? 1U : load.count; i != 0U;) {
            --i;
            Slip slip{.value = load.value[i], .slot = load.count == 0U ? none : load.slot[i], .on = load.on[i], .next = next};
            if (i == 0U) {
                slip.route = ((load.link == none ? Slip::no_link : load.link) << 5U) | load.part;
                slip.link_item = load.link_item;
                slip.id = load.id;
            }
            next = core.free;
            if (next == none) {
                next = loads.push(slip);
            } else {
                core.free = loads[next].next;
                loads[next] = slip;
            }
        }
        return next;
    }

    [[nodiscard]] Load letter(const u32 first) const noexcept
    {
        return unfold(first, [&](const u32 at) -> const Slip& { return loads[at]; });
    }

    void drop(u32 at) noexcept
    {
        for (u32 i = 0U; i < 4U && at != none; ++i) {
            const u32 next = loads[at].next;
            loads[at].next = core.free;
            core.free = at;
            at = next;
        }
    }

    [[nodiscard]] static u32 group_of(const Split& split, const u32 lane) noexcept
    {
        return lane == 0U ? 0U : 1U + ((lane - 1U) >> split.shift);
    }

    // Sends a message to every lane that holds one of its targets. This lane
    // keeps the part that counts the arrival, as the link is its own.
    void address(Event event, Load load, const SendPlan& plan) noexcept
    {
        load.id = core.id += gap;
        u32 lanes[4]{};
        for (u32 i = 0U; i < load.count; ++i) {
            const Block& block = p.blocks[plan.target[i].block];
            lanes[i] = split->atom_lane[split->atom_at[plan.target[i].block] + (load.slot[i] - block.base) / block.stride];
        }
        u32 left = (1U << load.count) - 1U;
        load.part = part_count;
        for (u32 i = 0U; i < load.count; ++i) {
            load.part |= lanes[i] == number ? 1U << i : 0U;
        }
        left &= ~load.part;
        const bool stays = load.part != part_count || split->loose[plan.link] == 0U;
        u32 counts = stays ? 0U : part_count;  // else the first receiver counts it
        // Arrival takes at least a nanosecond, except over a link without delay,
        // and then lanes advance one event at a time.
        if (event.time == core.now) {
            event.rank = rank(core.delta + 1U, unit_arrive, item);
            if (deep(core.delta + 1U)) {
                return;
            }
        }
        if (stays) {
            event.load = keep(load);
            push(event);
        }
        while (left != 0U) {
            u32 to = none;
            load.part = counts;
            counts = 0U;
            for (u32 i = 0U; i < load.count; ++i) {
                if ((left >> i & 1U) != 0U && (to == none || lanes[i] == to)) {
                    to = lanes[i];
                    load.part |= 1U << i;
                }
            }
            left &= ~load.part;
            u32& head = heads[group_of(*split, to)];
            outbox.push(Mail{.event = event, .load = load, .to = to, .next = head});
            head = outbox.len - 1U;
        }
    }

    // ---- events ----------------------------------------------------------

    ARC_ENGINE_FLAT void push(const Event& event) noexcept
    {
        const u32 size = oracle.scan ? scan.size() : heap.size();
        if (size + others.queue + outbox.len >= limits.queue) {
            fail("too many pending events");
            return;
        }
        if (split != nullptr) {
            const u32 to = split->owner(p, static_cast<u32>(event.rank >> 32U) & 0xfffffU, static_cast<u32>(event.rank));
            if (number == 0U && to != 0U) {
                sides[to - 1U].heap.push(event);
                ++sides[to - 1U].queued;
                ++others.queue;
                stirred = true;
                soon = least(soon, event.time);
                tops[to - 1U] = least(tops[to - 1U], event.time);
                return;
            }
#if defined(ARC_ENGINE_CHECKED)
            if (number != 0U && to != number && static_cast<u32>(event.rank >> 32U) % (1U << 20U) != unit_arrive) {
                panic("a side lane booked an event for another");
            }
#endif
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
            // A condition may become true twice within an instant.
            const u32 lane = split == nullptr || number != 0U ? 0U : split->owner(p, unit, element);
            push(Event{.time = time, .rank = rank(delta, unit, element), .seq = lane == 0U ? core.seq++ : sides[lane - 1U].core.seq++, .cause = origin});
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

    // The elements that one queue entry of a cohort serves.
    struct Group {
        const u32* items{};  // none when it is all of them
        u32 count{};
    };
    [[nodiscard]] Group group(const u32 at, const u32 lane) const noexcept
    {
        if (split == nullptr || split->main_only[at] != 0U) {
            return Group{.count = p.blocks[p.tasks[at].block].count};
        }
        const u32 cell = lane * p.blocks.len + p.tasks[at].block;
        return Group{.items = split->group.ptr + split->group_at[cell], .count = split->group_at[cell + 1U] - split->group_at[cell]};
    }

    // Gives elements from `from` to below `to` their initial value.
    void fill(const Init& init, const u32 from, const u32 to) noexcept
    {
        const Symbol& sym = p.symbols[init.symbol];
        const Block& block = p.blocks[sym.block];
        stream = init.stream;
        for (item = from; item < to && core.failed == 0U; ++item) {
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

    // Books the first run of a handler.
    void launch(const u32 at, const u32 element) noexcept
    {
        begin(at, element);
        const u32 first = p.tasks[at].job == Job::every ? p.tasks[at].phase : p.tasks[at].timer;
        book(at, element, first == none ? 0.0 : timer(first));
    }

    // On a side lane: books the first runs of its own elements.
    void launch_all(const u32* const from, const u32* const to) noexcept
    {
        for (u32 at = 0U; at < p.tasks.len && core.failed == 0U; ++at) {
            const Task& job = p.tasks[at];
            if (job.job == Job::on || job.job == Job::when || job.job == Job::clear || job.job == Job::record || split->main_only[at] != 0U) {
                continue;
            }
            if (job.cohort && !oracle.split) {
                if (const Group g = group(at, number); g.count != 0U) {
                    launch(at, g.items[0]);
                }
                continue;
            }
            // Elements are listed in order, those of one block in a row.
            const u32 low = split->atom_at[job.block];
            const u32* one = from;
            for (const u32* end = to; one != end;) {
                const u32* const mid = one + (end - one) / 2;
                if (*mid < low) {
                    one = mid + 1;
                } else {
                    end = mid;
                }
            }
            for (; one != to && *one < low + p.blocks[job.block].count && core.failed == 0U; ++one) {
                launch(at, *one - low);
            }
        }
    }

    void start(const bool sides_done = false) noexcept
    {
        for (u32 at = 0U; at < p.tasks.len && core.failed == 0U; ++at) {
            const Task& job = p.tasks[at];
            if (job.job == Job::on || job.job == Job::when || job.job == Job::clear) {
                continue;
            }
            if (job.job == Job::record) {
                push(Event{.rank = rank(delta_last, at + 1U, 0U)});
                continue;
            }
            if (sides_done && split->main_only[at] == 0U) {
                continue;
            }
            const bool grouped = job.cohort && !oracle.split;
            const bool apart = grouped && split != nullptr && split->main_only[at] == 0U;  // one entry a lane
            const u32 count = apart ? split->lanes : grouped ? 1U
                                                             : p.blocks[job.block].count;
            for (u32 i = 0U; i < count && core.failed == 0U; ++i) {
                u32 element = i;
                if (apart) {
                    const Group g = group(at, i);
                    if (g.count == 0U) {
                        continue;
                    }
                    element = g.items[0];
                }
                launch(at, element);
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

    ARC_ENGINE_FLAT void fire(const Event& event, const u32 at, const u32 element) noexcept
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
                if (!p.tasks[off].cohort || oracle.split || element == static_cast<u32>(event.rank)) {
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
        const Load load = letter(event.load);
        drop(event.load);
        core.events += load.part >> 4U;
        running_cause = event.cause;
        if (load.id != 0U) {
            origin = me = load.id;  // all parts are one event
        }
        task = none;
        item = static_cast<u32>(event.rank);
        if (load.link == none) {
            put_note(Mark::poke, load.slot[0], load.value[0]);
            poked = true;
        } else if ((load.part & part_count) != 0U) {
            const LinkPlan& link = p.links[load.link];
            const Block& block = p.blocks[link.block];
            const u32 stat = block.base + load.link_item * block.stride + link.off + stat_arrived;
            if (number != 0U && split->loose[load.link] != 0U) {
                // Another lane may be counting for the same link.
                u64* const at = reinterpret_cast<u64*>(&v[stat]);
                u64 held = __atomic_load_n(at, __ATOMIC_RELAXED);
                while (!__atomic_compare_exchange_n(at, &held, bits(real(held) + 1.0), true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                }
            } else {
                write(stat, v[stat] + 1.0);
            }
            if (chatty) {
                put_note(Mark::arrived, load.link, load.value[0]);
            }
        }
        for (u32 i = 0U; i < load.count && core.failed == 0U; ++i) {
            if ((load.part >> i & 1U) != 0U) {
                write(load.slot[i], load.value[i]);
            }
        }
        for (u32 i = 0U; i < load.count && core.failed == 0U; ++i) {
            if (load.on[i] != none && (load.part >> i & 1U) != 0U) {
                turn_part = i + 1U;
                const Block& block = p.blocks[p.tasks[load.on[i]].block];
                begin(load.on[i], (load.slot[i] - block.base) / block.stride);
                exec(p.tasks[load.on[i]].body, item, regs.ptr);
            }
        }
        if (!dirty.empty()) {
            settle();
        }
    }

    // Defined with World: lends the side lanes to a large observation.
    inline void foresee() noexcept;
    inline void forget() noexcept;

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
        forget();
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

    // Runs one event that has left the queue.
    ARC_ENGINE_FLAT void turn(const Event& event) noexcept
    {
        core.now = event.time;
        core.begun = 1U;
        core.delta = static_cast<u32>(event.rank >> 52U);
        turn_rank = event.rank;
        turn_seq = event.seq;
        turn_part = 0U;
        const u32 unit = static_cast<u32>(event.rank >> 32U) & 0xfffffU;
        const u32 element = static_cast<u32>(event.rank);
        me = core.id += gap;
        origin = unit == unit_step ? event.cause : me;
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
                core.id -= gap;
            }
        } else if (unit == unit_arrive || unit == unit_poke) {
            arrive(event);
        } else {
            dispatch(event, unit - 1U, element);
        }
        if (core.events + others.events > limits.events || core.work + others.work > limits.work) {
            fail(core.events + others.events > limits.events ? "the event limit was reached" : "the compute limit was reached");
        }
    }

    [[nodiscard]] Event place() const noexcept
    {
        return Event{.time = core.now, .rank = turn_rank, .seq = turn_seq, .stamp = turn_part};
    }

    void sent() noexcept
    {
        for (const Mail& mail : outbox) {
            heads[group_of(*split, mail.to)] = none;
        }
        outbox.clear();
    }

    // On a side lane: runs everything before `bound`, or a slice of it.
    void drive(const Event& bound, const bool probe) noexcept
    {
        const u64 most_events = probe ? 1U << 6U : 1U << 14U;
        const u64 most_work = probe ? 1U << 14U : 1U << 22U;
        more = false;
        while (core.failed == 0U && heap.size() != 0U && before(heap.top(), bound)) {
            if (core.events >= most_events || core.work >= most_work) {
                more = true;
                return;
            }
            const Event event = heap.top();
            heap.pop();
            turn(event);
        }
    }

    // On a side lane: reads ahead what the main lane is about to read.
    void gaze(const i64 now, const u32 kind) noexcept
    {
        core.now = now;
        task = none;
        look();
        for (u32 i = split->gaze_at[kind][number]; i < split->gaze_at[kind][number + 1U] && core.failed == 0U; ++i) {
            const u32 island = split->gaze[kind][i];
            if (clock[island] != now) {
                refresh(island);
            }
        }
    }

    ARC_ENGINE_FLAT void dispatch(const Event& event, const u32 at, const u32 element) noexcept
    {
        const Task& job = p.tasks[at];
        if (job.job == Job::record) {
            foresee();
            record();
            if (p.syntax.sample <= 9e9 - seconds(core.now)) {
                push(Event{.time = core.now + nanos(p.syntax.sample), .rank = event.rank});
            }
            return;
        }
        if (job.cohort && !oracle.split) {
            const Group g = group(at, number);
            const u64 rest = turn_rank & ~u64{0xffffffffU};
            for (u32 i = 0U; i < g.count && core.failed == 0U && core.stopped == 0U; ++i) {
                const u32 one = g.items == nullptr ? i : g.items[i];
                turn_rank = rest | one;
                if (i != 0U) {
                    origin = me = core.id += gap;  // each element is a cause of its own
                }
                fire(event, at, one);
            }
        } else {
            fire(event, at, element);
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
};

// Notes of one instant: `stamp` tells the parts of one event apart.
[[nodiscard]] constexpr bool finer(const Event& a, const Event& b) noexcept
{
    return before(a, b) || (!before(b, a) && a.stamp < b.stamp);
}

struct World : Lane {
    // Storage behind the lanes' views.
    Vec<double> all_v{};
    Vec<i64> all_clock{};
    Vec<double> all_pace{};
    Vec<i64> all_reach{};
    Vec<u32> all_stamp{};
    Vec<double> all_peak{};
    Vec<u32> all_blame{};
    Vec<u8> all_level{};
    Vec<i64> all_busy{};
    Vec<u32> all_draws{};
    Vec<u32> all_peak_at{};
    Vec<u8> all_island_mark{};
    Vec<u8> all_guard_mark{};

    Crew crew{};  // none: side lanes take turns on the calling thread
    Split parts{};
    u32 side_count{};
    Vec<i64> next{};  // behind `tops`
    Vec<u32> active{};
    Vec<u32> noted{};
    Vec<u32> first{};  // tournament over the side lanes: who has the earliest event
    u32 leaves{1U};
    i64 hop{1000};
    Event bound{};

    // Below this many instructions a slice is not worth waking threads for.
    static constexpr double worth = 4096.0;
    // Timer events per look-ahead from which lanes beat one queue; measured.
    static constexpr double window_least = 128.0;
    Heap<4, finer> order{};
    i64 ahead{never()};  // how far lanes may run without hearing of each other
    Vec<u32> post{};     // lanes with mail to send
    u32 few{};           // events to merge one by one before trying a window again
    bool hailed{};       // the main lane got mail
    Vec<Note> aside{};   // what the main lane noted while others were ahead
    bool torn{};         // it still has its part of the last event to do
    double rate{-1.0};   // side lanes' instructions per nanosecond, none yet if negative
    i64 reached{};       // end of the last window
    bool probe{};

    explicit World(const Program& program, const u64 seed, const Limits& bounds = {}, const Oracle& slow = {}, const Crew& lent = {}) noexcept
        : Lane(program, bounds, slow)
    {
        crew = lent;
        core.seed = seed;
        all_v.resize(p.slots, 0.0);
        all_clock.resize(p.islands(), 0);
        all_pace.resize(p.islands(), p.syntax.step);
        all_reach.resize(p.islands(), horizon);
        all_stamp.resize(p.islands(), 0U);
        all_blame.resize(p.islands(), 0U);
        all_level.resize(p.guard_count, u8{0U});
        all_busy.resize(p.link_count, 0);
        all_draws.resize(p.draws, 0U);
        all_island_mark.resize(p.islands(), u8{0U});
        all_guard_mark.resize(p.guard_count, u8{0U});
        all_peak_at.resize(p.islands() + 1U, 0U);
        for (u32 i = 0U; i < p.islands(); ++i) {
            u32 count = 0U;
            for (u32 m = p.member_at[i]; m < p.member_at[i + 1U]; ++m) {
                count += p.clusters[p.members[m].cluster].count;
            }
            all_peak_at[i + 1U] = all_peak_at[i] + count;
        }
        all_peak.resize(all_peak_at[p.islands()], 0.0);
        bind(*this);
        stock(p.widest);
        soon = never();
        bool apart = !oracle.scan && !oracle.eager && oracle.lanes != 1U && Splitter{.p = p, .out = parts}.run(oracle.lanes);
        fill_all();
        const double busy_enough = apart && oracle.lanes == 0U ? yield() : 1e300;
        const bool plain = parts.clash || busy_enough < window_least;
        if (plain || (parts.lanes > lane_usual + 1U && busy_enough < parts.lanes)) {
            parts.~Split();
            ::new (&parts, Here{}) Split{};
            apart = Splitter{.p = p, .out = parts, .plain = plain, .cap = lane_usual}.run(oracle.lanes);
        }
        if (apart) {
            side_count = parts.lanes - 1U;
            split = &parts;
            gap = parts.lanes;
            next.resize(side_count, never());
            while (leaves < side_count) {
                leaves *= 2U;
            }
            first.resize(leaves * 2U, none);
            tops = next.ptr;
            sides = static_cast<Lane*>(take(size_t{side_count} * sizeof(Lane)));
            for (u32 i = 0U; i < side_count; ++i) {
                Lane& side = *::new (&sides[i], Here{}) Lane{p, limits, oracle};
                bind(side);
                side.stock(parts.widest[i + 1U]);
                side.split = &parts;
                if (!parts.hops.empty()) {
                    side.heads.resize(group_of(parts, side_count) + 1U, none);
                }
                side.number = i + 1U;
                side.gap = gap;
                side.core.id = i + 1U;
                side.core.seed = seed;
            }
        }
        start(side_count != 0U && start_sides());
        ahead = shortest();
    }

    World(const World&) = delete;
    World& operator=(const World&) = delete;

    ~World()
    {
        for (u32 i = 0U; i < side_count; ++i) {
            sides[i].~Lane();
        }
        give(sides);
    }

    void bind(Lane& lane) noexcept
    {
        lane.v.bind(all_v);
        lane.clock.bind(all_clock);
        lane.pace.bind(all_pace);
        lane.reach.bind(all_reach);
        lane.stamp.bind(all_stamp);
        lane.peak.bind(all_peak);
        lane.blame.bind(all_blame);
        lane.level.bind(all_level);
        lane.busy.bind(all_busy);
        lane.draws.bind(all_draws);
        lane.peak_at.bind(all_peak_at);
        lane.island_mark.bind(all_island_mark);
        lane.guard_mark.bind(all_guard_mark);
    }

    // ---- running -----------------------------------------------------------

    // Processes every event up to and including `until`.
    Status run(const i64 until, u64 budget = ~u64{0U}) noexcept
    {
        const u32 width = p.columns.len + 1U;
        while (core.failed == 0U && core.stopped == 0U) {
            const bool due = !idle() && (oracle.scan ? scan.top() : heap.top()).time <= until;
            if (!due && soon > until) {
                break;
            }
            if (rows.len / width >= limits.rows) {
                return Status::drain;
            }
            if (budget == 0U && !torn) {
                return Status::budget;
            }
            Event event = due ? (oracle.scan ? scan.top() : heap.top()) : Event{.time = until, .rank = ~u64{0U}, .seq = ~0U};
            if (due && event.time < soon) {  // nothing to compare with, or no lanes at all
                budget -= budget == ~u64{0U} || budget == 0U ? 0U : 1U;
                torn = false;
                oracle.scan ? scan.pop() : heap.pop();
                turn(event);
                continue;
            }
            if (poked) {
                poked = false;
                ahead = shortest();
            }
            if (budget == ~u64{0U} && few == 0U && ahead > 0) {
                if (stretch(until)) {
                    continue;
                }
                few = 1U;
            }
            few -= few != 0U ? 1U : 0U;
            const bool mail = due && foreign(event);
            event.seq += mail ? 1U : 0U;  // let the lanes finish their part of it first
            if (soon <= event.time && earlier(event)) {
                // Few events before the next meeting: looking at every lane would
                // cost more than merging them one by one.
                if (budget != ~u64{0U}) {
                    static_cast<void>(single(event));
                    budget -= budget != 0U ? 1U : 0U;
                } else {
                    hailed = false;
                    while (single(event) && !hailed && core.failed == 0U && (few != 0U || ahead <= 0)) {
                        few -= few != 0U ? 1U : 0U;
                    }
                }
                continue;
            }
            budget -= budget == ~u64{0U} || budget == 0U ? 0U : 1U;
            torn = false;
            event.seq -= mail ? 1U : 0U;
            oracle.scan ? scan.pop() : heap.pop();
            turn(event);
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

    // Like run(), for hosts that need control back now and then. Stops after
    // about `budget` events, always between two instants. Lanes keep their speed
    // here, which an exact count would cost them.
    Status stroll(const i64 until, const u64 budget) noexcept
    {
        if (side_count == 0U) {
            return run(until, budget);
        }
        const u64 from = core.events;
        for (;;) {
            const u64 held = core.events;
            const i64 to = until - core.now > hop ? core.now + hop : until;
            const Status status = run(to);
            const u64 used = core.events - held;
            if (used < budget / 4U && hop < nanos(1e6)) {
                hop *= 2;
            } else if (used > budget && hop > 1) {
                hop /= 2;
            }
            if (status != Status::ok || to >= until) {
                return status;
            }
            if (core.events - from >= budget) {
                return Status::budget;
            }
        }
    }

    void spread(const u32 count, void (*job)(void*, u32), const bool wide) noexcept
    {
        if (wide && count > 1U && crew.run != nullptr) {
            crew.run(crew.self, count, this, job);
            return;
        }
        for (u32 i = 0U; i < count; ++i) {
            job(this, i);
        }
    }

    // The same for anything that can be called with a number.
    template <typename Fn>
    void each(const u32 count, const bool wide, const Fn& fn) noexcept
    {
        if (wide && count > 1U && crew.run != nullptr) {
            crew.run(crew.self, count, const_cast<Fn*>(&fn), [](void* self, const u32 i) { (*static_cast<const Fn*>(self))(i); });
            return;
        }
        for (u32 i = 0U; i < count; ++i) {
            fn(i);
        }
    }

    // ---- starting ----------------------------------------------------------

    // Whether elements can get this value in any order.
    [[nodiscard]] bool free_order(const Init& init) const noexcept
    {
        const Symbol& sym = p.symbols[init.symbol];
        const Block& block = p.blocks[sym.block];
        const Routine& r = p.routines[init.routine];
        for (u32 i = 0U; i < r.count; ++i) {
            const Ins& ins = p.code[r.start + i];
            const bool other = (ins.op == Op::ldx || ins.op == Op::ldsx) && ins.c == sym.block && ins.b == sym.off;
            const bool fixed = (ins.op == Op::ld || ins.op == Op::lds) && ins.b >= block.base && ins.b - block.base < block.count * block.stride && (ins.b - block.base) % block.stride == sym.off;
            if (other || fixed || (ins.op >= Op::call && ins.op <= Op::most)) {
                return false;
            }
        }
        return true;
    }

    void fill_all() noexcept
    {
        constexpr u32 pieces = 64U;
        Lane* helpers = nullptr;
        for (const auto& init : p.inits) {
            const Symbol& sym = p.symbols[init.symbol];
            const Block& block = p.blocks[sym.block];
            const Routine& r = p.routines[init.routine];
            double* const column = v.ptr + block.base + sym.off;
            if (core.failed != 0U) {
                break;
            }
            if (p.overrides.empty() && r.count == 2U && p.code[r.start].op == Op::num && p.code[r.start].d == 0U) {
                fill(init, 0U, 1U);
                for (u32 i = 1U; i < block.count && core.failed == 0U; ++i) {
                    column[size_t{i} * block.stride] = column[0];
                }
                continue;
            }
            if (block.count < 1U << 14U || crew.run == nullptr || !free_order(init)) {
                fill(init, 0U, block.count);
                continue;
            }
            if (helpers == nullptr) {
                helpers = static_cast<Lane*>(take(pieces * sizeof(Lane)));
                for (u32 i = 0U; i < pieces; ++i) {
                    Lane& helper = *::new (&helpers[i], Here{}) Lane{p, limits, oracle};
                    bind(helper);
                    helper.stock(p.widest);
                    helper.core.seed = core.seed;
                }
            }
            each(pieces, true, [&](const u32 i) { helpers[i].fill(init, static_cast<u32>(u64{block.count} * i / pieces), static_cast<u32>(u64{block.count} * (i + 1U) / pieces)); });
            bool good = true;
            u64 work = core.work;
            for (u32 i = 0U; i < pieces; ++i) {
                good = good && helpers[i].core.failed == 0U;
                work += helpers[i].core.work;
                helpers[i].core.work = 0U;
            }
            good = good && work <= limits.work;
            if (good) {
                core.work = work;
            } else {
                // Once more in order, to stop where one thread would.
                for (u32 i = 0U; i < block.count; ++i) {
                    column[size_t{i} * block.stride] = 0.0;
                }
                fill(init, 0U, block.count);
            }
        }
        for (u32 i = 0U; helpers != nullptr && i < pieces; ++i) {
            helpers[i].~Lane();
        }
        give(helpers);
    }

    // Lets every side lane book the first events of its elements. If anything
    // goes wrong, all is undone for the main lane to do in order.
    [[nodiscard]] bool start_sides() noexcept
    {
        if (core.failed != 0U) {
            return false;
        }
        Vec<u32> at{};
        at.resize(parts.lanes + 1U, 0U);
        for (const u32 lane : parts.atom_lane) {
            ++at[lane + 1U];
        }
        for (u32 i = 0U; i < parts.lanes; ++i) {
            at[i + 1U] += at[i];
        }
        Vec<u32> next_at{};
        next_at.assign(at);
        Vec<u32> atoms{};
        atoms.resize(parts.atom_lane.len);
        for (u32 i = 0U; i < parts.atom_lane.len; ++i) {
            atoms[next_at[parts.atom_lane[i]]++] = i;
        }
        each(side_count, atoms.len > 1U << 14U, [&](const u32 i) { sides[i].launch_all(atoms.ptr + at[i + 1U], atoms.ptr + at[i + 2U]); });
        // Some elements may belong to the main lane.
        const Core held = core;
        launch_all(atoms.ptr, atoms.ptr + at[1]);
        bool good = core.failed == 0U;
        u64 total = heap.size();
        u64 work = core.work;
        for (u32 i = 0U; i < side_count; ++i) {
            work += sides[i].core.work;
            good = good && sides[i].core.failed == 0U;
            total += sides[i].heap.size();
        }
        good = good && total <= limits.queue && work <= limits.work;
        for (u32 i = 0U; i < side_count; ++i) {
            Lane& side = sides[i];
            if (good) {
                core.work += side.core.work;
                evals += side.evals;
                side.queued = side.heap.size();
                tops[i] = side.queued == 0U ? never() : side.heap.top().time;
            } else {
                side.heap.clear();
                side.notes.clear();
                side.ranks.clear();
                side.why.buf.clear();
                side.core = Core{.seed = core.seed, .id = i + 1U};
            }
            side.core.work = side.evals = 0U;
        }
        if (good) {
            others.queue = total - heap.size();
            refresh_soon();
        } else {
            core = held;
            heap.clear();
            notes.clear();
            why.buf.clear();
            for (u32& count : all_draws) {
                count = 0U;
            }
        }
        return good;
    }

    // Tells a side lane what the others hold, for limits on the whole world.
    void brief(Lane& side) noexcept
    {
        side.noting = noting;
        side.chatty = chatty;
        side.others = Others{.events = core.events, .work = core.work, .queue = u64{heap.size()} + others.queue - side.queued};
    }

    void collect(Lane& side) noexcept
    {
        core.begun = 1U;
        core.events += side.core.events;
        core.work += side.core.work;
        evals += side.evals;
        side.core.events = side.core.work = side.evals = 0U;
        others.queue += side.heap.size();
        others.queue -= side.queued;
        side.queued = side.heap.size();
        tops[side.number - 1U] = side.heap.size() == 0U ? never() : side.heap.top().time;
    }

    // The least time a message between lanes takes, whatever happens.
    [[nodiscard]] i64 shortest() noexcept
    {
        i64 least_time = never();
        for (const Hop& hop : parts.hops) {
            const LinkPlan& link = p.links[hop.link];
            const u64 work = core.work;
            bool seen = false;
            for (u32 item = 0U; parts.lanes > 1U && item < p.blocks[link.block].count; ++item) {
                if (parts.atom_lane[parts.atom_at[link.block] + item] == 0U) {
                    continue;
                }
                if (hop.even && seen) {
                    break;
                }
                seen = true;
                const auto read = [&](const u32 field, const bool known) {
                    if (!known) {
                        return 0.0;
                    }
                    exec(link.routine[field], item, regs.ptr);
                    return regs[0] > 0.0 && regs[0] < 9e9 ? regs[0] : 0.0;
                };
                const double speed = read(link_rate, hop.speed && hop.size > 0.0);
                const double air = speed > 0.0 ? hop.size / speed : 0.0;
                least_time = least(least_time, nanos(read(link_latency, hop.delay)) + nanos(air < 9e9 ? air : 0.0));
            }
            core.work = work;
        }
        return least_time;
    }

    // Lanes that write to each other meet once per delay. That pays only if enough
    // happens in between; what the periods of the elements say is close enough.
    // Random periods count with a fixed seed, so that the answer belongs to the
    // program and a snapshot fits every world of it.
    [[nodiscard]] double yield() noexcept
    {
        const i64 delay = shortest();
        if (delay == never()) {
            return 1e300;
        }
        const u64 seed = core.seed;
        const u64 work = core.work;
        core.seed = 1U;
        double rate_sum = 0.0;
        for (u32 at = 0U; at < p.tasks.len && core.failed == 0U; ++at) {
            const Task& job = p.tasks[at];
            if (job.job != Job::every || parts.main_only[at] != 0U) {
                continue;
            }
            const u32 count = p.blocks[job.block].count;
            constexpr u32 samples = 16U;
            for (u32 i = 0U; i < samples; ++i) {
                const u32 element = static_cast<u32>(u64{count} * i / samples);
                begin(at, element);
                const u32 drawn = *draw;
                const double period = timer(job.timer);
                *draw = drawn;
                rate_sum += period >= 1e-9 ? count / (samples * period) : 0.0;
            }
        }
        task = none;
        core.seed = seed;
        core.work = work;
        const bool physics = p.islands() * 2U >= parts.atom_lane.len;
        return rate_sum == 0.0 ? 1e300 : rate_sum * seconds(delay) * (physics ? 8.0 : 1.0);
    }

    // Whether any side lane has something to do before this event.
    [[nodiscard]] bool earlier(const Event& event) noexcept
    {
        for (u32 i = 0U; soon == event.time && i < side_count; ++i) {
            if (next[i] == soon && before(sides[i].heap.top(), event)) {
                return true;
            }
        }
        return soon < event.time;
    }

    // Whether side lanes have to wait for this event of the main lane.
    [[nodiscard]] bool loud(const Event& event) const noexcept
    {
        const u32 unit = static_cast<u32>(event.rank >> 32U) & 0xfffffU;
        if (unit == unit_step) {
            return parts.calm_island[static_cast<u32>(event.rank)] == 0U;
        }
        if (unit != unit_arrive) {
            return unit == unit_poke || parts.calm_task[unit - 1U] == 0U;
        }
        const Load load = letter(event.load);
        if ((load.part & part_count) != 0U && parts.loose[load.link] == 0U) {
            return true;
        }
        for (u32 i = 0U; i < load.count; ++i) {
            if (load.slot[i] >= parts.calm_slot.len || parts.calm_slot[load.slot[i]] == 0U || (load.on[i] != none && parts.calm_task[load.on[i]] == 0U)) {
                return true;
            }
        }
        return false;
    }

    // Runs side lanes up to the next event of the main lane that concerns them,
    // then what the main lane has before that.
    bool stretch(const i64 until) noexcept
    {
        Event limit{.time = until, .rank = ~u64{0U}, .seq = ~0U};
        if (ahead != never() && soon != never() && limit.time - soon >= ahead) {
            limit = Event{.time = soon + ahead};
        }
        if (parts.calm) {
            limit = heap.first(limit, [&](const Event& event) { return loud(event); });
        } else if (heap.size() != 0U && before(heap.top(), limit)) {
            limit = heap.top();
        }
        const bool mine = heap.size() != 0U && before(heap.top(), limit);
        if (!mine && !earlier(limit)) {
            return false;
        }
        const u64 held = core.events;
        window(limit, mine);
        // After a thin window, merge single events for a while, unless there are
        // so few lanes that looking at all of them costs nothing.
        few = core.events - held < side_count / 16U && side_count >= 32U ? side_count * 2U : 0U;
        return true;
    }

    // Whether the main lane's part of a message is not all of it.
    [[nodiscard]] bool foreign(const Event& event) const noexcept
    {
        return (static_cast<u32>(event.rank >> 32U) & 0xfffffU) == unit_arrive && (loads[event.load].route & all_parts) != all_parts;
    }

    static void hand(Lane& to, const Mail& mail) noexcept
    {
        Event event = mail.event;
        event.load = to.keep(mail.load);
        to.heap.push(event);
    }

    // Brings every message to the lane that it is for. The queues put them in
    // order, so it does not matter who comes first.
    void deliver() noexcept
    {
        post.clear();
        u64 total = 0U;
        for (u32 i = 0U; i < side_count; ++i) {
            if (const u32 count = sides[i].outbox.len; count != 0U) {
                post.push(i);
                total += count;
            }
        }
        if (total == 0U) {
            return;
        }
        const bool wide = crew.run != nullptr && total > 2048U;
        for (const u32 i : post) {
            Lane& from = sides[i];
            for (u32 at = wide ? from.heads[0] : 0U; at < from.outbox.len; at = wide ? from.outbox[at].next : at + 1U) {
                const Mail& mail = from.outbox[at];
#if defined(ARC_ENGINE_CHECKED)
                if (before(mail.event, bound)) {
                    panic("a message arrived in the past");
                }
#endif
                hand(mail.to == 0U ? *this : sides[mail.to - 1U], mail);
            }
        }
        if (wide) {
            const auto job = [](void* self, const u32 i) {
                World& w = *static_cast<World*>(self);
                for (const u32 from : w.post) {
                    const Lane& lane = w.sides[from];
                    for (u32 at = lane.heads[i + 1U]; at != none; at = lane.outbox[at].next) {
                        hand(w.sides[lane.outbox[at].to - 1U], lane.outbox[at]);
                    }
                }
            };
            spread(group_of(parts, side_count), job, true);
        }
        const auto clear = [](void* self, const u32 i) {
            World& w = *static_cast<World*>(self);
            w.sides[w.post[i]].sent();
        };
        spread(post.len, clear, wide);
        for (u32 i = 0U; i < side_count; ++i) {
            collect(sides[i]);
        }
        if (heap.size() + others.queue > limits.queue) {
            task = none;
            fail("too many pending events");
        }
    }

    void refresh_soon() noexcept
    {
        soon = never();
        for (const i64 time : next) {
            soon = least(soon, time);
        }
    }

    // Runs every side lane up to, not including, `limit`. Lanes get slices, so
    // that limits on the whole world hold within a slice per lane.
    void window(const Event& limit, const bool mine) noexcept
    {
        bound = limit;
        stirred = true;
        active.clear();
        noted.clear();
        for (u32 i = 0U; i < side_count; ++i) {
            if (next[i] <= limit.time) {
                active.push(i);
            }
        }
        bool sound = true;
        bool within = true;
        // Spreading pays only for enough work. The last window tells how much to
        // expect, and the very first one starts with a small piece to find out.
        probe = rate < 0.0;
        const double length = static_cast<double>(limit.time - reached) + 1.0;
        const u64 begun = core.work;
        bool wide = rate * length > worth;
        for (u32 count = active.len; count != 0U && within;) {
            for (u32 i = 0U; i < count; ++i) {
                brief(sides[active[i]]);
            }
            const auto job = [](void* self, const u32 i) {
                World& w = *static_cast<World*>(self);
                w.sides[w.active[i]].drive(w.bound, w.probe);
            };
            spread(count, job, wide);
            const u64 from = core.work;
            u32 kept = 0U;
            for (u32 i = 0U; i < count; ++i) {
                Lane& side = sides[active[i]];
                collect(side);
                sound = sound && side.core.failed == 0U;
                if (side.more) {
                    active[kept++] = active[i];
                } else if (side.notes.len != 0U) {
                    noted.push(active[i]);
                }
            }
            wide = wide || probe || core.work - from > worth;
            probe = false;
            count = kept;
            within = core.events <= limits.events && core.work <= limits.work;
        }
        if (!parts.hops.empty()) {
            deliver();
        }
        rate = static_cast<double>(core.work - begun) / length;
        reached = limit.time;
        refresh_soon();
        if (mine && within) {
            // Its notes have to go between those of the others.
            trade(notes, aside);
            placing = true;
            torn = false;  // such a message is the first thing here
            while (core.failed == 0U && core.stopped == 0U && heap.size() != 0U && before(heap.top(), limit)) {
                const Event event = heap.top();
                heap.pop();
                turn(event);
            }
            placing = false;
            trade(notes, aside);
        }
        if (!sound) {
            blame_side();
        }
        gather();
        if (!within) {
            task = none;
            core.now = most(core.now, least(soon, limit.time));  // how far every lane got
            fail(core.events > limits.events ? "the event limit was reached" : "the compute limit was reached");
        }
    }

    [[nodiscard]] u32 sooner(const u32 a, const u32 b) const noexcept
    {
        return a == none || (b != none && before(sides[b].heap.top(), sides[a].heap.top())) ? b : a;
    }

    void seat(const u32 lane) noexcept
    {
        first[leaves + lane] = sides[lane].heap.size() == 0U ? none : lane;
        for (u32 i = (leaves + lane) / 2U; i != 0U; i /= 2U) {
            first[i] = sooner(first[i * 2U], first[i * 2U + 1U]);
        }
    }

    // Runs the earliest event of any side lane if it comes before `limit`.
    bool single(const Event& limit) noexcept
    {
        noted.clear();
        Event last{};
        if (!step(limit, last)) {
            return false;
        }
        // Other lanes may hold parts of the same message.
        if (!parts.hops.empty() && (static_cast<u32>(last.rank >> 32U) & 0xfffffU) == unit_arrive) {
            Event past = last;
            ++past.seq;
            while (core.failed == 0U && step(past, last)) {
            }
            --past.seq;
            torn = heap.size() != 0U && !before(past, heap.top()) && !before(heap.top(), past);
        }
        if (!noted.empty()) {
            gather();
        }
        return true;
    }

    bool step(const Event& limit, Event& done) noexcept
    {
        if (stirred) {
            stirred = false;
            for (u32 i = 0U; i < side_count; ++i) {
                first[leaves + i] = sides[i].heap.size() == 0U ? none : i;
            }
            for (u32 i = leaves - 1U; i != 0U; --i) {
                first[i] = sooner(first[i * 2U], first[i * 2U + 1U]);
            }
        }
        const u32 best = first[1];
        if (best == none || !before(sides[best].heap.top(), limit)) {
            return false;
        }
        Lane& side = sides[best];
        brief(side);
        const Event event = side.heap.top();
        side.heap.pop();
        side.turn(event);
        done = event;
        collect(side);
        core.now = event.time;
        seat(best);
        for (const Mail& mail : side.outbox) {
            hand(mail.to == 0U ? *this : sides[mail.to - 1U], mail);
            if (mail.to == 0U) {
                hailed = true;
            } else {
                collect(sides[mail.to - 1U]);
                seat(mail.to - 1U);
            }
        }
        side.sent();
        soon = first[1] == none ? never() : sides[first[1]].heap.top().time;
        if (side.core.failed != 0U) {
            blame_side();
        }
        bool listed = side.notes.len == 0U;
        for (const u32 lane : noted) {
            listed = listed || lane == best;
        }
        if (!listed) {
            noted.push(best);
        }
        return true;
    }

    // Takes over the earliest failure of a side lane. The other lanes may have
    // run on to the end of their window by then.
    void blame_side() noexcept
    {
        const Lane* first = nullptr;
        for (u32 i = 0U; i < side_count; ++i) {
            const Lane& side = sides[i];
            if (side.core.failed != 0U && (first == nullptr || finer(side.place(), first->place()))) {
                first = &side;
            }
        }
        if (first == nullptr || (core.failed != 0U && !finer(first->place(), place()))) {
            return;
        }
        core.failed = 1U;
        core.now = first->core.now;
        turn_rank = first->turn_rank;
        turn_seq = first->turn_seq;
        why.buf.assign(first->why.buf);
    }

    // Merges what the side lanes noted into the order one queue would give.
    void gather() noexcept
    {
        order.clear();
        const auto offer = [&](const u32 i, const u32 at) {
            const Vec<Note>& from = i == side_count ? aside : sides[i].notes;
            if (at < from.len) {
                const Place& place = (i == side_count ? ranks : sides[i].ranks)[at];
                order.push(Event{.time = from[at].time, .rank = place.rank, .seq = place.seq, .load = at, .cause = i, .stamp = place.part});
            }
        };
        for (const u32 i : noted) {
            offer(i, 0U);
            notes_lost += sides[i].notes_lost;
            sides[i].notes_lost = 0U;
        }
        if (!aside.empty()) {
            offer(side_count, 0U);
        }
        const Event last{.time = core.now, .rank = turn_rank, .seq = turn_seq, .stamp = ~0U};
        while (order.size() != 0U) {
            const Event event = order.top();
            order.pop();
            if (core.failed != 0U && !finer(event, last)) {
                break;
            }
            if (notes.len < limits.notes) {
                notes.push(event.cause == side_count ? aside[event.load] : sides[event.cause].notes[event.load]);
            } else {
                ++notes_lost;
            }
            offer(event.cause, event.load + 1U);
        }
        for (const u32 i : noted) {
            sides[i].notes.clear();
            sides[i].ranks.clear();
        }
        aside.clear();
        ranks.clear();
    }

    // ---- large observations ------------------------------------------------

    u32 gaze_kind{};
    bool gazing{};

    void foresee_all() noexcept
    {
        for (u32 kind = 0U; kind < (recording ? 2U : 1U) && core.failed == 0U; ++kind) {
            const u32 wide = parts.gaze[kind].len;
            if (wide < 64U) {
                continue;
            }
            for (u32 i = 0U; i < side_count; ++i) {
                brief(sides[i]);
            }
            gazing = true;
            gaze_kind = kind;
            const auto job = [](void* self, const u32 i) {
                World& w = *static_cast<World*>(self);
                w.sides[i].gaze(w.core.now, w.gaze_kind);
            };
            spread(side_count, job, wide > 2000U);
            for (u32 i = 0U; i < side_count; ++i) {
                collect(sides[i]);
            }
            blame_side();
        }
    }

    void forget_all() noexcept
    {
        if (gazing) {
            gazing = false;
            const auto job = [](void* self, const u32 i) { static_cast<World*>(self)->sides[i].unlook(); };
            spread(side_count, job, parts.gaze[0].len + parts.gaze[1].len > 2000U);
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
        push(Event{.time = at, .rank = rank(0U, unit_poke, 0U), .seq = core.pokes++, .load = keep(load)});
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

    static constexpr u64 magic = 0x36305041'4e534341ULL;  // "ACSNAP06"
    static constexpr u32 head_size = 24U;                 // magic, program, digest of the rest

    // Arrays of fixed size, in the order a snapshot holds them.
    static constexpr u32 fixed_sections = 10U;
    template <typename Fn>
    void fixed(Fn&& fn) noexcept
    {
        fn(all_v);
        fn(all_clock);
        fn(all_pace);
        fn(all_stamp);
        fn(all_reach);
        fn(all_level);
        fn(all_busy);
        fn(all_draws);
        fn(all_blame);
        fn(all_peak);
    }

    // Everything a snapshot holds after the lanes' cores.
    template <typename Fn>
    void sections(Fn&& fn) noexcept
    {
        fixed(fn);
        fn(loads);
        fn(oracle.scan ? scan.items : heap.items);
        for (u32 i = 0U; i < side_count; ++i) {
            fn(sides[i].loads);
            fn(sides[i].heap.items);
        }
    }

    [[nodiscard]] Lane& lane_at(const u32 at) noexcept
    {
        return at == 0U ? *this : sides[at - 1U];
    }

    void save(Vec<u8>& to) noexcept
    {
        to.clear();
        u64 total = head_size + 8U + u64{side_count + 1U} * sizeof(Core);
        sections([&](const auto& part) { total += 8U + u64{part.len} * sizeof(*part.ptr) + 7U; });
        if (total > 0xfffffff0ULL) {
            return;
        }
        to.reserve(static_cast<u32>(total));
        const auto put = [&to](const void* from, const size_t bytes) {
            copy(to.ptr + to.len, from, bytes);
            to.len += static_cast<u32>(bytes);
        };
        const u64 head[4] = {magic, p.hash, 0U, side_count};
        put(head, sizeof(head));
        for (u32 i = 0U; i <= side_count; ++i) {
            put(&lane_at(i).core, sizeof(Core));
        }
        Vec<Piece> pieces{};
        sections([&](const auto& part) {
            const u64 count = part.len;
            put(&count, 8U);
            cut(pieces, to.ptr + to.len, part.ptr, size_t{part.len} * sizeof(*part.ptr));
            to.len += static_cast<u32>(size_t{part.len} * sizeof(*part.ptr));
            while (to.len % 8U != 0U) {
                to.ptr[to.len++] = 0U;
            }
        });
        move(pieces, total);
        const u64 sum = seal(to.ptr + head_size, to.len - head_size);
        copy(to.ptr + 16U, &sum, 8U);
    }

    // Copies for several threads.
    struct Piece {
        void* to{};
        const void* from{};
        size_t bytes{};
    };
    static void cut(Vec<Piece>& pieces, void* to, const void* from, const size_t bytes) noexcept
    {
        constexpr size_t most_bytes = size_t{1U} << 20U;
        for (size_t at = 0U; at < bytes; at += most_bytes) {
            pieces.push(Piece{.to = static_cast<u8*>(to) + at, .from = static_cast<const u8*>(from) + at, .bytes = least(most_bytes, bytes - at)});
        }
    }
    void move(const Vec<Piece>& pieces, const u64 bytes) noexcept
    {
        each(pieces.len, bytes > large, [&](const u32 i) { copy(pieces[i].to, pieces[i].from, pieces[i].bytes); });
    }

    // Finds accidents, not attackers. Summed in blocks, so that threads can share
    // the work, and in four strands, so that one thread does not wait for itself.
    static constexpr u32 seal_block = 1U << 18U;
    static constexpr u64 large = u64{1U} << 20U;

    [[nodiscard]] static u64 digest_block(const u8* data, const u32 bytes) noexcept
    {
        u64 state[4] = {bytes, 1U, 2U, 3U};
        for (u32 at = 0U; at + 8U <= bytes; at += 8U) {
            u64 word = 0U;
            copy(&word, data + at, 8U);
            u64& one = state[at / 8U % 4U];
            one = (one ^ word) * 0x9e3779b97f4a7c15ULL;
            one ^= one >> 32U;
        }
        return random::fold(random::fold(random::fold(state[0], state[1]), state[2]), state[3]);
    }

    [[nodiscard]] static u64 digest(const u8* data, const u32 bytes) noexcept
    {
        u64 state = bytes;
        for (u64 at = 0U; at < bytes; at += seal_block) {
            state = random::fold(state, digest_block(data + at, static_cast<u32>(least<u64>(seal_block, bytes - at))));
        }
        return random::mix(state);
    }

    // The same on all threads.
    [[nodiscard]] u64 seal(const u8* data, const u32 bytes) noexcept
    {
        Vec<u64> sums{};
        sums.resize(static_cast<u32>((u64{bytes} + seal_block - 1U) / seal_block), 0U);
        each(sums.len, bytes > large, [&](const u32 i) {
            const u64 at = u64{i} * seal_block;
            sums[i] = digest_block(data + at, static_cast<u32>(least<u64>(seal_block, bytes - at)));
        });
        u64 state = bytes;
        for (const u64 sum : sums) {
            state = random::fold(state, sum);
        }
        return random::mix(state);
    }

    // One array inside a snapshot, not yet trusted.
    struct Spot {
        const u8* at{};
        u32 count{};

        template <typename T>
        [[nodiscard]] T read(const u32 i) const noexcept
        {
            T out{};
            copy(&out, at + size_t{i} * sizeof(T), sizeof(T));
            return out;
        }
    };

    [[nodiscard]] bool sound_load(const Load& load) const noexcept
    {
        if (load.link != none && (load.link >= p.links.len || load.link_item >= p.blocks[p.links[load.link].block].count)) {
            return false;
        }
        for (u32 k = 0U; k < load.count; ++k) {
            if (load.slot[k] >= p.slots) {
                return false;
            }
            if (load.on[k] != none) {
                if (load.on[k] >= p.tasks.len || p.tasks[load.on[k]].job != Job::on) {
                    return false;
                }
                const Block& block = p.blocks[p.tasks[load.on[k]].block];
                if (load.slot[k] < block.base || load.slot[k] - block.base >= block.count * block.stride) {
                    return false;
                }
            }
        }
        return true;
    }

    // A side lane may only hold messages between its own elements.
    [[nodiscard]] bool sound_home(const Load& load, const u32 lane) const noexcept
    {
        if (lane == 0U) {
            return true;
        }
        const auto inside = [&](const u32 block, const u32 item) { return p.blocks[block].count > 1U && parts.atom_lane[parts.atom_at[block] + item] == lane; };
        if (load.link == none || ((load.part & part_count) != 0U && parts.loose[load.link] == 0U && !inside(p.links[load.link].block, load.link_item))) {
            return false;
        }
        for (u32 k = 0U; k < load.count; ++k) {
            bool found = (load.part >> k & 1U) == 0U;
            for (u32 at = 0U; at < p.blocks.len && !found; ++at) {
                const Block& block = p.blocks[at];
                found = load.slot[k] >= block.base && load.slot[k] - block.base < block.count * block.stride && inside(at, (load.slot[k] - block.base) / block.stride) && (load.on[k] == none || (p.tasks[load.on[k]].block == at && parts.main_only[load.on[k]] == 0U));
            }
            if (!found) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] bool sound_event(const Event& event, const i64 now, const u32 count, const u32 lane) const noexcept
    {
        const u32 unit = static_cast<u32>(event.rank >> 32U) & 0xfffffU;
        const u32 element = static_cast<u32>(event.rank);
        if (event.time < now) {
            return false;
        }
        if (unit == unit_step) {
            return element < p.islands() && (split == nullptr || parts.island_lane[element] == lane);
        }
        if (unit == unit_arrive || unit == unit_poke) {
            return event.load < count;
        }
        return unit <= p.tasks.len && element < p.blocks[p.tasks[unit - 1U].block].count && p.tasks[unit - 1U].job != Job::on && (split == nullptr || parts.owner(p, unit, element) == lane);
    }

    // Accepts only bytes written by save() for this very program. Indices are
    // range-checked as well: the digest finds accidents, not attackers.
    [[nodiscard]] bool restore(const u8* from, const u32 bytes) noexcept
    {
        const u32 cores = head_size + 8U;
        const u32 body = cores + (side_count + 1U) * static_cast<u32>(sizeof(Core));
        if (bytes < body || bytes % 8U != 0U) {
            return false;
        }
        u64 head[4]{};
        copy(head, from, sizeof(head));
        if (head[0] != magic || head[1] != p.hash || head[2] != seal(from + head_size, bytes - head_size) || head[3] != side_count) {
            return false;
        }
        const Spot core_spot{from + cores, side_count + 1U};
        Vec<Spot> spots{};
        u32 at = body;
        bool good = true;
        sections([&](const auto& part) {
            u64 count = 0U;
            if (good && bytes - at >= 8U) {
                copy(&count, from + at, 8U);
                at += 8U;
                const u64 need = (count * sizeof(*part.ptr) + 7U) & ~u64{7U};
                good = count < 0xffffffffU && need <= bytes - at && (spots.len >= fixed_sections || count == part.len);
                if (good) {
                    spots.push(Spot{from + at, static_cast<u32>(count)});
                    at += static_cast<u32>(need);
                }
            } else {
                good = false;
            }
        });
        if (!good || at != bytes) {
            return false;
        }
        const Core main = core_spot.read<Core>(0U);
        good = main.now >= 0;
        u64 queue = 0U;
        for (u32 lane = 0U; lane <= side_count; ++lane) {
            queue += spots[fixed_sections + 2U * lane + 1U].count;
        }
        const bool wide = bytes > large;
        Vec<u8> bad{};
        bad.resize(side_count + 1U, u8{0U});
        each(good && queue <= limits.queue ? side_count + 1U : 0U, wide, [&](const u32 lane) {
            const Core next_core = core_spot.read<Core>(lane);
            const Spot load_spot = spots[fixed_sections + 2U * lane];
            const Spot event_spot = spots[fixed_sections + 2U * lane + 1U];
            bool fine = next_core.now >= 0 && (next_core.free == none || next_core.free < load_spot.count);
            // Every slip belongs to one message or to the free ones.
            Vec<u8> used{};
            used.resize(load_spot.count, u8{0U});
            const auto claim = [&](u32 at_slip, const u32 most_slips) {
                for (u32 i = 0U; fine && i < most_slips && at_slip != none; ++i) {
                    fine = at_slip < load_spot.count && used[at_slip] == 0U;
                    if (fine) {
                        used[at_slip] = 1U;
                        at_slip = load_spot.read<Slip>(at_slip).next;
                    }
                }
                fine = fine && at_slip == none;
            };
            claim(next_core.free, load_spot.count);
            // After a failure, other lanes may be past its instant.
            const i64 now = lane == 0U || main.failed == 0U ? main.now : 0;
            for (u32 i = 0U; fine && i < event_spot.count; ++i) {
                const Event event = event_spot.read<Event>(i);
                fine = sound_event(event, now, load_spot.count, lane);
                const u32 unit = static_cast<u32>(event.rank >> 32U) & 0xfffffU;
                if (fine && (unit == unit_arrive || unit == unit_poke)) {
                    claim(event.load, 4U);
                    if (fine) {
                        Slip held{};
                        const Load load = unfold(event.load, [&](const u32 k) -> const Slip& { return held = load_spot.read<Slip>(k); });
                        fine = sound_load(load) && sound_home(load, lane);
                    }
                }
            }
            bad[lane] = fine ? 0U : 1U;
        });
        good = good && queue <= limits.queue;
        for (const u8 mark : bad) {
            good = good && mark == 0U;
        }
        // Ranges of the other arrays, a stretch at a time.
        constexpr u32 stretch_size = 1U << 17U;
        const auto check = [&](const u32 which, const auto& fits) {
            const u32 count = good ? spots[which].count : 0U;
            Vec<u8> wrong{};
            wrong.resize(static_cast<u32>((u64{count} + stretch_size - 1U) / stretch_size), u8{0U});
            each(wrong.len, wide, [&](const u32 k) {
                bool fine = true;
                for (u64 i = u64{k} * stretch_size; i < least<u64>(count, (u64{k} + 1U) * stretch_size); ++i) {
                    fine = fine && fits(static_cast<u32>(i));
                }
                wrong[k] = fine ? 0U : 1U;
            });
            for (const u8 mark : wrong) {
                good = good && mark == 0U;
            }
        };
        const auto times = [&](const u32 which, const i64 low, const i64 high) {
            check(which, [&](const u32 i) { const i64 x = spots[which].template read<i64>(i); return x >= low && x <= high; });
        };
        const auto within = [&](const u32 which, const double low, const double high) {
            check(which, [&](const u32 i) { const double x = spots[which].template read<double>(i); return x >= low && x <= high; });
        };
        constexpr i64 end = 9000000000000000000LL;
        within(0U, -1.7976931348623157e308, 1.7976931348623157e308);
        times(1U, 0, main.failed != 0U ? end : main.now);
        within(2U, p.syntax.step * 1e-15, p.syntax.step);
        times(4U, 1, horizon);
        times(6U, 0, end);
        within(9U, 0.0, 1.7976931348623157e308);
        if (!good) {
            return false;
        }
        Vec<Piece> pieces{};
        u32 section = 0U;
        const auto read = [&](auto& part) {
            part.resize(spots[section].count);
            cut(pieces, part.ptr, spots[section].at, size_t{spots[section].count} * sizeof(*part.ptr));
            ++section;
        };
        fixed(read);
        read(loads);
        read(oracle.scan ? scan.items : heap.items);
        move(pieces, bytes);
        each(side_count, wide, [&](const u32 i) {
            const auto take_over = [&](auto& part, const Spot& spot) {
                part.resize(spot.count);
                copy(part.ptr, spot.at, size_t{spot.count} * sizeof(*part.ptr));
            };
            take_over(sides[i].loads, spots[fixed_sections + 2U * i + 2U]);
            take_over(sides[i].heap.items, spots[fixed_sections + 2U * i + 3U]);
        });
        scan.best = none;
        others = Others{};
        for (u32 lane = 0U; lane <= side_count; ++lane) {
            Lane& to = lane_at(lane);
            to.core = core_spot.read<Core>(lane);
            to.notes.clear();
            to.why.buf.clear();
            if (lane != 0U) {
                to.ranks.clear();
                to.queued = to.heap.size();
                others.queue += to.queued;
                tops[lane - 1U] = to.heap.size() == 0U ? never() : to.heap.top().time;
            }
        }
        stirred = true;
        rate = -1.0;
        few = 0U;
        torn = false;
        reached = core.now;
        ahead = shortest();
        refresh_soon();
        rows.clear();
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
        for (u32 lane = 0U; lane <= side_count; ++lane) {
            pending += waiting(lane == 0U ? static_cast<const Lane&>(*this) : sides[lane - 1U]);
        }
        return random::fold(state, pending);
    }

    [[nodiscard]] u64 waiting(const Lane& lane) const noexcept
    {
        u64 pending = 0U;
        for (const auto& event : oracle.scan ? lane.scan.items : lane.heap.items) {
            const u32 unit = static_cast<u32>(event.rank >> 32U) & 0xfffffU;
            if (unit == unit_step && event.stamp != stamp[static_cast<u32>(event.rank)]) {
                continue;  // superseded plan
            }
            if (unit != unit_arrive && unit != unit_poke && unit != unit_step && p.tasks[unit - 1U].cohort && static_cast<u32>(event.rank) != 0U) {
                continue;  // the cohort form books one entry for the group
            }
            u64 one = random::fold(static_cast<u64>(event.time), event.rank);
            if (unit == unit_arrive || unit == unit_poke) {
                const Load load = lane.letter(event.load);
                if ((load.part & part_count) == 0U) {
                    continue;  // counted where the sender is
                }
                for (u32 i = 0U; i < load.count; ++i) {
                    one = random::fold(random::fold(one, load.slot[i]), bits(load.value[i]));
                }
            }
            pending += one;
        }
        return pending;
    }

    [[nodiscard]] u64 bytes() const noexcept
    {
        u64 total = sizeof(World) + parts.bytes() + side_count * sizeof(Lane);
        const_cast<World*>(this)->sections([&](const auto& part) { total += u64{part.cap} * sizeof(*part.ptr); });
        return total;
    }
};

inline void Lane::foresee() noexcept
{
    if (sides != nullptr) {
        static_cast<World*>(this)->foresee_all();
    }
}

inline void Lane::forget() noexcept
{
    if (sides != nullptr) {
        static_cast<World*>(this)->forget_all();
    }
}

}  // namespace arc::engine
