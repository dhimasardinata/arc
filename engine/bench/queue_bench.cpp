// Event-queue bake-off. Candidates that lost stay here, out of the engine, so
// the decision in docs/engine/decisions.md can be rerun on other machines.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "arc/engine/queue.hpp"
#include "arc/engine/random.hpp"

using namespace arc::engine;

namespace {

// Monotone radix heap over time; ties inside an instant go to a small heap.
struct Radix {
    std::vector<Event> bucket[65];
    Heap<4> now{};
    i64 last{};
    u32 count{};

    [[nodiscard]] static int slot(const i64 a, const i64 b)
    {
        return a == b ? 0 : 64 - __builtin_clzll(static_cast<u64>(a ^ b));
    }
    [[nodiscard]] u32 size() const
    {
        return count;
    }
    void push(const Event& e)
    {
        ++count;
        const int at = slot(e.time, last);
        if (at == 0) {
            now.push(e);
        } else {
            bucket[at].push_back(e);
        }
    }
    const Event& top()
    {
        if (now.size() == 0U) {
            int at = 1;
            while (bucket[at].empty()) {
                ++at;
            }
            i64 low = bucket[at][0].time;
            for (const auto& e : bucket[at]) {
                low = std::min(low, e.time);
            }
            last = low;
            for (const auto& e : bucket[at]) {
                const int to = slot(e.time, last);
                if (to == 0) {
                    now.push(e);
                } else {
                    bucket[to].push_back(e);
                }
            }
            bucket[at].clear();
        }
        return now.top();
    }
    void pop()
    {
        static_cast<void>(top());
        now.pop();
        --count;
    }
};

// Calendar queue with unsorted days and lazy resize.
struct Calendar {
    std::vector<std::vector<Event>> days{};
    i64 width{1};
    i64 clock{};
    u32 count{};
    size_t day{none};
    size_t index{};

    Calendar()
    {
        days.resize(16);
    }
    [[nodiscard]] u32 size() const
    {
        return count;
    }
    void place(const Event& e)
    {
        days[static_cast<u64>(e.time / width) & (days.size() - 1U)].push_back(e);
    }
    void resize(const size_t want)
    {
        std::vector<Event> all;
        for (auto& d : days) {
            all.insert(all.end(), d.begin(), d.end());
            d.clear();
        }
        i64 low = INT64_MAX;
        i64 high = 0;
        for (const auto& e : all) {
            low = std::min(low, e.time);
            high = std::max(high, e.time);
        }
        days.resize(want);
        width = std::max<i64>(1, all.empty() ? 1 : 3 * (high - low) / static_cast<i64>(all.size()));
        for (const auto& e : all) {
            place(e);
        }
    }
    void push(const Event& e)
    {
        day = none;
        place(e);
        if (++count > 2U * days.size()) {
            resize(days.size() * 2U);
        }
    }
    const Event& top()
    {
        if (day != none) {
            return days[day][index];
        }
        i64 slot = clock / width;
        for (size_t tries = 0; tries <= days.size(); ++tries, ++slot) {
            const size_t at = static_cast<u64>(slot) & (days.size() - 1U);
            const i64 end = (slot + 1) * width;
            size_t best = none;
            for (size_t i = 0; i < days[at].size(); ++i) {
                if (days[at][i].time < end && (best == none || before(days[at][i], days[at][best]))) {
                    best = i;
                }
            }
            if (best != none) {
                day = at;
                index = best;
                return days[at][best];
            }
        }
        for (size_t at = 0; at < days.size(); ++at) {
            for (size_t i = 0; i < days[at].size(); ++i) {
                if (day == none || before(days[at][i], days[day][index])) {
                    day = at;
                    index = i;
                }
            }
        }
        return days[day][index];
    }
    void pop()
    {
        clock = top().time;
        days[day][index] = days[day].back();
        days[day].pop_back();
        day = none;
        --count;
    }
};

// Hold model: pop the earliest event, push one later. `spread` picks delays.
// Stops at a time budget; a candidate that cannot finish reports the ops it did.
template <typename Queue>
double hold(const u32 depth, const int spread, u64& sum, bool& done)
{
    Queue queue{};
    u64 draw = 0;
    const auto delay = [&]() -> i64 {
        const double u = random::unit(1, 2, ++draw);
        if (spread == 0) {
            return static_cast<i64>(-math::log(u) * 1e9);  // exponential
        }
        if (spread == 1) {
            return 1000000000;  // one shared period: all ties
        }
        return u < 0.9 ? static_cast<i64>(u * 1e6) : static_cast<i64>(u * 1e12);  // bimodal
    };
    for (u32 i = 0; i < depth; ++i) {
        queue.push(Event{.time = delay(), .rank = rank(0, 1, i)});
    }
    const u32 ops = std::max<u32>(300000U, depth);
    u64 check = 0;
    u32 ran = 0;
    const auto start = std::chrono::steady_clock::now();
    const auto stop = start + std::chrono::milliseconds(1500);
    for (; ran < ops; ++ran) {
        if (ran % 1024U == 0U && std::chrono::steady_clock::now() > stop) {
            break;
        }
        Event e = queue.top();
        queue.pop();
        check = check * 31U + static_cast<u64>(e.time) + e.rank;
        e.time += delay();
        queue.push(e);
    }
    const std::chrono::duration<double, std::nano> took = std::chrono::steady_clock::now() - start;
    sum = check;
    done = ran == ops;
    return took.count() / std::max<u32>(ran, 1U);
}

template <typename Queue>
double best(const u32 depth, const int spread, u64& sum, bool& done)
{
    double low = 1e30;
    for (int round = 0; round < 3; ++round) {
        low = std::min(low, hold<Queue>(depth, spread, sum, done));
        if (!done) {
            break;
        }
    }
    return low;
}

}  // namespace

int main(int argc, char** argv)
{
    const char* names[] = {"exponential", "periodic", "bimodal"};
    const int only = argc > 1 ? std::atoi(argv[1]) : -1;
    std::printf("ns per hold (pop + push), best of 3; * = hit the 1.5 s budget before finishing\n");
    std::printf("%-12s %8s %10s %10s %10s %10s %10s\n", "workload", "depth", "heap2", "heap4", "heap8", "radix", "calendar");
    bool same = true;
    for (int spread = 0; spread < 3; ++spread) {
        if (only >= 0 && only != spread) {
            continue;
        }
        for (const u32 depth : {10U, 1000U, 100000U, 1000000U}) {
            u64 sum[5]{};
            bool done[5]{};
            const double cost[5] = {
                best<Heap<2>>(depth, spread, sum[0], done[0]),
                best<Heap<4>>(depth, spread, sum[1], done[1]),
                best<Heap<8>>(depth, spread, sum[2], done[2]),
                best<Radix>(depth, spread, sum[3], done[3]),
                best<Calendar>(depth, spread, sum[4], done[4]),
            };
            std::printf("%-12s %8u", names[spread], depth);
            for (int i = 0; i < 5; ++i) {
                same = same && (!done[i] || sum[i] == sum[0]);
                std::printf(" %9.1f%c", cost[i], done[i] ? ' ' : '*');
            }
            std::printf("\n");
            std::fflush(stdout);
        }
    }
    std::printf("pop order identical across finished queues: %s\n", same ? "yes" : "NO");
    return same ? EXIT_SUCCESS : EXIT_FAILURE;
}
