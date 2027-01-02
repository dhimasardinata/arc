#pragma once

// Event order and the event queue.
//
// Events are totally ordered by (time, delta, unit, item, seq). `delta` is the
// superdense micro-step: work caused at an instant runs at the next delta of
// that instant, so cause always precedes effect. Ties are broken by where a
// handler is declared, never by insertion history.

#include "arc/engine/base.hpp"

namespace arc::engine {

struct Event {
    i64 time{};
    u64 rank{};   // delta:12 | unit:20 | item:32
    u32 seq{};    // orders messages that share a sender and an instant
    u32 load{};   // payload index, or none
    u32 cause{};  // id of the event that scheduled this one
    u32 stamp{};  // island version for speculative steps
};
static_assert(sizeof(Event) == 32U);

inline constexpr u32 delta_last = 0xfffU;
inline constexpr u32 unit_limit = 0xfff00U;

[[nodiscard]] constexpr u64 rank(const u32 delta, const u32 unit, const u32 item) noexcept
{
    return (u64{delta} << 52U) | (u64{unit} << 32U) | item;
}

[[nodiscard]] constexpr bool before(const Event& a, const Event& b) noexcept
{
    if (a.time != b.time) {
        return a.time < b.time;
    }
    if (a.rank != b.rank) {
        return a.rank < b.rank;
    }
    return a.seq < b.seq;
}

// Implicit d-ary min-heap.
template <u32 Ways, bool (*Less)(const Event&, const Event&) noexcept = before>
struct Heap {
    Vec<Event> items{};

    [[nodiscard]] u32 size() const noexcept
    {
        return items.len;
    }
    [[nodiscard]] const Event& top() noexcept
    {
        return items[0];
    }
    void clear() noexcept
    {
        items.clear();
    }

    // The first entry before `cap` that `pick` chooses, or `cap`. Looks only at
    // entries before the answer and their children.
    template <typename Fn>
    [[nodiscard]] Event first(const Event& cap, const Fn& pick) const noexcept
    {
        Event best = cap;
        u32 open[Ways * 17U]{};
        u32 count = items.len != 0U ? 1U : 0U;
        while (count != 0U) {
            const u32 at = open[--count];
            if (!Less(items[at], best)) {
                continue;
            }
            if (pick(items[at])) {
                best = items[at];
                continue;
            }
            for (u64 child = u64{at} * Ways + 1U; child <= u64{at} * Ways + Ways && child < items.len; ++child) {
                open[count++] = static_cast<u32>(child);
            }
        }
        return best;
    }

    void push(const Event& event) noexcept
    {
        u32 at = items.push(event);
        const Event held = event;
        while (at != 0U) {
            const u32 up = (at - 1U) / Ways;
            if (!Less(held, items[up])) {
                break;
            }
            items[at] = items[up];
            at = up;
        }
        items[at] = held;
    }

    void pop() noexcept
    {
        const Event held = items.back();
        --items.len;
        const u32 count = items.len;
        if (count == 0U) {
            return;
        }
        u32 at = 0U;
        for (;;) {
            const u64 first = u64{at} * Ways + 1U;
            if (first >= count) {
                break;
            }
            auto best = static_cast<u32>(first);
            const u32 last = static_cast<u32>(least<u64>(first + Ways, count));
            for (u32 child = best + 1U; child < last; ++child) {
                if (Less(items[child], items[best])) {
                    best = child;
                }
            }
            if (!Less(items[best], held)) {
                break;
            }
            items[at] = items[best];
            at = best;
        }
        items[at] = held;
    }
};

// Correctness oracle: an unordered list searched in full on every pop.
struct ScanQueue {
    Vec<Event> items{};
    u32 best{none};

    [[nodiscard]] u32 size() const noexcept
    {
        return items.len;
    }
    void clear() noexcept
    {
        items.clear();
        best = none;
    }
    void push(const Event& event) noexcept
    {
        items.push(event);
        best = none;
    }
    [[nodiscard]] const Event& top() noexcept
    {
        if (best == none) {
            best = 0U;
            for (u32 i = 1U; i < items.len; ++i) {
                if (before(items[i], items[best])) {
                    best = i;
                }
            }
        }
        return items[best];
    }
    void pop() noexcept
    {
        static_cast<void>(top());
        items[best] = items.back();
        --items.len;
        best = none;
    }
};

}  // namespace arc::engine
