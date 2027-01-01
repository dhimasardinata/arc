#include "arc/greenhouse.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>

using namespace arc::lab;
namespace {
using Clock = std::chrono::steady_clock;
constexpr unsigned samples = 2000;
constexpr unsigned daysize = 1441;
using History = std::array<Frame, daysize>;

void require(bool ok)
{
    if (!ok)
        std::abort();
}

// Materialize the same minute history a consumer would retain. A comparison
// outside the timed region makes every observation externally visible.
template <class World>
void simulate(World& world, History& out)
{
    for (auto& f : out)
        require(world.next(f) == Status::ok);
}

template <class World>
double timed(World& w, History& out)
{
    auto start = Clock::now();
    simulate(w, out);
    return std::chrono::duration<double, std::nano>(Clock::now() - start).count();
}

struct Distribution {
    std::array<double, samples> values{};
    void print(const char* name, unsigned events)
    {
        std::sort(values.begin(), values.end());
        const auto median = values[samples / 2 - 1];
        std::printf("%s,%u,%u,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.2f,%.0f,%.0f\n", name, samples, events, values.front(), median, values[1899], values[1979], values[1997], values.back(), median / events, 1e9 * events / median, 1e9 * 86400 / median);
    }
};
}  // namespace

int main()
{
    std::printf("world_bytes,%zu,frame_bytes,%zu,record_bytes,%zu\n", sizeof(Greenhouse), sizeof(Frame), sizeof(Record));
    History a{}, b{}, replay{};
    Distribution sorted, heap, restore;
    for (unsigned i = 0; i < samples + 20; ++i) {
        Scenario s{.seed = i, .outage_min = 120};
        Greenhouse world;
        Experiment<Heap> other;
        require(world.start(s) == Status::ok && other.start(s) == Status::ok);
        auto snapshot = world;
        const unsigned j = i % samples;
        if (i % 2 == 0) {
            sorted.values[j] = timed(world, a);
            heap.values[j] = timed(other, b);
        } else {
            heap.values[j] = timed(other, b);
            sorted.values[j] = timed(world, a);
        }
        auto start = Clock::now();
        world = snapshot;
        simulate(world, replay);
        restore.values[j] = std::chrono::duration<double, std::nano>(Clock::now() - start).count();
        require(a == b && a == replay && a.back().events == 2883);
    }
    std::puts("method,n,events,min_ns,p50_ns,p95_ns,p99_ns,p999_ns,max_ns,ns_per_event,events_per_s,sim_s_per_s");
    sorted.print("sorted", a.back().events);
    heap.print("heap", a.back().events);
    restore.print("restore+sorted", a.back().events);
}
