#pragma once

// Splits a scenario into lanes that cannot influence one another between two
// events of the main lane. Each side lane has its own queue and may run ahead on
// its own, on any thread, without changing a single bit of the result.
//
// An atom is one element of an array of parts. Atoms that share continuous
// states, or that write what the other reacts to, are joined. Whatever touches
// the top level or an element chosen at run time belongs to the main lane, which
// runs only while the side lanes wait.
//
// Messages between elements do not join them. One sent now arrives no sooner than
// the shortest delay of its link, so all lanes may run that far before they
// exchange what they sent. Messages that arrive at the same instant keep the
// order in which one queue would handle them: that order depends on the number
// of the sending element, so elements with equal numbers share a lane, and its
// own count decides between messages of one sender.

#include "arc/engine/program.hpp"
#include "arc/engine/queue.hpp"

namespace arc::engine {

inline constexpr u32 lane_most = 8192U;
// Most lanes of a world that fits into caches. Larger worlds get more, so that
// what one lane touches in a row still does. Just below a power of two, as queues
// double their storage.
inline constexpr u32 lane_usual = 256U;
inline constexpr u32 lane_full = 2000U;
// Fewest elements worth a lane: each lane costs a queue entry per cohort and a
// look per window, which physics outweighs much sooner than plain handlers.
inline constexpr u32 lane_atoms = 64U;
inline constexpr u32 lane_islands = 8U;
// Lanes that write to each other meet more often.
inline constexpr u32 lane_linked = 8U;

// A link that side lanes send over, and the smallest message on it in bits.
struct Hop {
    u32 link{};
    double size{};
    bool delay{};  // its latency never changes during a run
    bool speed{};  // nor does its rate
    bool even{};   // and both are the same for every element
};

inline constexpr u32 mail_groups = 64U;

struct Split {
    Vec<Hop> hops{};       // none: lanes exchange nothing
    u32 zero{};            // the lane that counts messages sent by number 0
    u32 shift{};           // neighbouring lanes get their mail from one job: lane >> shift
    bool clash{};          // messages between lanes would need an order that lanes cannot keep
    u32 lanes{1U};         // with the main lane, which is number 0
    Vec<u32> atom_at{};    // block -> its first atom
    Vec<u32> atom_lane{};  // atom -> lane
    Vec<u32> island_lane{};
    Vec<u8> loose{};        // link -> any lane may count its arrivals
    Vec<u8> calm_task{};    // 1: on the main lane, and no side lane can tell when
    Vec<u8> calm_slot{};    // the same for writing a value of the top level
    Vec<u8> calm_island{};  // and for moving physics
    bool calm{};            // there is something of the kind
    Vec<u8> main_only{};    // task -> runs on the main lane for every element
    Vec<u32> group_at{};    // lane * blocks + block -> into `group` (CSR)
    Vec<u32> group{};       // elements, ascending
    Vec<u32> widest{};      // lane -> most states in one of its islands
    Vec<u32> gaze_at[2]{};  // lane -> into `gaze` (CSR)
    Vec<u32> gaze[2]{};     // islands read by every measurement, and by every row

    [[nodiscard]] u32 owner(const Program& p, const u32 unit, const u32 element) const noexcept
    {
        if (unit == unit_limit + 1U) {
            return island_lane[element];
        }
        if (unit == 0U || unit == unit_limit || main_only[unit - 1U] != 0U) {
            return 0U;
        }
        return atom_lane[atom_at[p.tasks[unit - 1U].block] + element];
    }

    [[nodiscard]] u64 bytes() const noexcept
    {
        return 4U * (u64{atom_at.cap} + atom_lane.cap + island_lane.cap + group_at.cap + group.cap + widest.cap + gaze[0].cap + gaze[1].cap) + main_only.cap + loose.cap + calm_task.cap + calm_slot.cap + calm_island.cap + hops.cap * sizeof(Hop);
    }
};

struct Splitter {
    const Program& p;
    Split& out;
    Vec<u32> up{};
    Vec<u32> shape_at{};  // block -> its first entry in `hot`
    Vec<u8> hot{};        // per slot of a block's layout: changes during a run
    Vec<u32> island_atom{};
    Vec<u8> island_main{};
    Vec<u32> guard_atom{};
    Vec<u8> known{};    // per routine: whether it may run for any element
    Vec<u8> watched{};  // per slot of a layout: some element has a reader for it
    Vec<u8> feels{};    // per slot of a layout: answer of felt()
    Vec<u8> tied{};
    Vec<u8> open{};  // per slot of a layout: read by what runs on side lanes
    Vec<u32> guard_task{};
    Vec<u8> deaf{};  // per task: as a handler of messages it needs the main lane
    bool plain{};    // no messages between lanes
    u32 cap{lane_most};
    bool sends_side{};
    bool sends_many{};     // the main lane sends for elements of an array
    u32 steps{1U << 24U};  // bounds the walk in sees()

    [[nodiscard]] u32 root(u32 at) noexcept
    {
        while (up[at] != at) {
            up[at] = up[up[at]];
            at = up[at];
        }
        return at;
    }
    void unite(const u32 a, const u32 b) noexcept
    {
        const u32 x = root(a);
        const u32 y = root(b);
        up[most(x, y)] = least(x, y);
    }
    [[nodiscard]] u32 atom(const u32 block, const u32 item) const noexcept
    {
        return out.atom_at[block] + (p.blocks[block].count > 1U ? item : 0U);
    }
    [[nodiscard]] u32 block_of(const u32 slot) const noexcept
    {
        u32 low = 0U;
        u32 high = p.blocks.len;
        while (high - low > 1U) {
            const u32 mid = (low + high) / 2U;
            (p.blocks[mid].base <= slot ? low : high) = mid;
        }
        while (low != 0U && slot >= p.blocks[low].base + p.blocks[low].count * p.blocks[low].stride) {
            --low;  // blocks without storage share a base with the next
        }
        return low;
    }
    [[nodiscard]] bool stirs(const u32 block, const u32 off) const noexcept
    {
        return hot[shape_at[block] + off] != 0U;
    }
    void heat(const u32 block, const u32 off) noexcept
    {
        hot[shape_at[block] + off] = 1U;
    }
    void heat(const u32 slot) noexcept
    {
        const u32 block = block_of(slot);
        heat(block, (slot - p.blocks[block].base) % p.blocks[block].stride);
    }

    // Marks everything a handler can write.
    void stain(const Task& t) noexcept
    {
        if (t.job == Job::raise || t.job == Job::clear) {
            heat(t.block, t.off);
        }
        if (t.body == none || t.job == Job::record) {
            return;
        }
        const Routine& r = p.routines[t.body];
        for (u32 i = 0U; i < r.count; ++i) {
            const Ins& ins = p.code[r.start + i];
            if (ins.op == Op::st) {
                heat(ins.b);
            } else if (ins.op == Op::str) {
                heat(r.block, ins.b);
            } else if (ins.op == Op::stx) {
                heat(ins.c, ins.b);
            } else if (ins.op == Op::send) {
                const SendPlan& plan = p.sends[ins.b];
                for (u32 k = 0U; k < stat_count; ++k) {
                    heat(p.links[plan.link].block, p.links[plan.link].off + k);
                }
                for (u32 k = 0U; k < plan.count; ++k) {
                    heat(plan.target[k].block, plan.target[k].off);
                }
            }
        }
    }

    // Whether a change of this value is felt at the top level.
    [[nodiscard]] bool felt(const u32 block, const u32 off) noexcept
    {
        u8& answer = feels[shape_at[block] + off];
        if (answer == 0U) {
            answer = watched[shape_at[block] + off] != 0U && reaches(block, off) ? 2U : 1U;
        }
        return answer == 2U;
    }
    [[nodiscard]] bool reaches(const u32 block, const u32 off) const noexcept
    {
        const Block& b = p.blocks[block];
        for (u32 item = 0U; item < b.count; ++item) {
            const u32 slot = b.base + item * b.stride + off;
            for (u32 i = p.watch_at[slot]; i < p.watch_at[slot + 1U]; ++i) {
                const u32 reader = p.watchers[i];
                if ((reader & guard_bit) != 0U ? guard_atom[reader & ~guard_bit] == 0U : island_main[reader] != 0U) {
                    return true;
                }
            }
        }
        return false;
    }

    // Joins an element with everything that reacts to this value of it.
    void tie(const u32 block, const u32 off) noexcept
    {
        if (tied[shape_at[block] + off] != 0U) {
            return;
        }
        tied[shape_at[block] + off] = 1U;
        if (watched[shape_at[block] + off] == 0U) {
            return;
        }
        const Block& b = p.blocks[block];
        for (u32 item = 0U; item < b.count; ++item) {
            const u32 slot = b.base + item * b.stride + off;
            for (u32 i = p.watch_at[slot]; i < p.watch_at[slot + 1U]; ++i) {
                const u32 reader = p.watchers[i];
                unite(atom(block, item), (reader & guard_bit) != 0U ? guard_atom[reader & ~guard_bit] : island_atom[reader]);
            }
        }
    }

    [[nodiscard]] bool fixed(const u32 slot) const noexcept
    {
        const u32 block = block_of(slot);
        if (p.island(slot) != none) {
            return false;
        }
        return p.blocks[block].count == 1U || !stirs(block, (slot - p.blocks[block].base) % p.blocks[block].stride);
    }

    // Can this routine run on a side lane? `own` says that it runs on the
    // element at hand; otherwise it reads some element found at run time.
    [[nodiscard]] bool local(const u32 routine, const bool own) noexcept
    {
        if (routine == none) {
            return true;
        }
        const Routine& r = p.routines[routine];
        for (u32 i = 0U; i < r.count; ++i) {
            const Ins& ins = p.code[r.start + i];
            switch (ins.op) {
                case Op::ld:
                case Op::lds:
                    if (!fixed(ins.b)) {
                        return false;
                    }
                    break;
                case Op::ldr:
                case Op::ldsr:
                    if (!own && (ins.op == Op::ldsr || stirs(r.block, ins.b))) {
                        return false;
                    }
                    break;
                case Op::ldx:
                case Op::ldsx:
                    if (ins.op == Op::ldsx || stirs(ins.c, ins.b)) {
                        return false;
                    }
                    break;
                case Op::call:
                case Op::sum:
                case Op::mean:
                case Op::least:
                case Op::most:
                    if (known[ins.b] == 0U) {
                        known[ins.b] = local(ins.b, false) ? 1U : 2U;
                    }
                    if (known[ins.b] == 2U) {
                        return false;
                    }
                    break;
                case Op::st:
                case Op::stx:
                case Op::stop:
                    return false;
                case Op::str:
                    if (felt(r.block, ins.b)) {
                        return false;
                    }
                    break;
                case Op::send:
                    if (!local(p.sends[ins.b], r.block)) {
                        return false;
                    }
                    break;
                default:
                    break;
            }
        }
        return true;
    }

    [[nodiscard]] bool local(const SendPlan& plan, const u32 block) noexcept
    {
        const LinkPlan& link = p.links[plan.link];
        if (link.block != block || plan.index != none) {
            return false;
        }
        for (const u32 routine : link.routine) {
            if (!local(routine, true)) {
                return false;
            }
        }
        bool leaves = false;
        for (u32 k = 0U; k < stat_count; ++k) {
            if (felt(block, link.off + k)) {
                return false;
            }
        }
        for (u32 k = 0U; k < plan.count; ++k) {
            const Target& target = plan.target[k];
            leaves = leaves || target.block != block || target.index != none;
            if (p.blocks[target.block].count == 1U) {
                // The top level may do anything with it, after everyone else.
                if (plan.count != 1U) {
                    return false;
                }
            } else if (felt(target.block, target.off) || (target.on != none && deaf[target.on] != 0U)) {
                return false;
            }
        }
        // Lanes run ahead by the delay, so there has to be one that is known.
        return !leaves || (!plain && ((link.routine[link_latency] != none && still(link.routine[link_latency])) || (link.routine[link_rate] != none && plan.size != none && still(link.routine[link_rate]))));
    }

    [[nodiscard]] bool sends(const u32 routine) const noexcept
    {
        for (u32 i = 0U; routine != none && i < p.routines[routine].count; ++i) {
            if (p.code[p.routines[routine].start + i].op == Op::send) {
                return true;
            }
        }
        return false;
    }

    void tie(const Task& t) noexcept
    {
        if (t.job == Job::raise || t.job == Job::clear) {
            tie(t.block, t.off);
        }
        const auto body = [&](const u32 routine) {
            const Routine& r = p.routines[routine];
            for (u32 i = 0U; i < r.count; ++i) {
                const Ins& ins = p.code[r.start + i];
                if (ins.op == Op::str) {
                    tie(r.block, ins.b);
                } else if (ins.op == Op::send) {
                    const SendPlan& plan = p.sends[ins.b];
                    for (u32 k = 0U; k < stat_count; ++k) {
                        tie(t.block, p.links[plan.link].off + k);
                    }
                    for (u32 k = 0U; k < plan.count; ++k) {
                        tie(plan.target[k].block, plan.target[k].off);
                    }
                }
            }
        };
        // Handlers of arriving messages are tasks of their own, so their writes
        // are tied as well.
        if (t.body != none) {
            body(t.body);
        }
    }

    // Whether a routine gives the same value all through a run, unless someone
    // outside changes a parameter.
    [[nodiscard]] bool still(const u32 routine) const noexcept
    {
        const Routine& r = p.routines[routine];
        for (u32 i = 0U; i < r.count; ++i) {
            const Ins& ins = p.code[r.start + i];
            if (ins.op == Op::ld) {
                const u32 block = block_of(ins.b);
                if (p.island(ins.b) != none || stirs(block, (ins.b - p.blocks[block].base) % p.blocks[block].stride)) {
                    return false;
                }
            } else if (ins.op == Op::ldr) {
                if (stirs(r.block, ins.b)) {
                    return false;
                }
            } else if (ins.op == Op::time || (ins.op >= Op::ldx && ins.op <= Op::ldsx) || ins.op >= Op::uniform) {
                if (ins.op != Op::out) {
                    return false;
                }
            }
        }
        return true;
    }

    [[nodiscard]] bool even(const u32 routine) const noexcept
    {
        for (u32 i = 0U; routine != none && i < p.routines[routine].count; ++i) {
            const Op op = p.code[p.routines[routine].start + i].op;
            if (op == Op::index || op == Op::ldr || op == Op::ldsr) {
                return false;
            }
        }
        return true;
    }

    // Lists the links that carry messages between lanes, and joins what decides
    // the order of simultaneous arrivals.
    void hops() noexcept
    {
        u32 top = none;  // the largest block whose elements send from side lanes
        for (u32 i = 0U; i < p.tasks.len; ++i) {
            const Task& t = p.tasks[i];
            if (out.main_only[i] != 0U || t.body == none) {
                continue;
            }
            const Routine& r = p.routines[t.body];
            bool sent = false;
            for (u32 at = 0U; at < r.count; ++at) {
                const Ins& ins = p.code[r.start + at];
                if (ins.op != Op::send) {
                    continue;
                }
                sent = true;
                const SendPlan& plan = p.sends[ins.b];
                const LinkPlan& link = p.links[plan.link];
                double size = 0.0;
                u32 writers = 0U;
                for (u32 k = 0U; plan.size != none && k < r.count; ++k) {
                    const Ins& from = p.code[r.start + k];
                    if (from.d == plan.size && from.op != Op::send && from.op != Op::st && from.op != Op::str && from.op != Op::jump && from.op != Op::skip) {
                        ++writers;
                        size = from.op == Op::num ? real(u64{from.b} | (u64{from.c} << 32U)) : 0.0;
                    }
                }
                size = writers == 1U && size > 0.0 && finite(size) ? size : 0.0;
                for (u32 k = 0U; k < plan.count; ++k) {
                    if (plan.target[k].block != link.block || plan.target[k].index != none) {
                        const u32 delay = link.routine[link_latency];
                        const u32 speed = link.routine[link_rate];
                        out.hops.push(Hop{.link = plan.link, .size = size, .delay = delay != none && still(delay), .speed = speed != none && still(speed), .even = even(delay) && even(speed)});
                        break;
                    }
                }
            }
            if (!sent) {
                continue;
            }
            if (top == none) {
                top = t.block;
            } else if (top != t.block) {
                if (p.blocks[t.block].count > p.blocks[top].count) {
                    for (u32 item = 0U; item < p.blocks[top].count; ++item) {
                        unite(atom(top, item), atom(t.block, item));
                    }
                    top = t.block;
                } else {
                    for (u32 item = 0U; item < p.blocks[t.block].count; ++item) {
                        unite(atom(top, item), atom(t.block, item));
                    }
                }
            }
        }
        out.zero = top == none ? 0U : atom(top, 0U);
        // Parts of one message that reach the main lane and others at once would
        // have to mix what they note.
        for (u32 i = 0U; i < p.tasks.len && !out.hops.empty(); ++i) {
            const Task& t = p.tasks[i];
            for (u32 at = 0U; out.main_only[i] == 0U && t.body != none && at < p.routines[t.body].count; ++at) {
                const Ins& ins = p.code[p.routines[t.body].start + at];
                for (u32 k = 0U; ins.op == Op::send && p.sends[ins.b].count > 1U && k < p.sends[ins.b].count; ++k) {
                    const u32 block = p.sends[ins.b].target[k].block;
                    for (u32 item = 0U; item < p.blocks[block].count && !out.clash; ++item) {
                        out.clash = root(atom(block, item)) == 0U;
                    }
                }
            }
        }
    }

    // Islands a routine reads on every path, so that reading them early and in
    // parallel does exactly the work that reading them late would.
    template <typename Fn>
    void sees(const u32 routine, const u32 item, const Fn& fn) noexcept
    {
        if (routine == none) {
            return;
        }
        const Routine& r = p.routines[routine];
        for (u32 i = 0U; i < r.count; ++i) {
            const Ins& ins = p.code[r.start + i];
            if (steps == 0U || ins.op == Op::jump || ins.op == Op::skip) {
                return;
            }
            --steps;
            if (ins.op == Op::lds) {
                fn(p.island(ins.b));
            } else if (ins.op == Op::ldsr) {
                fn(p.island(p.blocks[r.block].base + item * p.blocks[r.block].stride + ins.b));
            } else if (ins.op >= Op::sum && ins.op <= Op::most) {
                for (u32 k = 0U; k < p.blocks[ins.c].count && steps != 0U; ++k) {
                    sees(ins.b, k, fn);
                }
            }
        }
    }

    // Returns false when one lane is all there is to gain.
    bool run(const u32 wish) noexcept
    {
        u32 atoms = 1U;
        u32 shape = 0U;
        for (const auto& block : p.blocks) {
            out.atom_at.push(block.count > 1U ? atoms : 0U);
            atoms += block.count > 1U ? block.count : 0U;
            shape_at.push(shape);
            shape += block.stride;
        }
        u32 want = wish != 0U ? least(wish, lane_most) : least(least(cap, most(lane_usual, least(atoms / lane_full, (1U << 24U) / p.blocks.len))), (atoms - 1U) / (p.islands() * 2U >= atoms ? lane_islands : lane_atoms));
        if (want < 2U || atoms < 3U) {
            return false;
        }
        hot.resize(shape, u8{0U});
        feels.resize(shape, u8{0U});
        watched.resize(shape, u8{0U});
        for (u32 b = 0U; b < p.blocks.len && !p.watchers.empty(); ++b) {
            const Block& block = p.blocks[b];
            for (u32 slot = block.base, item = 0U; item < block.count; ++item) {
                for (u32 off = 0U; off < block.stride; ++off, ++slot) {
                    watched[shape_at[b] + off] |= p.watch_at[slot] != p.watch_at[slot + 1U] ? 1U : 0U;
                }
            }
        }
        tied.resize(shape, u8{0U});
        known.resize(p.routines.len, u8{0U});
        up.resize(atoms);
        for (u32 i = 0U; i < atoms; ++i) {
            up[i] = i;
        }
        island_atom.resize(p.islands(), none);
        island_main.resize(p.islands(), u8{0U});
        const auto join = [&](const u32 island, const u32 at) {
            if (island_atom[island] == none) {
                island_atom[island] = at;
            }
            unite(island_atom[island], at);
        };
        for (u32 i = 0U; i < p.islands(); ++i) {
            for (u32 m = p.member_at[i]; m < p.member_at[i + 1U]; ++m) {
                join(i, atom(p.clusters[p.members[m].cluster].block, p.members[m].item));
            }
        }
        guard_atom.resize(p.guard_count, 0U);
        for (const auto& t : p.tasks) {
            stain(t);
            for (u32 item = 0U; t.job == Job::when && item < p.blocks[t.block].count; ++item) {
                const u32 guard = t.guard + item;
                guard_atom[guard] = atom(t.block, item);
                if (p.guard_home[guard] != none) {
                    join(p.guard_home[guard], guard_atom[guard]);
                }
            }
        }
        for (u32 i = 0U; i < p.islands(); ++i) {
            island_main[i] = root(island_atom[i]) == 0U ? 1U : 0U;
        }

        bool any = false;
        const auto inside = [&](const Task& t) {
            if (t.job == Job::record || p.blocks[t.block].count == 1U) {
                return false;
            }
            if ((t.job == Job::raise || t.job == Job::clear) && felt(t.block, t.off)) {
                return false;
            }
            return local(t.body, true) && (t.job == Job::when || local(t.timer, true)) && local(t.phase, true);
        };
        // Handlers may answer each other in circles: assume that all may stay, and
        // drop those that may not until nothing changes.
        deaf.resize(p.tasks.len, u8{0U});
        for (bool again = true; again;) {
            again = false;
            for (u32 i = 0U; i < p.tasks.len; ++i) {
                if (p.tasks[i].job == Job::on && deaf[i] == 0U && !inside(p.tasks[i])) {
                    deaf[i] = 1U;
                    again = true;
                }
            }
        }
        for (const auto& t : p.tasks) {
            const bool stays = inside(t);
            out.main_only.push(stays ? 0U : 1U);
            if (sends(t.body)) {
                sends_side = sends_side || stays;
                sends_many = sends_many || (!stays && p.blocks[t.block].count > 1U);
            }
        }
        for (u32 i = 0U; i < p.tasks.len; ++i) {
            const Task& t = p.tasks[i];
            // Messages sent at one instant arrive in the order they were sent.
            // Only one lane may hand out that order to senders of one number.
            if (sends_many && sends_side && sends(t.body)) {
                out.main_only[i] = 1U;
            }
            // A fault's start books its end.
            if (t.job == Job::clear && out.main_only[i - 1U] != out.main_only[i]) {
                out.main_only[i] = out.main_only[i - 1U] = 1U;
            }
        }
        for (u32 i = 0U; i < p.tasks.len; ++i) {
            const Task& t = p.tasks[i];
            if (p.blocks[t.block].count == 1U) {
                continue;
            }
            if (out.main_only[i] == 0U) {
                tie(t);
                any = any || t.job != Job::on;
            } else if (t.job == Job::when || t.job == Job::on) {
                // Its moment is found by whoever moves the element, and must not
                // surprise the main lane. A handler of messages matters only
                // through its sender, which is judged with it.
                for (u32 item = 0U; t.job == Job::when && item < p.blocks[t.block].count; ++item) {
                    unite(0U, atom(t.block, item));
                }
            }
        }
        hops();
        if (out.clash) {
            return false;
        }
        for (u32 i = 0U; i < p.islands() && !any; ++i) {
            any = root(island_atom[i]) != 0U;
        }
        if (!any) {
            return false;
        }
        if (wish == 0U && !out.hops.empty()) {
            want = least(want, atoms / (lane_linked * (p.islands() * 2U >= atoms ? lane_islands : lane_atoms)));
            if (want < 2U) {
                return false;
            }
        }

        // Fill lanes with whole groups in order of their first element.
        Vec<u32> size{};
        size.resize(atoms, 0U);
        u32 loose = 0U;
        for (u32 i = 1U; i < atoms; ++i) {
            ++size[root(i)];
            loose += root(i) != 0U ? 1U : 0U;
        }
        const u32 room = (loose + want - 1U) / want;
        u32 lane = 0U;
        u32 held = room;
        out.atom_lane.resize(atoms, 0U);
        for (u32 i = 1U; i < atoms; ++i) {
            const u32 top = root(i);
            if (top == i) {
                if (held >= room) {
                    ++lane;
                    held = 0U;
                }
                out.atom_lane[i] = lane;
                held += size[i];
            } else {
                out.atom_lane[i] = out.atom_lane[top];
            }
        }
        out.lanes = lane + 1U;
        out.zero = out.atom_lane[out.zero];
        while ((lane - 1U) >> out.shift >= mail_groups) {
            ++out.shift;
        }
        if (out.lanes < 3U) {
            return false;
        }
        out.island_lane.resize(p.islands(), 0U);
        out.widest.resize(out.lanes, 0U);
        for (u32 i = 0U; i < p.islands(); ++i) {
            const u32 to = out.island_lane[i] = out.atom_lane[island_atom[i]];
            u32 width = 0U;
            for (u32 m = p.member_at[i]; m < p.member_at[i + 1U]; ++m) {
                width += p.clusters[p.members[m].cluster].count;
            }
            out.widest[to] = most(out.widest[to], width);
        }
        quiet();
        groups();
        gazes();
        return true;
    }

    // Marks what a routine on a side lane reads.
    void expose(const u32 routine) noexcept
    {
        if (routine == none) {
            return;
        }
        const Routine& r = p.routines[routine];
        for (u32 i = 0U; i < r.count; ++i) {
            const Ins& ins = p.code[r.start + i];
            if (ins.op == Op::ld || ins.op == Op::lds) {
                const u32 block = block_of(ins.b);
                open[shape_at[block] + (ins.b - p.blocks[block].base) % p.blocks[block].stride] = 1U;
            } else if (ins.op == Op::ldr || ins.op == Op::ldsr) {
                open[shape_at[r.block] + ins.b] = 1U;
            } else if (ins.op == Op::ldx || ins.op == Op::ldsx) {
                open[shape_at[ins.c] + ins.b] = 1U;
            } else if (ins.op >= Op::call && ins.op <= Op::most && known[ins.b] != 3U) {
                known[ins.b] = 3U;  // visited
                expose(ins.b);
            } else if (ins.op == Op::send) {
                for (const u32 setting : p.links[p.sends[ins.b].link].routine) {
                    expose(setting);
                }
            }
        }
    }

    // Whether the main lane may run this while side lanes are ahead of it: it
    // reads nothing that they change, and changes nothing that they read.
    [[nodiscard]] bool calms(const u32 routine) const noexcept
    {
        if (routine == none) {
            return true;
        }
        const Routine& r = p.routines[routine];
        for (u32 i = 0U; i < r.count; ++i) {
            const Ins& ins = p.code[r.start + i];
            switch (ins.op) {
                case Op::ld:
                case Op::lds: {
                    const u32 block = block_of(ins.b);
                    if (p.island(ins.b) != none ? out.calm_island[p.island(ins.b)] == 0U : block != 0U && stirs(block, (ins.b - p.blocks[block].base) % p.blocks[block].stride)) {
                        return false;
                    }
                    break;
                }
                case Op::ldr:
                    if (r.block != 0U && stirs(r.block, ins.b)) {
                        return false;
                    }
                    break;
                case Op::ldx:
                    if (stirs(ins.c, ins.b)) {
                        return false;
                    }
                    break;
                case Op::st:
                    if (ins.b >= out.calm_slot.len || out.calm_slot[ins.b] == 0U) {
                        return false;
                    }
                    break;
                case Op::ldsr:
                case Op::ldsx:
                case Op::call:
                case Op::sum:
                case Op::mean:
                case Op::least:
                case Op::most:
                case Op::str:
                case Op::stx:
                case Op::send:
                case Op::need:
                case Op::stop:
                    return false;
                default:
                    break;
            }
        }
        return true;
    }

    // Finds what the main lane may do on its own. Starts from everything and
    // drops what fails until nothing changes.
    void quiet() noexcept
    {
        open.resize(hot.len, u8{0U});
        for (u32 i = 0U; i < p.tasks.len; ++i) {
            const Task& t = p.tasks[i];
            if (out.main_only[i] == 0U) {
                expose(t.body);
                expose(t.timer);
                expose(t.phase);
            }
        }
        for (const auto& cluster : p.clusters) {
            if (p.blocks[cluster.block].count != 1U) {
                expose(cluster.routine);
                expose(cluster.slope);
            }
        }
        out.loose.resize(p.links.len, u8{0U});
        for (u32 i = 0U; i < p.links.len; ++i) {
            const LinkPlan& link = p.links[i];
            const u32 at = shape_at[link.block] + link.off + stat_arrived;
            out.loose[i] = link.block != 0U && open[at] == 0U && watched[at] == 0U ? 1U : 0U;
        }
        out.calm_slot.resize(p.blocks[0].stride, u8{1U});
        out.calm_task.resize(p.tasks.len, u8{0U});
        out.calm_island.resize(p.islands(), u8{0U});
        guard_task.resize(p.guard_count, 0U);
        for (u32 i = 0U; i < p.tasks.len; ++i) {
            const Task& t = p.tasks[i];
            out.calm_task[i] = t.block == 0U && t.job != Job::record ? 1U : 0U;
            for (u32 item = 0U; t.job == Job::when && item < p.blocks[t.block].count; ++item) {
                guard_task[t.guard + item] = i;
            }
        }
        for (u32 i = 0U; i < p.islands(); ++i) {
            out.calm_island[i] = out.island_lane[i] == 0U ? 1U : 0U;
        }
        const auto calm_reader = [&](const u32 reader) {
            return (reader & guard_bit) != 0U ? out.calm_task[guard_task[reader & ~guard_bit]] != 0U : out.calm_island[reader] != 0U;
        };
        for (bool again = true; again;) {
            again = false;
            const auto keep = [&](u8& mark, const bool stays) {
                if (mark != 0U && !stays) {
                    mark = 0U;
                    again = true;
                }
            };
            for (u32 slot = 0U; slot < out.calm_slot.len; ++slot) {
                bool stays = open[slot] == 0U && (p.island(slot) == none || out.calm_island[p.island(slot)] != 0U);
                for (u32 i = p.watchers.empty() ? 0U : p.watch_at[slot]; stays && !p.watchers.empty() && i < p.watch_at[slot + 1U]; ++i) {
                    stays = calm_reader(p.watchers[i]);
                }
                keep(out.calm_slot[slot], stays);
            }
            for (u32 i = 0U; i < p.islands(); ++i) {
                bool stays = out.calm_island[i] != 0U;
                for (u32 m = p.member_at[i]; stays && m < p.member_at[i + 1U]; ++m) {
                    const Cluster& c = p.clusters[p.members[m].cluster];
                    stays = c.block == 0U && calms(c.routine) && calms(c.slope);
                    for (u32 k = 0U; stays && k < c.count; ++k) {
                        stays = out.calm_slot[p.state_off[c.first + k]] != 0U;
                    }
                }
                for (u32 k = p.island_guard_at[i]; stays && k < p.island_guard_at[i + 1U]; ++k) {
                    stays = calm_reader(p.island_guards[k] | guard_bit);
                }
                keep(out.calm_island[i], stays);
            }
            for (u32 i = 0U; i < p.tasks.len; ++i) {
                const Task& t = p.tasks[i];
                if (out.calm_task[i] == 0U) {
                    continue;
                }
                bool stays = calms(t.body) && calms(t.timer) && calms(t.phase);
                if (t.job == Job::raise || t.job == Job::clear) {
                    const u32 other = t.job == Job::raise ? i + 1U : i - 1U;
                    stays = stays && out.calm_slot[t.off] != 0U && out.calm_task[other] != 0U;
                }
                keep(out.calm_task[i], stays);
            }
        }
        for (const u8 mark : out.calm_task) {
            out.calm = out.calm || mark != 0U;
        }
        for (const u8 mark : out.calm_island) {
            out.calm = out.calm || mark != 0U;
        }
        // Reports to values that nobody reacts to.
        out.calm = out.calm || !out.hops.empty();
    }

    void groups() noexcept
    {
        Vec<u8> wanted{};
        wanted.resize(p.blocks.len, u8{0U});
        for (u32 i = 0U; i < p.tasks.len; ++i) {
            if (p.tasks[i].cohort && out.main_only[i] == 0U) {
                wanted[p.tasks[i].block] = 1U;
            }
        }
        const u32 blocks = p.blocks.len;
        out.group_at.resize(out.lanes * blocks + 1U, 0U);
        for (u32 pass = 0U; pass < 2U; ++pass) {
            Vec<u32> fill{};
            fill.assign(out.group_at);
            for (u32 b = 0U; b < blocks; ++b) {
                for (u32 item = 0U; wanted[b] != 0U && item < p.blocks[b].count; ++item) {
                    const u32 cell = out.atom_lane[out.atom_at[b] + item] * blocks + b;
                    if (pass == 0U) {
                        ++out.group_at[cell + 1U];
                    } else {
                        out.group[fill[cell]++] = item;
                    }
                }
            }
            if (pass == 0U) {
                for (u32 i = 1U; i < out.group_at.len; ++i) {
                    out.group_at[i] += out.group_at[i - 1U];
                }
                out.group.resize(out.group_at.back());
            }
        }
    }

    void gazes() noexcept
    {
        for (u32 kind = 0U; kind < 2U; ++kind) {
            Vec<u8> seen{};
            seen.resize(p.islands(), u8{0U});
            const auto mark = [&](const u32 island) { seen[island] = 1U; };
            for (u32 i = 0U; kind == 0U && i < p.measures.len; ++i) {
                sees(p.measures[i].routine, 0U, mark);
            }
            if (kind == 1U) {
                sees(p.record, 0U, mark);
            }
            Vec<u32>& at = out.gaze_at[kind];
            at.resize(out.lanes + 1U, 0U);
            for (u32 i = 0U; i < p.islands(); ++i) {
                at[out.island_lane[i] + 1U] += seen[i];
            }
            for (u32 i = 0U; i < out.lanes; ++i) {
                at[i + 1U] += at[i];
            }
            out.gaze[kind].resize(at.back());
            Vec<u32> fill{};
            fill.assign(at);
            for (u32 i = 0U; i < p.islands(); ++i) {
                if (seen[i] != 0U) {
                    out.gaze[kind][fill[out.island_lane[i]]++] = i;
                }
            }
        }
    }
};

}  // namespace arc::engine
