#include <arc/queue.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <queue>
#include <random>
#include <string_view>
#include <tuple>
#include <vector>

namespace {

enum Kind : unsigned { sample,
                       delivery,
                       fault,
                       recovery };

struct Event {
    unsigned time, sequence, parent;
    Kind kind;

    bool operator<(const Event& other) const
    {
        return time < other.time || (time == other.time && sequence < other.sequence);
    }

    bool operator==(const Event&) const = default;
};

static_assert(sizeof(Event) == 16);

void check(bool condition)
{
    if (!condition) {
        std::fputs("queue validation failed\n", stderr);
        std::abort();
    }
}

struct Later {
    bool operator()(const Event& a, const Event& b) const
    {
        return std::tie(a.time, a.sequence) > std::tie(b.time, b.sequence);
    }
};

struct Oracle {
    std::priority_queue<Event, std::vector<Event>, Later> records;
    auto size() const
    {
        return records.size();
    }
    bool push(Event e)
    {
        records.push(e);
        return true;
    }
    Event pop()
    {
        Event e = records.top();
        records.pop();
        return e;
    }
};

// Exercise intermediate occupancies, tied timestamps, full-queue rejection,
// and empty-drain-refill cycles independently of the synthetic workload.
template <unsigned Capacity>
void verify()
{
    arc::lab::Sorted<Event, Capacity> sorted;
    arc::lab::Heap<Event, Capacity> heap;
    Oracle oracle;
    std::mt19937 rng(17);
    for (unsigned i = 1; i <= 100000; ++i) {
        if (oracle.size() == 0 || (rng() & 1)) {
            const Event value{static_cast<unsigned>(rng() % 8), i, 0, sample};
            const bool fits = oracle.size() < Capacity;
            check(sorted.push(value) == fits);
            check(heap.push(value) == fits);
            if (fits) {
                check(oracle.push(value));
            }
        } else {
            const Event value = oracle.pop();
            check(sorted.pop() == value && heap.pop() == value);
        }
        check(sorted.size() == oracle.size() && heap.size() == oracle.size());
        if (oracle.size()) {
            check(sorted.top() == oracle.records.top() && heap.top() == sorted.top());
        }
    }
}

struct Work {
    unsigned rooms, samples, delay, repetitions;
};

void simulate(auto& queue, Work work, auto consume)
{
    unsigned id = 0;
    for (unsigned i = 0; i < work.rooms; ++i) {
        check(queue.push({0, ++id, 0, sample}));
        check(queue.push({43200, ++id, 0, fault}));
        check(queue.push({50400, ++id, 0, recovery}));
    }
    while (queue.size()) {
        const Event e = queue.pop();
        consume(e);
        if (e.kind == sample) {
            check(queue.push({e.time + work.delay, ++id, e.sequence, delivery}));
            if (e.time + 60 < work.samples * 60) {
                check(queue.push({e.time + 60, ++id, e.sequence, sample}));
            }
        }
    }
}

template <class Queue>
void measure(const char* name, Work work, const std::vector<Event>& expected)
{
    auto q = std::make_unique<Queue>();
    std::size_t index = 0;
    simulate(*q, work, [&](Event e) {
        check(index < expected.size() && e == expected[index++]);
    });
    check(index == expected.size());

    using Clock = std::chrono::steady_clock;
    using Ns = std::chrono::duration<double, std::nano>;
    std::array<double, 7> times{};
    unsigned long long reference = 0;
    for (const auto& e : expected) {
        reference = 33 * reference + e.time + e.sequence + e.parent + e.kind;
    }
    for (auto& ns : times) {
        const auto start = Clock::now();
        for (unsigned i = 0; i < work.repetitions; ++i) {
            unsigned long long digest = 0;
            simulate(*q, work, [&](Event e) {
                digest = 33 * digest + e.time + e.sequence + e.parent + e.kind;
            });
            check(digest == reference);
        }
        ns = Ns(Clock::now() - start).count() / (index * work.repetitions);
    }

    std::sort(times.begin(), times.end());
    std::printf("%u,%u,%u,%zu,%u,%s,%zu,%.2f,%.2f,%.2f\n", work.rooms, work.samples, work.delay, index, work.repetitions, name, sizeof(Queue), times.front(), times[3], times.back());
    std::fflush(stdout);
}

template <unsigned Rooms>
void compare(unsigned samples, unsigned delay, unsigned repetitions)
{
    Work work{Rooms, samples, delay, repetitions};
    std::vector<Event> expected;
    const unsigned count = Rooms * (2 * samples + 2);
    expected.reserve(count);
    Oracle oracle;
    simulate(oracle, work, [&](Event e) {
        expected.push_back(e);
    });
    check(expected.size() == count);
    // Sample + five in-flight deliveries + two fault edges per room.
    if constexpr (Rooms <= 1000) {
        measure<arc::lab::Sorted<Event, Rooms * 8>>("sorted", work, expected);
    }
    measure<arc::lab::Heap<Event, Rooms * 8>>("heap", work, expected);
}

}  // namespace

int main(int argc, char** argv)
{
    const bool small = argc == 2 && std::string_view{argv[1]} == "--single";
    if (argc != 1 && !small) {
        std::fputs("usage: queues [--single]\n", stderr);
        return 2;
    }
    verify<1>();
    verify<2>();
    verify<3>();
    verify<8>();
    verify<63>();
    std::puts("rooms,samples_per_room,delay_s,events,repetitions,queue,bytes,min_ns,median_ns,max_ns");
    if (small) {
        compare<1>(1440, 20, 4096);
        compare<1>(1440, 300, 4096);
        return 0;
    }
    for (unsigned delay : {20U, 300U}) {
        compare<1>(1440, delay, 256);
        compare<100>(1440, delay, 1);
        compare<1000>(60, delay, 1);
    }
    compare<10000>(12, 20, 1);
    compare<100000>(4, 20, 1);
    compare<1000000>(1, 20, 1);
}
