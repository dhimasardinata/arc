// Measures the engine. Prints one JSON object per line: {"name", "unit", "value"}.
// usage: scale_bench <case> [n]   (tools/engine-bench.py runs them all)
//
// Each case is one process, so peak memory and cache state are its own.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "../src/crew.hpp"
#include "arc/engine/describe.hpp"

using namespace arc::engine;

namespace {

std::atomic<u64> blocks = 0U;

using Clock = std::chrono::steady_clock;

double since(const Clock::time_point begin)
{
    return std::chrono::duration<double>(Clock::now() - begin).count();
}

void put(const std::string& name, const char* unit, const double value)
{
    std::printf("{\"name\":\"%s\",\"unit\":\"%s\",\"value\":%.17g}\n", name.c_str(), unit, value);
}

struct Sim {
    std::unique_ptr<Program> p{std::make_unique<Program>()};
    std::unique_ptr<World> w;
    double compiling{};
    double starting{};

    explicit Sim(const std::string& source, const Oracle& oracle = {}, const Crew& crew = {})
    {
        auto begin = Clock::now();
        if (!compile(*p, Str{source.data(), static_cast<u32>(source.size())})) {
            std::fprintf(stderr, "%.*s\n%s\n", static_cast<int>(p->syntax.fault.text.buf.len), p->syntax.fault.text.buf.ptr, source.c_str());
            std::exit(2);
        }
        compiling = since(begin);
        begin = Clock::now();
        w = std::make_unique<World>(*p, 1U, Limits{}, oracle, crew);
        w->recording = false;
        w->noting = false;
        starting = since(begin);
    }
    double run(const double until) const
    {
        const auto begin = Clock::now();
        if (w->run(nanos(until)) == Status::failed) {
            std::fprintf(stderr, "run failed\n");
            std::exit(2);
        }
        return since(begin);
    }
};

// Entities with their own period: every handler run is its own queue event.
std::string timers(const u32 n)
{
    return "run 1000 s\npart Node { param wait = 1 s + 1 s * mod(index * 0.6180339887, 1)\nvar count = 0\nevery wait { count += 1 } }\nuse node[" + std::to_string(n) + "] = Node()\n";
}

// Entities in lock step: one queue event serves the whole array.
std::string cohort(const u32 n)
{
    return "run 1000 s\npart Node { var x = index\nevery 1 s { x = 0.5 * x + 1 } }\nuse node[" + std::to_string(n) + "] = Node()\n";
}

// Thermostats: a continuous state with two guards each.
std::string rooms(const u32 n)
{
    return "run 1000 s\nsolver rk45 tol 1e-6 step 10 s\npart Room { param gain = 0.9 + 0.2 * mod(index * 0.6180339887, 1)\nvar heat = 0\nstate temp = 20 degC rate (5 degC - temp) / 600 s + gain * heat * 30 K / 600 s\n"
           "when temp < 19 degC { heat = 1 }\nwhen temp > 21 degC { heat = 0 } }\nuse room[" +
        std::to_string(n) + "] = Room()\n";
}

// Tanks with an inflow pulse each: a continuous state touched by its own timer.
std::string tanks(const u32 n)
{
    return "run 1000 s\nsolver rk45 tol 1e-6 step 10 s\npart Tank { param wait = 1 s + 1 s * mod(index * 0.6180339887, 1)\nstate level = 1 rate -level * level / 20 s\nevery wait { level += 0.1 } }\nuse tank[" + std::to_string(n) + "] = Tank()\n";
}

// Machines that run alone but report to a supervisor every ten seconds.
std::string plant(const u32 n)
{
    return "run 1000 s\nvar pace = 1\npart Cell { param wait = 1 s + 1 s * mod(index * 0.6180339887, 1)\nvar made = 0\nstate heat = 1 rate pace * 1 Hz - heat / 20 s\nevery wait { made += pace; heat += 0.1 } }\nuse cell[" + std::to_string(n) +
        "] = Cell()\nevery 10 s { pace = mean(cell.made) > 100 ? 0.5 : 1 }\n";
}

// Sensor nodes that pass readings to the next one over their own radio.
std::string ring(const u32 n)
{
    const std::string count = std::to_string(n);
    return "run 1000 s\npart Node { param wait = 1 s + 1 s * mod(index * 0.6180339887, 1)\nvar x = index\nvar heard = 0\nvar total = 0\n"
           "link radio { rate 9.6 kbps; latency 20 ms; loss 5 %; retry 1 }\n"
           "every wait { x += 1; send radio 24 B { node[mod(index + 1, " +
        count + ")].heard = x } }\non heard { total += heard } }\nuse node[" + count + "] = Node()\n";
}

// The same, but every message goes to a node far away.
std::string mesh(const u32 n)
{
    std::string s = ring(n);
    const std::string next = "mod(index + 1,";
    s.replace(s.find(next), next.size(), "mod(index * 7 + taken * 101,");
    const std::string var = "var x = index\n";
    s.replace(s.find(var), var.size(), "var x = index\nlet taken = x - index\n");
    return s;
}

// Every node reports to one place.
std::string hub(const u32 n)
{
    return "run 1000 s\nvar news = 0\nvar total = 0\non news { total += news }\npart Node { param wait = 1 s + 1 s * mod(index * 0.6180339887, 1)\nvar x = index\nvar k = 0\n"
           "link radio { rate 9.6 kbps; latency 20 ms; loss 5 %; retry 1 }\n"
           "every wait { x = mod(x * 1.1 + 1, 1000); k += 1; if mod(k, 10) < 1 { send radio 24 B { news = x } } } }\nuse node[" +
        std::to_string(n) + "] = Node()\n";
}

void scale(const char* name, std::string (*make)(u32), const u32 n, const Oracle& oracle = {}, const u32 threads = 1U)
{
    const std::string tag = std::string(name) + "/" + std::to_string(n) + (threads == 1U ? "" : "/" + std::to_string(threads) + " threads");
    Pool pool(threads);
    Sim s(make(n), oracle, pool.crew());
    // Warm up one period, then grow the span until it takes long enough to time.
    double now = 2.0;
    s.run(now);
    const u64 held = blocks;
    u64 events = 0U;
    double took = 0.0;
    double span = 0.5;
    while ((took < 0.25 || events == 0U) && now < 4e6) {
        const u64 from = s.w->core.events;
        span *= 2.0;
        now += span;
        took = s.run(now);
        events = s.w->core.events - from;
    }
    put(tag + "/time", "ns/event", took * 1e9 / static_cast<double>(events));
    put(tag + "/speed", "entity-seconds/s", span * n / took);
    put(tag + "/allocations", "per event", static_cast<double>(blocks - held) / static_cast<double>(events));
    put(tag + "/memory", "bytes/entity", static_cast<double>(s.w->bytes()) / n);
    put(tag + "/compile", "ms", s.compiling * 1e3);
    put(tag + "/start", "ms", s.starting * 1e3);
    Vec<u8> image{};
    s.w->save(image);
    double save = 1e9;
    double restore = 1e9;
    for (int i = 0; i < 5; ++i) {
        auto begin = Clock::now();
        s.w->save(image);
        save = std::min(save, since(begin));
        begin = Clock::now();
        if (!s.w->restore(image.ptr, image.len)) {
            std::exit(2);
        }
        restore = std::min(restore, since(begin));
    }
    put(tag + "/save", "us", save * 1e6);
    put(tag + "/restore", "us", restore * 1e6);
    put(tag + "/image", "bytes/entity", static_cast<double>(image.len) / n);
    // Not getrusage: its peak survives exec, so it can be the parent's.
    std::ifstream status("/proc/self/status");
    for (std::string line; std::getline(status, line);) {
        if (line.starts_with("VmHWM:")) {
            put(tag + "/peak", "MB", std::strtod(line.c_str() + 6, nullptr) / 1024.0);
        }
    }
}

// Time per event, one event at a time. Includes the clock itself.
void latency(const char* name, const std::string& source)
{
    Sim s(source);
    s.run(5.0);
    std::vector<double> ns;
    for (u32 i = 0U; i < 400000U; ++i) {
        const auto begin = Clock::now();
        if (s.w->run(nanos(1e6), 1U) != Status::budget) {
            break;
        }
        ns.push_back(since(begin) * 1e9);
    }
    std::ranges::sort(ns);
    const auto at = [&](const double q) { return ns[static_cast<size_t>(q * static_cast<double>(ns.size() - 1U))]; };
    const std::string tag = std::string(name) + "/latency/";
    put(tag + "p50", "ns", at(0.5));
    put(tag + "p95", "ns", at(0.95));
    put(tag + "p99", "ns", at(0.99));
    put(tag + "p99.9", "ns", at(0.999));
    double clock = 1e9;
    for (int i = 0; i < 1000; ++i) {
        clock = std::min(clock, since(Clock::now()) * 1e9);
    }
    put(tag + "clock", "ns", clock);
}

void scenario(const std::string& path, const Oracle& oracle, const std::string& tag)
{
    std::ifstream file(path);
    std::ostringstream body;
    body << file.rdbuf();
    double best = 1e9;
    double evals = 0.0;
    for (int i = 0; i < 3; ++i) {
        const auto begin = Clock::now();
        Sim s(body.str(), oracle);
        s.run(s.p->syntax.span);
        best = std::min(best, since(begin));
        evals = static_cast<double>(s.w->evals);
        if (best > 2.0) {
            break;
        }
    }
    put(tag + "/time", "ms", best * 1e3);
    put(tag + "/evals", "evaluations", evals);
}

}  // namespace

namespace arc::engine {

void* take(const size_t bytes) noexcept
{
    ++blocks;
    void* block = std::malloc(bytes == 0U ? 1U : bytes);
    if (block == nullptr) {
        panic("out of memory");
    }
    return block;
}
void give(void* block) noexcept
{
    std::free(block);
}
void panic(const char* why) noexcept
{
    std::fprintf(stderr, "%s\n", why);
    std::abort();
}

}  // namespace arc::engine

int main(int argc, char** argv)
{
    const std::string what = argc > 1 ? argv[1] : "";
    const u32 n = argc > 2 ? static_cast<u32>(std::strtoul(argv[2], nullptr, 10)) : 1000U;
    const u32 threads = argc > 3 && what != "scenario" ? std::max(1U, static_cast<u32>(std::strtoul(argv[3], nullptr, 10))) : 1U;
    if (what == "timers") {
        scale("timers", timers, n, {}, threads);
    } else if (what == "cohort") {
        scale("cohort", cohort, n, {}, threads);
    } else if (what == "split") {
        scale("split", cohort, n, {.split = true});
    } else if (what == "rooms") {
        scale("rooms", rooms, n, {}, threads);
    } else if (what == "eager") {
        scale("eager", tanks, n, {.eager = true});
    } else if (what == "tanks") {
        scale("tanks", tanks, n, {}, threads);
    } else if (what == "ring") {
        scale("ring", ring, n, {}, threads);
    } else if (what == "mesh") {
        scale("mesh", mesh, n, {}, threads);
    } else if (what == "hub") {
        scale("hub", hub, n, {}, threads);
    } else if (what == "plant") {
        scale("plant", plant, n, {}, threads);
    } else if (what == "latency") {
        latency("timers", timers(10000U));
        latency("rooms", rooms(1000U));
    } else if (what == "scenario" && argc > 3) {
        const std::string path = argv[2];
        const std::string mode = argv[3];
        const auto stem = path.substr(path.rfind('/') + 1U);
        scenario(path, {.eager = mode == "eager", .solver = mode == "rk45" ? 1U : none}, stem + "/" + mode);
    } else {
        std::fprintf(stderr, "usage: scale_bench timers|cohort|split|rooms|tanks|eager|plant|ring|mesh|hub N [THREADS] | latency | scenario FILE auto|rk45|eager\n");
        return 2;
    }
    return 0;
}
