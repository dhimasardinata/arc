// Engine verification. Three kinds of evidence, strongest first:
//   1. answers known independently (analysis, libm, hand computation)
//   2. agreement with slower reference implementations
//   3. invariants: replay, snapshot and observation change nothing
// plus hostile input, which must fail cleanly. Run one group with its name.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "../src/crew.hpp"
#include "arc/engine/describe.hpp"

using namespace arc::engine;

namespace {

int failures = 0;
int checks = 0;

void check(const bool good, const std::string& what)
{
    ++checks;
    if (!good) {
        ++failures;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

void close_to(const double got, const double want, const double slack, const std::string& what)
{
    check(std::fabs(got - want) <= slack, what + ": got " + std::to_string(got) + ", want " + std::to_string(want) + " +- " + std::to_string(slack));
}

Str view(const std::string& s)
{
    return Str{s.data(), static_cast<u32>(s.size())};
}

std::string text(const Text& t)
{
    return {t.buf.ptr == nullptr ? "" : t.buf.ptr, t.buf.len};
}

struct Sim {
    Program p{};
    std::unique_ptr<World> w{};

    explicit Sim(const std::string& source, const u64 seed = 1U, const Oracle& oracle = {}, const Limits& limits = {})
    {
        if (!compile(p, view(source))) {
            check(false, "scenario should compile: " + text(p.syntax.fault.text) + "\n" + source);
            return;
        }
        w = std::make_unique<World>(p, seed, limits, oracle);
    }
    Status run(const double until)
    {
        Status s{};
        do {
            s = w->run(nanos(until));
            w->rows.clear();
        } while (s == Status::drain);
        return s;
    }
    double get(const std::string& name)
    {
        u32 symbol = 0U;
        u32 item = 0U;
        check(w->resolve(view(name), symbol, item), "no value named " + name);
        return w->peek(symbol, item);
    }
};

std::string slurp(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    std::ostringstream out;
    out << file.rdbuf();
    return out.str();
}

// ---- 1. known answers ----------------------------------------------------

double ulps(const double got, const double want)
{
    if (got == want) {
        return 0.0;
    }
    return std::fabs(got - want) / (std::nextafter(std::fabs(want), std::numeric_limits<double>::infinity()) - std::fabs(want));
}

void test_math()
{
    struct Row {
        const char* name;
        double low;
        double high;
        double limit;  // ulp
        double (*mine)(double);
        double (*libm)(double);
    };
    const Row rows[] = {
        {"exp", -700.0, 700.0, 1.5, [](double x) { return math::exp(x); }, [](double x) { return std::exp(x); }},
        {"expm1", -0.34, 0.34, 2.0, [](double x) { return math::expm1(x); }, [](double x) { return std::expm1(x); }},
        {"log", 1e-300, 1e6, 1.5, [](double x) { return math::log(x); }, [](double x) { return std::log(x); }},
        {"log near 1", 0.9, 1.1, 1.5, [](double x) { return math::log(x); }, [](double x) { return std::log(x); }},
        {"sin", -0.78, 0.78, 1.5, [](double x) { return math::sin(x); }, [](double x) { return std::sin(x); }},
        {"cos", -0.78, 0.78, 1.5, [](double x) { return math::cos(x); }, [](double x) { return std::cos(x); }},
        {"tanh", -3.0, 3.0, 6.0, [](double x) { return math::tanh(x); }, [](double x) { return std::tanh(x); }},
    };
    for (const auto& row : rows) {
        double worst = 0.0;
        for (u32 i = 0U; i < 200000U; ++i) {
            const double x = row.low + (row.high - row.low) * random::unit(1U, 2U, i);
            worst = std::max(worst, ulps(row.mine(x), row.libm(x)));
        }
        std::printf("  %-10s on [%g, %g]: worst %.2f ulp against libm\n", row.name, row.low, row.high, worst);
        check(worst <= row.limit, std::string(row.name) + " accuracy");
    }
    double worst = 0.0;
    for (u32 i = 0U; i < 200000U; ++i) {
        const double x = 2e5 * (random::unit(1U, 3U, i) - 0.5);
        worst = std::max({worst, std::fabs(math::sin(x) - std::sin(x)), std::fabs(math::cos(x) - std::cos(x))});
    }
    std::printf("  sin, cos   on [-1e5, 1e5]: worst absolute error %.2g\n", worst);
    check(worst < 4e-16 * 4.0, "sin/cos argument reduction");
    check(math::exp(1000.0) == math::inf && math::exp(-1000.0) == 0.0, "exp limits");
    check(std::isnan(math::log(-1.0)) && math::log(0.0) == -math::inf, "log limits");
    check(math::floor(-0.5) == -1.0 && math::floor(2.0) == 2.0 && math::round(-2.5) == -3.0 && math::round(2.5) == 3.0, "floor and round");
    check(math::mod(-1.0, 24.0) == 23.0 && math::pow(2.0, 10.0) == 1024.0 && math::pow(2.0, -1.0) == 0.5, "mod and pow");
    close_to(math::probit(0.975), 1.959963984540054, 1e-14, "probit(0.975)");
    close_to(math::probit(1e-10), -6.361340902404056, 1e-12, "probit tail");
}

void test_random()
{
    const u32 n = 1000000U;
    double sum = 0.0;
    double square = 0.0;
    double quartic = 0.0;
    u32 bin[64]{};
    for (u32 i = 0U; i < n; ++i) {
        const double u = random::unit(5U, 6U, i);
        ++bin[static_cast<u32>(u * 64.0)];
        const double z = math::probit(u);
        sum += z;
        square += z * z;
        quartic += z * z * z * z;
    }
    close_to(sum / n, 0.0, 0.005, "normal mean");
    close_to(square / n, 1.0, 0.007, "normal variance");
    close_to(quartic / n, 3.0, 0.05, "normal fourth moment");
    double chi = 0.0;
    for (const u32 count : bin) {
        chi += (count - n / 64.0) * (count - n / 64.0) / (n / 64.0);
    }
    check(chi > 30.0 && chi < 110.0, "uniform chi-square over 64 bins: " + std::to_string(chi));
}

void test_units()
{
    const auto si = [](const std::string& s) {
        double value = 0.0;
        Dim dim{};
        check(parse_value(view(s), value, dim), "unit should parse: " + s);
        return value;
    };
    close_to(si("30 degC"), 303.15, 1e-12, "degC");
    close_to(si("1 kWh"), 3.6e6, 0.0, "kWh");
    close_to(si("5.5 W/m2/K"), 5.5, 0.0, "chained division");
    close_to(si("2 kJ/(kg*K)"), 2000.0, 1e-9, "brackets");
    close_to(si("9.6 kbps"), 9600.0, 1e-9, "kbps");
    close_to(si("32 B"), 256.0, 0.0, "bytes");
    close_to(si("-4 mA"), -0.004, 1e-18, "negative");
    close_to(si("60 rpm"), 2.0 * math::pi, 1e-14, "rpm");
    for (const char* bad : {"3 parsec", "3 m/", "3 m^", "x", "", "3 m m", "1e999"}) {
        double value = 0.0;
        Dim dim{};
        check(!parse_value(Str{bad}, value, dim), std::string("unit should be refused: ") + bad);
    }
    for (const char* name : {"W", "J/K", "m3/s", "ohm", "V", "bps", "Pa"}) {
        Unit unit{};
        Text shown{};
        check(parse_unit(Str{name}, unit), name);
        put_dim(shown, unit.dim);
        check(text(shown) == name, std::string("unit prints as itself: ") + name);
    }
}

void test_analytic()
{
    // First-order lag, against the exponential, for each solver.
    for (const char* solver : {"auto", "rk45 tol 1e-10", "rk4 step 0.1 s"}) {
        Sim s(std::string("run 10 s\nsolver ") + solver + "\nstate x = 1 rate -x / 2 s\n");
        s.run(7.0);
        close_to(s.get("x"), std::exp(-3.5), solver[2] == '4' ? 1e-8 : 1e-9, std::string("decay with ") + solver);
    }
    // Harmonic oscillator: phase and energy after 1000 rad.
    {
        Sim s("run 1000 s\nsolver rk45 tol 1e-11 step 1 s\nstate x = 1 m rate v\nstate v = 0 m/s rate -x / 1 s2\n");
        s.run(1000.0);
        const double x = s.get("x");
        const double v = s.get("v");
        close_to(x, std::cos(1000.0), 1e-6, "oscillator position");
        close_to(x * x + v * v, 1.0, 1e-6, "oscillator energy");
    }
    // Forced, time-dependent rate: x' = cos t.
    {
        Sim s("run 100 s\nsolver rk45 tol 1e-10 step 1 s\nstate x = 0 rate cos(time / 1 s) / 1 s\n");
        s.run(50.0);
        close_to(s.get("x"), std::sin(50.0), 1e-8, "time-dependent rate");
    }
    // Falling ball: impact instants are geometric in the restitution factor.
    {
        Sim s(R"(run 20 s
solver rk45 tol 1e-10 step 50 ms
state h = 10 m rate v
state v = 0 m/s rate -9.81 m/s2
var hits = 0
var first = 0 s
var third = 0 s
when h <= 0 m and v < 0 m/s {
    v = -0.8 * v
    hits += 1
    if hits == 1 { first = time }
    if hits == 3 { third = time }
}
)");
        s.run(7.0);
        const double fall = std::sqrt(2.0 * 10.0 / 9.81);
        close_to(s.get("first"), fall, 3e-9, "first impact instant");
        close_to(s.get("third"), fall * (1.0 + 2.0 * 0.8 + 2.0 * 0.64), 1e-7, "third impact instant");
    }
    // A condition on the clock alone fires to the nanosecond.
    {
        Sim s("run 1 h\nvar at_ = 0 s\nwhen time > 1234.5 s { at_ = time }\n");
        s.run(3600.0);
        close_to(s.get("at_"), 1234.5, 2e-9, "clock condition");
    }
    // Conservation: heat leaving one body enters the other.
    {
        Sim s(R"(run 1 h
solver rk45 tol 1e-9 step 10 s
let flow = 5 W/K * (a - b)
state a = 90 degC rate -flow / 800 J/K
state b = 10 degC rate flow / 200 J/K
)");
        s.run(3600.0);
        close_to(800.0 * s.get("a") + 200.0 * s.get("b"), 800.0 * 363.15 + 200.0 * 283.15, 1e-4, "energy balance");
        close_to(s.get("a"), 347.15, 1e-5, "equilibrium temperature");
    }
    // A jump in a rate must not stall or bias the adaptive solver.
    {
        Sim s("run 1 h\nsolver rk45 tol 1e-8 step 60 s\nstate x = 0 s rate 1\nstate y = 0 s rate x > 1000.3 s ? 1 : 0\n");
        s.run(3600.0);
        close_to(s.get("y"), 3600.0 - 1000.3, 1e-4, "integral across a jump");
    }
    // Handlers with many live registers that read a state mid-expression.
    {
        std::string sum = "x";
        for (int i = 1; i < 40; ++i) {
            sum = std::to_string(i) + " * k + (" + sum + ")";
        }
        Sim s("run 10 s\nsolver rk45 tol 1e-11 step 1 s\nparam k = 1\nstate x = 1 rate -x / 2 s\nstate y = 0 rate x / 1 s\nvar got = 0\nat 3 s { got = " + sum + " }\n");
        s.run(10.0);
        close_to(s.get("got"), 780.0 + std::exp(-1.5), 1e-8, "register windows do not overlap");
    }
}

void test_convergence()
{
    const auto error = [](const double step) {
        std::ostringstream src;
        src << "run 10 s\nsolver rk4 step " << step << " s\nstate x = 1 rate v\nstate v = 0 1/s rate -x / 1 s2\n";
        std::string fixed = src.str();
        fixed.replace(fixed.find("0 1/s"), 5, "0 Hz ");
        Sim s(fixed);
        s.run(8.0);
        return std::fabs(s.get("x") - std::cos(8.0));
    };
    const double order = std::log2(error(0.1) / error(0.05));
    std::printf("  rk4 observed order %.2f\n", order);
    close_to(order, 4.0, 0.25, "rk4 convergence order");
    double last = 1.0;
    for (const char* tol : {"1e-4", "1e-6", "1e-8", "1e-10"}) {
        Sim s(std::string("run 10 s\nsolver rk45 tol ") + tol + " step 10 s\nstate x = 1 rate v\nstate v = 0 Hz rate -x / 1 s2\n");
        s.run(8.0);
        const double e = std::fabs(s.get("x") - std::cos(8.0));
        std::printf("  rk45 tol %s: error %.2g\n", tol, e);
        check(e < last && e < 10.0 * std::atof(tol), std::string("rk45 error follows tolerance ") + tol);
        last = e;
    }
}

void test_links()
{
    // Serialisation, latency and FIFO order, by hand: 125 B at 1 kbps is 1 s.
    Sim s(R"(run 60 s
link wire { rate 1 kbps; latency 250 ms; queue 2 }
var got = 0
var at_ = 0 s
var count_ = 0
at 1 s { send wire 125 B { got = 1, at_ = time }
         send wire 125 B { got = 2, at_ = time }
         send wire 125 B { got = 3, at_ = time }
         send wire 125 B { got = 4, at_ = time } }
on got { count_ += 1 }
)");
    s.run(2.2);
    check(s.get("got") == 0.0, "nothing arrives before airtime plus latency");
    s.run(2.25);
    check(s.get("got") == 1.0, "first message arrives on time");
    s.run(4.3);
    check(s.get("got") == 3.0 && s.get("count_") == 3.0, "three of four fit the queue, in order");
    u32 symbol = 0U;
    u32 item = 0U;
    check(s.w->resolve("wire", symbol, item), "link resolves");
    const u32 base = s.w->slot_of(symbol, 0U);
    check(s.w->v[base + stat_sent] == 4.0 && s.w->v[base + stat_dropped] == 1.0 && s.w->v[base + stat_arrived] == 3.0, "link counters");
    close_to(s.w->v[base + stat_airtime], 3.0, 1e-9, "airtime");

    // M/M/1 queue: mean time in system is 1 / (mu - lambda).
    Sim q(R"(run 200000 s
link server { rate 1 bps }
var done = 0 s
var total = 0 s
var served = 0
var born = 0 s
var arrival = 0 s
every exponential(2 s) { send server (exponential(1) * 1 bit) { done = time } }
on done { total += time - done; served += 1 }
)");
    q.run(200000.0);
    close_to(q.get("total") / q.get("served"), 2.0, 0.06, "M/M/1 mean sojourn time");

    // Loss with retries: p^(r+1) of messages are finally lost.
    Sim l("run 100000 s\nlink air { loss 30 %; retry 1; timeout 10 ms }\nvar x = 0\nevery 1 s { send air { x = 1 } }\n");
    l.run(99999.0);
    check(l.w->resolve("air", symbol, item), "link resolves");
    close_to(l.w->v[l.w->slot_of(symbol, 0U) + stat_lost] / 100000.0, 0.09, 0.004, "residual loss after one retry");
}

void test_order()
{
    // Work caused at an instant runs after everything already due at it, and
    // declaration order breaks ties.
    Sim s(R"(run 10 s
var trail = 0
var flag = 0
link now { }
var ping = 0
every 1 s { trail = trail * 10 + 1; flag = 1; send now { ping = ping + 1 } }
when flag == 1 { trail = trail * 10 + 3; flag = 0 }
every 1 s { trail = trail * 10 + 2 }
on ping { trail = trail * 10 + 4 }
)");
    s.run(0.0);
    check(s.get("trail") == 1234.0, "superdense order: " + std::to_string(s.get("trail")));

    Sim loop("run 1 s\nvar a = 0\nvar b = 0\nwhen a > b { b = a + 1 }\nwhen b > a { a = b + 1 }\nat 0.5 s { a = 1 }\n");
    check(loop.run(1.0) == Status::failed && text(loop.w->why).find("without time passing") != std::string::npos, "a causal loop is reported, not spun");
    close_to(seconds(loop.w->core.now), 0.5, 1e-12, "causal loop instant");
}

// ---- 2 and 3. references and invariants ------------------------------------

template <typename Queue>
std::vector<u64> drain(const u64 seed)
{
    Queue queue{};
    std::vector<u64> out;
    u64 draw = 0U;
    const auto next = [&](const u64 range) { return random::fold(seed, ++draw) % range; };
    i64 now = 0;
    for (u32 i = 0U; i < 4000U; ++i) {
        if (queue.size() == 0U || next(5U) < 3U) {
            queue.push(Event{.time = now + static_cast<i64>(next(4U)), .rank = rank(0U, static_cast<u32>(next(3U)), static_cast<u32>(next(4U))), .seq = i});
        } else {
            const Event e = queue.top();
            queue.pop();
            now = e.time;
            out.push_back(random::fold(random::fold(static_cast<u64>(e.time), e.rank), e.seq));
        }
    }
    return out;
}

void test_queue()
{
    for (u64 seed = 0U; seed < 60U; ++seed) {
        const auto want = drain<ScanQueue>(seed);
        check(drain<Heap<4>>(seed) == want && drain<Heap<2>>(seed) == want, "heap matches the linear-scan queue, seed " + std::to_string(seed));
    }
}

// Builds a random but valid scenario covering most language features.
std::string invent(const u64 seed)
{
    u64 draw = 0U;
    const auto pick = [&](const u32 n) { return static_cast<u32>(random::fold(seed, ++draw) % n); };
    std::ostringstream s;
    const u32 count = 1U + pick(7U);
    s << "run 60 s\nrecord every " << 1 + pick(9U) << " s\nsolver " << (pick(2U) ? "auto" : "rk45") << " tol 1e-6 step " << 1 + pick(20U) << " s\n";
    s << "param gain = " << 1 + pick(5U) << "\nvar shared = 0\nvar hits = 0\n";
    s << "link bus { rate " << 20 + pick(400U) << " bps; latency " << pick(3U) * 50 << " ms; jitter " << pick(2U) * 300 << " ms; loss " << pick(40U) << " %; queue " << 1 + pick(6U) << "; retry " << pick(3U) << " }\n";
    s << "part Cell {\n  in feed = 0\n  param tau = (2 + " << pick(6U) << " + index) * 1 s\n  param size = uniform(0.5, 2)\n";
    s << "  state x = " << pick(4U) << " rate (feed + u * size - x) / tau\n";
    const bool pair = pick(2U) != 0U;
    if (pair) {
        s << "  state y = 1 rate (x - y * abs(y)) / 3 s\n";
    }
    s << "  var u = 1\n  var heard = 0\n  fault dead at " << 5 + pick(20U) << " s + index * 4 s for 8 s\n";
    s << "  every " << 1 + pick(4U) << " s" << (pick(2U) ? " phase index * 0.25 s" : "") << " {\n";
    s << "    if not dead { u = clamp(gain - x + normal(0, 0.2), -3, 3) } else { u = 0 }\n    shared += 0.01 * u\n";
    s << "    send bus 4 B { cell[" << (pick(2U) ? "mod(index + 1, count(cell))" : "index") << "].heard = x, shared = shared * 0.99 }\n  }\n";
    s << "  on heard { u += 0.1 * heard }\n";
    s << "  when x > " << 1 + pick(3U) << " { hits += 1; x = x * 0.5 }\n";
    if (pair) {
        s << "  when y < 0.3 or dead { hits += 1 }\n";
    }
    s << "}\n";
    s << "use cell[" << count << "] = Cell(" << (pick(2U) ? "feed = index > 0 ? 0.3 * cell[index - 1].x : sin(time / 9 s)" : "feed = 0.1 * shared") << ")\n";
    s << "use solo = Cell(feed = mean(cell.x))\n";
    s << "when sum(cell.x) > " << 2 + pick(6U) << " { hits += 1 }\nat " << 50 + pick(50U) << " s { gain = 2 }\n";
    s << "measure top = max(max(cell.x))\n";
    std::string out = s.str();
    const auto at = out.find("at ", out.find("when sum"));
    out.erase(at, out.find('\n', at) - at);  // `gain` is a parameter: change it by poke
    // `cell` and `solo` share a part; its internal sends need the array.
    return out;
}

// Shard `part` of `parts`, so the slowest group can use every core.
void test_equivalence(const u64 part, const u64 parts)
{
    for (u64 seed = 1U + part; seed <= 120U; seed += parts) {
        const std::string source = invent(seed);
        const auto poke = [](Sim& s) {
            u32 symbol = 0U;
            u32 item = 0U;
            check(s.w->resolve("gain", symbol, item) && s.w->poke(symbol, item, 2.5, nanos(27.125)), "poke a parameter");
        };
        const auto whole = [&](const Oracle& oracle, const bool record) {
            Sim s(source, seed, oracle);
            if (!s.w) {
                return u64{0U};
            }
            s.w->recording = record;
            poke(s);
            check(s.run(60.0) == Status::ok, "random scenario runs: " + text(s.w->why) + "\n" + source);
            return s.w->hash();
        };
        const u64 want = whole({}, true);
        if (failures > 3) {
            return;
        }
        const std::string tag = " (random scenario " + std::to_string(seed) + ")";
        check(whole({}, false) == want, "recording changes nothing" + tag);
        check(whole({.scan = true}, false) == want, "linear-scan queue agrees" + tag);
        check(whole({.split = true}, false) == want, "per-element events agree" + tag);
        Sim s(source, seed);
        poke(s);
        u64 draw = 0U;
        double now = 0.0;
        Vec<u8> image{};
        while (now < 60.0) {
            now = std::min(60.0, now + 12.0 * random::unit(seed, 99U, ++draw));
            s.w->save(image);
            s.run(std::min(60.0, now + 11.0));
            check(s.w->restore(image.ptr, image.len), "snapshot restores" + tag);
            static_cast<void>(s.get("solo.x"));
            s.run(now);
            for (u32 i = 0U; i < s.p.expects.len; ++i) {
                static_cast<void>(s.w->expect(i));
            }
        }
        check(s.w->hash() == want, "interrupted, rewound and inspected run agrees" + tag);
    }
}

// Builds a scenario with an array large enough to be split into lanes, with a
// random choice of everything that could tie its elements together.
std::string invent_wide(const u64 seed)
{
    u64 draw = 1000U;
    const auto pick = [&](const u32 n) { return static_cast<u32>(random::fold(seed, ++draw) % n); };
    const auto often = [&](const u32 percent) { return pick(100U) < percent; };
    std::ostringstream s;
    const u32 count = 8U + pick(42U);
    s << "run 60 s\nrecord every " << 1 + pick(9U) << " s\nsolver " << (often(50U) ? "auto" : "rk45") << " tol 1e-4 step " << 1 + pick(20U) << " s\n";
    s << "param gain = 2\nparam rest = 3 s\nvar mode = 1\nvar hits = 0\nvar total = 0\n";
    const u32 chain = often(40U) ? 2U + pick(4U) : 0U;
    const bool picks = often(8U);
    s << "part Cell {\n  param tau = (2 + mod(index, 7)) * 1 s\n  param size = uniform(0.5, 2)\n  var u = 1\n  var heard = 0\n  var trips = 0\n  fault dead at " << 3 + pick(9U) << " s + mod(index, 11) * 3 s for 5 s\n";
    s << "  link bus { rate " << 100 + pick(400U) << " bps; latency " << pick(3U) * 50 << " ms; jitter " << pick(2U) * 300 << " ms; loss " << pick(40U) << " %; queue " << 1 + pick(6U) << "; retry " << pick(3U) << " }\n";
    s << "  state x = " << pick(3U) << " rate (" << (often(50U) ? "mode * " : "") << "u * size - x";
    if (chain != 0U) {
        s << " + (mod(index, " << chain << ") > 0 ? 0.3 * cell[max(index - 1, 0)]." << (often(50U) ? "x" : "u") << " : 0)";
    }
    s << ") / tau\n";
    const bool pair = often(40U);
    if (pair) {
        s << "  state y = 1 rate (x - y * abs(y)) / 3 s\n";
    }
    const char* const waits[] = {"2 s", "rest", "1 s + 0.37 s * mod(index, 5)", "exponential(2 s)"};
    s << "  every " << waits[pick(4U)] << (often(30U) ? " phase index * 10 ms" : "") << " {\n    if not dead { u = clamp(gain - x + normal(0, 0.2), -3, 3) } else { u = 0 }\n";
    if (picks) {
        s << "    u += 0.01 * cell[mod(index + 3, count(cell))].trips\n";
    }
    if (often(70U)) {
        s << "    send bus 4 B { heard = x }\n";
    }
    s << "  }\n  on heard { u += 0.1 * heard }\n  when x > " << 1 + pick(3U) << " { trips += 1; x = x * 0.5";
    s << (often(40U) ? "; log \"trip\", x" : "") << (often(8U) ? "; hits += 1" : "") << " }\n";
    if (pair || often(40U)) {
        s << "  when " << (pair ? "y < 0.3 or " : "") << "dead { trips += 1 }\n";
    }
    if (often(10U)) {
        s << "  every 11 s { total += u }\n";
    }
    s << "}\nuse cell[" << count << "] = Cell()\n";
    if (often(40U)) {
        s << "part Watch {\n  in level\n  var seen = 0\n  when level > 1.2 { seen += 1 }\n  when level < 0.8 { seen += 0.5 }\n}\nuse watch[" << count << "] = Watch(level = cell[index]." << (often(50U) ? "x" : "u") << ")\n";
    }
    if (often(60U)) {
        s << "every 7.3 s { mode = 2 - mode * 0.5 }\n";
    }
    if (often(40U)) {
        s << "every 5 s { total += sum(cell.u); cell[3].u = 1.5; cell[5].x = cell[4].x }\n";
    }
    if (often(10U)) {
        s << "when mean(cell.x) > 1.1 { hits += 1 }\n";
    }
    if (often(10U)) {
        s << "when sum(cell.trips) > 20 { hits += 1 }\n";
    }
    s << "measure top = max(max(cell.x))\nmeasure middle = mean(mean(cell.x))\nmeasure trips = final(sum(cell.trips))\n";
    return s.str();
}

// Elements that write to each other. Times are round on purpose: many messages
// then arrive at the same nanosecond, and only the exact order gives the same sums.
std::string invent_mail(const u64 seed)
{
    u64 draw = 5000U;
    const auto pick = [&](const u32 n) { return static_cast<u32>(random::fold(seed, ++draw) % n); };
    const auto often = [&](const u32 percent) { return pick(100U) < percent; };
    std::ostringstream s;
    const u32 count = 12U + pick(50U);
    const bool two = often(40U);
    const u32 other = two ? 8U + pick(40U) : count;
    const char* const jumps[] = {"index + 1", "index + 5", "index * 7 + 3", "index + floor(uniform(0, 9))", "floor(index / 2)"};
    const auto who = [&](const std::string& part, const u32 n) { return part + "[mod(" + jumps[pick(5U)] + ", " + std::to_string(n) + ")]"; };
    s << "run 60 s\nrecord every " << 1 + pick(9U) << " s\nsolver auto tol 1e-4 step 5 s\nparam gain = 2\nparam lag = " << (often(20U) ? 0U : 50U * pick(6U)) << " ms\nvar mode = 1\nvar total = 0\nvar news = 0\nvar ticks = 0\n";
    const auto link = [&](const char* name) {
        s << "  link " << name << " { ";
        s << (often(70U) ? "rate 320 bps; " : often(50U) ? "rate (100 + 20 * mod(index, 5)) * 1 bps; "
                                                         : "");
        s << "latency " << (often(50U) ? "lag" : often(50U) ? "100 ms * (1 + mod(index, 3))"
                                : often(50U)                ? "mode * 100 ms"
                                                            : "0 ms");
        s << (often(30U) ? "; jitter 200 ms" : "") << (often(40U) ? "; loss 25 %; retry 1" : "") << (often(30U) ? "; queue 2" : "") << " }\n";
    };
    bool told = false;
    const std::string far = two ? "peer" : "cell";
    s << "part Cell {\n  var u = 1\n  var heard = 0\n  var note = 0\n  var seen = 0\n";
    link("bus");
    link("relay");
    s << "  state x = 1 rate (u - x) / " << 1 + pick(5U) << " s\n";
    if (often(60U)) {
        s << "  when x > 1.2 { seen += 1; x = 0.5" << (often(50U) ? "; log \"high\", x" : "") << " }\n";
    }
    const char* const waits[] = {"1 s", "500 ms + 100 ms * mod(index, 4)", "exponential(1 s)", "2 s"};
    if (often(40U)) {
        s << "  link tell { rate 320 bps; latency 100 ms }\n  every 1 s { send tell 1 B { news = u } }\n"
          << (often(50U) ? "  when tell.arrived > 4 { seen += 1 }\n" : "") << (often(50U) ? "  every 130 ms { seen = mod(seen + tell.arrived / 10, 10) }\n" : "");
        told = true;
    }
    s << "  every " << waits[pick(4U)] << (often(40U) ? " phase 100 ms * mod(index, 3)" : "") << " {\n    u = 1 + mod(u * 1.7 + index * 0.1, 1.5)\n";
    s << "    send bus " << 1 + pick(4U) << " B { " << who("cell", count) << ".heard = u";
    if (often(50U)) {
        s << ", " << who(far, other) << ".heard = u * 2";
    }
    if (often(40U)) {
        s << ", note = u";
    }
    s << " }\n  }\n  on heard { seen = mod(seen * 1.3 + heard, 10)";
    if (often(60U)) {
        s << "; if heard > 1.5 { send relay 1 B { " << who(far, other) << ".heard = heard * 0.6 } }";
    }
    s << (often(40U) ? "; log \"heard\", heard" : "") << " }\n  when seen > 5 { u = u * 0.9" << (often(25U) ? " + ticks * 0.01" : "") << " }\n}\nuse cell[" << count << "] = Cell()\n";
    if (two) {
        s << "part Peer {\n  var heard = 0\n  var seen = 0\n  link up { rate 640 bps; latency 100 ms }\n  on heard { seen = mod(seen * 1.7 + heard, 10)" << (often(60U) ? "; send up 1 B { " + who("cell", count) + ".heard = heard * 0.7 }" : std::string()) << " }\n";
        s << (often(50U) ? "  every 1 s { send up 2 B { " + who("cell", count) + ".heard = seen } }\n" : "") << "}\nuse peer[" << other << "] = Peer()\n";
    }
    if (often(40U)) {
        s << "on news { total = mod(total * 1.1 + news" << (told && often(50U) ? " + cell[mod(floor(news * 31), 12)].tell.arrived" : "") << ", 100)" << (often(50U) ? "; cell[mod(floor(total), " + std::to_string(count) + ")].u = 1.2" : "") << (often(50U) ? "; log \"news\", total" : "") << " }\n";
    }
    // Things of the top level that the elements may or may not notice.
    if (often(60U)) {
        s << "state level = 0 rate (ticks - level) / 2 s\nevery 300 ms { ticks = mod(ticks + 1, 7)" << (often(40U) ? "; log \"tick\", level" : "") << (often(30U) ? "; total += level" : "") << " }\n";
        s << "var highs = 0\nwhen level > 3 { highs += 1" << (often(30U) ? "; mode = 2" : "") << (often(30U) ? "; cell[2].u = 1.1" : "") << " }\n";
        if (often(30U)) {
            s << "fault slow at 5 s for 7 s\nevery 700 ms { if slow { ticks = 0 } }\n";
        }
    }
    if (often(40U)) {
        s << "link down { rate 1 kbps; latency 100 ms }\nevery 1 s { send down 4 B { cell[" << pick(count) << "].heard = 3, cell[" << pick(count) << "].note = mode } }\n";
    }
    if (often(50U)) {
        s << "every 4 s { mode = 3 - mode; total += sum(cell.seen); cell[3].u = 1.5 }\n";
    }
    s << "measure top = max(max(cell.seen))\nmeasure end = final(sum(cell.seen))\nmeasure sent = final(sum(cell.bus.sent))\nmeasure got = final(sum(cell.bus.arrived))\n";
    return s.str();
}

// Everything a run lets out, with event numbers replaced by what they refer to.
struct Seen {
    u64 hash{};
    std::vector<u64> rows{};
    std::vector<std::string> notes{};

    // Names the first difference, or nothing.
    [[nodiscard]] std::string differs(const Seen& want) const
    {
        for (size_t i = 0U; i < std::max(notes.size(), want.notes.size()); ++i) {
            const std::string a = i < notes.size() ? notes[i] : "nothing";
            const std::string b = i < want.notes.size() ? want.notes[i] : "nothing";
            if (a != b) {
                return "note " + std::to_string(i) + " is " + a + ", want " + b;
            }
        }
        return rows != want.rows ? "rows differ" : hash != want.hash ? "state differs"
                                                                     : "";
    }
};

void test_lanes(const u64 part, const u64 parts, std::string (*make)(u64))
{
    u32 wide = 0U;
    u32 all = 0U;
    Pool pool{3U};
    for (u64 seed = 1U + part; seed <= 120U && failures == 0U; seed += parts) {
        const std::string source = make(seed);
        const auto poke = [](Sim& s) {
            u32 symbol = 0U;
            u32 item = 0U;
            check(s.w->resolve("gain", symbol, item) && s.w->poke(symbol, item, 2.5, nanos(13.125)), "poke a parameter");
            check(s.w->resolve("cell[6].u", symbol, item) && s.w->poke(symbol, item, 0.7, nanos(17.0)), "poke an element");
            if (s.w->resolve("lag", symbol, item)) {
                check(s.w->poke(symbol, item, 0.003, nanos(13.5)), "poke a delay");
            }
        };
        const auto look = [&](World& w, const bool rows) {
            Seen out{.hash = w.hash()};
            for (const double x : w.rows) {
                out.rows.push_back(bits(x));
            }
            std::map<u32, std::string> runs;
            for (const auto& n : w.notes) {
                const std::string where = std::to_string(n.time) + "/" + std::to_string(n.unit) + "/" + std::to_string(n.item);
                runs.emplace(n.id, where);
                const auto cause = runs.find(n.cause);
                out.notes.push_back(where + "/" + std::to_string(static_cast<u32>(n.mark)) + "/" + std::to_string(n.ref) + "/" + std::to_string(bits(n.value)) + " by " + (cause == runs.end() ? "-" : cause->second));
            }
            if (!rows) {
                out.rows.clear();
                out.notes.clear();
            }
            return out;
        };
        const auto whole = [&](const Oracle& oracle, const bool threads, const u64 budget, const bool rows) {
            Sim s(source, seed, oracle, Limits{.notes = 1U << 20U});
            if (!s.w) {
                return Seen{};
            }
            s.w->chatty = true;
            s.w->crew = threads ? pool.crew() : Crew{};
            poke(s);
            Status status = Status::budget;
            while (status == Status::budget) {
                status = s.w->run(nanos(30.0), budget);
                check(!s.w->torn, "no message is left half delivered");
            }
            check(status == Status::ok, "wide scenario runs: " + text(s.w->why) + "\n" + source);
            if (oracle.lanes == 200U) {
                ++all;
                wide += s.w->side_count != 0U && (make != invent_mail || (!s.w->parts.hops.empty() && s.w->ahead > 0 && s.w->ahead != Lane::never())) ? 1U : 0U;
            }
            return look(*s.w, rows);
        };
        const Seen want = whole({.lanes = 1U}, false, ~u64{0U}, true);
        const std::string tag = " (wide scenario " + std::to_string(seed) + ")\n" + source;
        const auto same = [&](const Seen& got, const std::string& what) {
            const std::string how = got.differs(want);
            check(how.empty(), what + ": " + how + tag);
        };
        same(whole({.lanes = 200U}, false, ~u64{0U}, true), "many lanes change nothing");
        same(whole({.lanes = 3U}, true, ~u64{0U}, true), "threads change nothing");
        same(whole({.lanes = 30U}, false, 7U, true), "lanes in small steps change nothing");
        check(whole({.split = true, .lanes = 9U}, false, ~u64{0U}, false).hash == want.hash, "per-element events agree" + tag);
        Sim s(source, seed, {.lanes = 40U});
        s.w->crew = pool.crew();
        poke(s);
        Sim easy(source, seed, {.lanes = 40U});
        poke(easy);
        while (easy.w->stroll(nanos(30.0), 50U) == Status::budget) {
        }
        check(easy.w->hash() == want.hash, "strolling changes nothing" + tag);
        u64 draw = 0U;
        double now = 0.0;
        Vec<u8> image{};
        while (now < 30.0) {
            now = std::min(30.0, now + 15.0 * random::unit(seed, 99U, ++draw));
            s.w->save(image);
            s.run(std::min(30.0, now + 11.0));
            check(s.w->restore(image.ptr, image.len), "snapshot restores" + tag);
            static_cast<void>(s.get("cell[7].x"));
            s.run(now);
        }
        check(s.w->hash() == want.hash, "interrupted, rewound and inspected lanes agree" + tag);
    }
    std::printf("  %u of %u scenarios ran in lanes\n", wide, all);
    check(all < 10U || wide * 4U > all, "many of these scenarios fall apart into lanes: " + std::to_string(wide) + " of " + std::to_string(all));
}

// The compiler has a short way to the tables that say who reads what. It must
// lead to the same place as the long one.
void same_tables(const std::string& source, const std::string& name, u32& quick)
{
    Program one{};
    Program two{};
    two.syntax.limits.plain = true;
    const Str text_of{source.data(), static_cast<u32>(source.size())};
    const bool good = compile(one, text_of);
    check(compile(two, text_of) == good && text(one.syntax.fault.text) == text(two.syntax.fault.text), name + ": the same verdict");
    if (!good) {
        return;
    }
    check(!two.shortcut, name + ": the long way");
    const auto same = [](const Vec<u32>& a, const Vec<u32>& b) { return a.len == b.len && std::equal(a.begin(), a.end(), b.begin()); };
    bool tables = one.hash == two.hash && one.widest == two.widest && one.slots == two.slots && one.draws == two.draws && one.islands() == two.islands() && one.members.len == two.members.len && one.clusters.len == two.clusters.len;
    tables = tables && same(one.member_at, two.member_at) && same(one.watchers, two.watchers) && same(one.guard_home, two.guard_home) && same(one.island_guard_at, two.island_guard_at) && same(one.island_guards, two.island_guards);
    for (u32 i = 0U; tables && i < one.members.len; ++i) {
        tables = one.members[i].cluster == two.members[i].cluster && one.members[i].item == two.members[i].item;
    }
    for (u32 i = 0U; tables && i < one.clusters.len; ++i) {
        tables = one.clusters[i].base == two.clusters[i].base;
    }
    for (u32 slot = 0U; tables && slot < one.slots; ++slot) {
        tables = one.island(slot) == two.island(slot);
    }
    tables = tables && (one.watchers.empty() || same(one.watch_at, two.watch_at));
    check(tables, name + ": the same tables");
    quick += one.shortcut ? 1U : 0U;
}

// Arrays whose rates read a random mix of values, mostly their own.
std::string invent_rates(const u64 seed)
{
    u64 draw = 9000U;
    const auto pick = [&](const u32 n) { return static_cast<u32>(random::fold(seed, ++draw) % n); };
    std::string out = "run 1 s\nvar top = 1\nvar peak = 2\n";
    const u32 shared = pick(12U);  // one scenario in twelve has a state at the top
    if (shared == 0U) {
        out += "state level = 0 rate (top - level) / 1 s\n";
    }
    const u32 parts = 1U + pick(3U);
    for (u32 k = 0U; k < parts; ++k) {
        const std::string me = std::to_string(k);
        const u32 size = 1U + pick(6U);
        const u32 states = pick(5U);
        out += "part P" + me + " {\n  var u = index\n  param w = 2\n";
        for (u32 i = 0U; i < states; ++i) {
            const std::string x = "x" + std::to_string(i);
            out += "  state " + x + " = 0 rate (";
            for (u32 terms = 1U + pick(4U); terms != 0U; --terms) {
                const u32 kind = pick(40U);
                out += kind == 0U ? "a" + me + "[mod(index + 1, " + std::to_string(size) + ")].u" : kind == 1U ? "x0"
                    : kind == 2U && shared == 0U                                                               ? "level"
                    : kind < 12U                                                                               ? "u"
                    : kind < 20U                                                                               ? "top"
                    : kind < 26U                                                                               ? "peak"
                    : kind < 30U                                                                               ? "sin(time / 1 s)"
                                                                                                               : "w";
                out += " + ";
            }
            out += "1 - " + x + ") / 1 s\n";
        }
        out += "}\nuse a" + me + "[" + std::to_string(size) + "] = P" + me + "()\n";
    }
    return out;
}

void test_tables(const std::string& root)
{
    u32 quick = 0U;
    const std::pair<const char*, const char*> cases[] = {
        {"own", "run 1 s\npart T { var u = 1\nstate x = 0 rate (u - x) / 1 s\nstate y = 0 rate (u + u - y) / 2 s }\nuse t[5] = T()\n"},
        {"both of one element", "run 1 s\npart T { state x = 0 rate (y - x) / 1 s\nstate y = 1 rate (x - y) / 2 s }\nuse t[5] = T()\n"},
        {"one reads the other", "run 1 s\npart T { state x = 0 rate (1 - x) / 1 s\nstate y = 1 rate (x - y) / 2 s }\nuse t[5] = T()\n"},
        {"top value", "run 1 s\nvar u = 1\npart T { var w = 2\nstate x = 0 rate (u * w - x) / 1 s }\nuse t[5] = T()\nuse r[3] = T()\n"},
        {"top state", "run 1 s\nstate u = 1 rate (0 - u) / 1 s\npart T { state x = 0 rate (u - x) / 1 s }\nuse t[5] = T()\n"},
        {"alone at the top", "run 1 s\nvar w = 3\nstate u = 1 rate (w - u) / 1 s\npart T { state x = 0 rate (w - x) / 1 s }\nuse t[5] = T()\n"},
        {"neighbour", "run 1 s\npart T { state x = index rate (t[mod(index + 1, 5)].x - x) / 1 s }\nuse t[5] = T()\n"},
        {"neighbour's variable", "run 1 s\npart T { var u = index\nstate x = index rate (t[mod(index + 1, 5)].u - x) / 1 s }\nuse t[5] = T()\n"},
        {"sum", "run 1 s\npart T { var u = index }\nuse t[5] = T()\nstate x = 0 rate (sum(t.u) - x) / 1 s\n"},
        {"clock", "run 1 s\npart T { state x = 0 rate (sin(time / 1 s) - x) / 1 s }\nuse t[5] = T()\n"},
        {"watched", "run 1 s\npart T { var n = 0\nstate x = 0 rate (1 - x) / 1 s\nwhen x > 0.5 { n += 1 } }\nuse t[5] = T()\n"},
        {"nothing continuous", "run 1 s\npart T { var n = 0\nevery 1 s { n += 1 } }\nuse t[5] = T()\n"},
        {"only a condition", "run 1 s\npart T { var n = 0\nvar m = 0\nevery 1 s { n += 1 }\nwhen n > 0.5 { m += 1 } }\nuse t[5] = T()\n"},
    };
    for (const auto& [name, source] : cases) {
        Program p{};
        const std::string held = source;
        check(compile(p, Str{held.data(), static_cast<u32>(held.size())}), std::string(name) + " compiles: " + text(p.syntax.fault.text));
        same_tables(held, name, quick);
    }
    for (const char* name : {"greenhouse", "pcba", "iot", "motor", "rack"}) {
        same_tables(slurp(root + "/scenarios/" + name + ".arc"), name, quick);
    }
    for (u64 seed = 1U; seed <= 150U; ++seed) {
        same_tables(invent(seed), "invented " + std::to_string(seed), quick);
        same_tables(invent_wide(seed), "wide " + std::to_string(seed), quick);
        same_tables(invent_mail(seed), "mail " + std::to_string(seed), quick);
    }
    for (u64 seed = 1U; seed <= 600U; ++seed) {
        same_tables(invent_rates(seed), "rates " + std::to_string(seed), quick);
    }
    check(quick > 300U, "the short way was taken: " + std::to_string(quick));
}

// Large worlds start, save and restore on threads. That must not show.
void test_vast()
{
    Pool pool{4U};
    const std::string head = "run 100 s\nvar news = 0\nvar all = 0\non news { all += news }\npart A {\n  param wait = uniform(1, 2) * 1 s\n  param shift = index * 1 us\n  var x = ";
    const std::string tail = "\n  var got = 0\n  state s = x / 20000 rate (1 - s) / wait\n  link l { latency 300 ms; loss 5 % }\n  every wait phase shift - 0 s { x = mod(x * 1.1 + uniform(0, 1), 100); send l 2 B { a[mod(index * 7 + 3, 20000)].got = x } }\n"
                             "  on got { s = s / 2; if got > 90 { send l { news = got } } }\n  when s > 0.9 { x += 1 }\n}\nuse a[20000] = A()\n";
    const char* const starts[] = {"index", "index / (index - 15000)", "uniform(0, 5) + index", "index"};
    for (u32 kind = 0U; kind < 4U; ++kind) {
        std::string source = head + starts[kind] + tail;
        if (kind == 3U) {
            source.replace(source.find("shift - 0 s"), 11U, "(12345.5 - index + uniform(0, 1) / 4) * 1 us");  // late elements start in the past
        }
        Program p{};
        check(compile(p, Str{source.data(), static_cast<u32>(source.size())}), "the vast scenario compiles: " + text(p.syntax.fault.text));
        World one{p, 5U, {}, {.lanes = 1U}};
        World calm{p, 5U, {}, {.lanes = 3000U}};
        World wide{p, 5U, {}, {.lanes = 3000U}, pool.crew()};
        check(one.core.failed == (kind % 2U), "odd ones fail at the start");
        check(text(one.why) == text(wide.why) && text(one.why) == text(calm.why), "the same failure: " + text(one.why) + " / " + text(calm.why) + " / " + text(wide.why));
        check(one.hash() == calm.hash() && one.hash() == wide.hash(), "threads start the same world");
        check(calm.core.work == wide.core.work && calm.evals == wide.evals && one.core.work == wide.core.work, "and count the same work: " + std::to_string(one.core.work) + " / " + std::to_string(calm.core.work) + " / " + std::to_string(wide.core.work));
        if (one.core.failed != 0U) {
            continue;
        }
        for (const u64 most_work : {one.core.work / 10U, one.core.work / 2U, one.core.work - 1U, one.core.work}) {
            Limits tight{};
            tight.work = most_work;
            World alone{p, 5U, tight, {.lanes = 1U}};
            World many{p, 5U, tight, {.lanes = 3000U}, pool.crew()};
            check(alone.hash() == many.hash() && alone.core.work == many.core.work, "a tight limit starts the same world");
            check(alone.run(nanos(1.5)) == Status::failed && many.run(nanos(1.5)) == Status::failed, "and stops it");
            check(text(alone.why) == text(many.why), "for the same reason: " + text(alone.why) + " / " + text(many.why));
        }
        check(wide.side_count > 2000U, "thousands of lanes");
        for (World* w : {&one, &calm, &wide}) {
            w->noting = false;
            w->recording = false;
            check(w->run(nanos(2.5)) == Status::ok, "the vast scenario runs: " + text(w->why));
        }
        check(one.hash() == calm.hash() && one.hash() == wide.hash(), "and it runs the same");
        Vec<u8> first{};
        Vec<u8> second{};
        calm.save(first);
        calm.crew = pool.crew();
        calm.save(second);
        check(first.len > World::large && first.len == second.len && std::memcmp(first.ptr, second.ptr, first.len) == 0, "threads save the same bytes");
        check(World::digest(first.ptr, first.len) == wide.seal(first.ptr, first.len), "and sum them the same");
        const u64 then = one.hash();
        check(wide.run(nanos(3.0)) == Status::ok && wide.hash() != then && wide.restore(first.ptr, first.len) && wide.hash() == then, "threads restore the same world");
        for (u32 round = 0U; round < 24U; ++round) {
            const u32 at = 32U + static_cast<u32>(random::fold(round, 7U) % (second.len - 32U));
            second[at] ^= 0x80U;
            check(!wide.restore(second.ptr, second.len) && wide.hash() == then, "a damaged image is refused and changes nothing");
            second[at] ^= 0x80U;
        }
        // A forged image: sealed, but with a value that cannot be.
        const u32 values = 32U + (wide.side_count + 1U) * static_cast<u32>(sizeof(Core));
        u64 held = 0U;
        std::memcpy(&held, second.ptr + values, 8U);
        check(held == p.slots && held > 140000U, "the values come first, in more than one stretch");
        for (const u64 place : {u64{0U}, held / 2U, held * 9U / 10U, held - 1U}) {
            u8* const at = second.ptr + values + 8U + place * 8U;
            double real = 0.0;
            std::memcpy(&real, at, 8U);
            const double wrong = __builtin_nan("");
            std::memcpy(at, &wrong, 8U);
            u64 sum = World::digest(second.ptr + 24U, second.len - 24U);
            std::memcpy(second.ptr + 16U, &sum, 8U);
            check(!wide.restore(second.ptr, second.len) && wide.hash() == then, "a forged value is refused wherever it is");
            std::memcpy(at, &real, 8U);
            sum = World::digest(second.ptr + 24U, second.len - 24U);
            std::memcpy(second.ptr + 16U, &sum, 8U);
        }
        check(wide.restore(second.ptr, second.len) && wide.hash() == then, "and the real one is not");
        check(one.run(nanos(3.0)) == Status::ok && wide.run(nanos(3.0)) == Status::ok && one.hash() == wide.hash(), "and it goes on the same");
    }
}

// What happens in a lane when things go wrong.
void test_apart()
{
    Pool pool{3U};
    // Elements fail at different instants: the earliest decides, whoever ran first.
    for (u32 first = 0U; first < 40U; first += 13U) {
        const std::string source = "run 100 s\npart A {\n  var x = 1\n  every 1 s + index * 1 ms { x += 1; log \"step\", x; if mod(index + " + std::to_string(40U - first) +
            ", 40) < 2 and time > 30 s { x = x / (x - x) } }\n}\nuse a[40] = A()\n";
        const auto end = [&](const Oracle& oracle, const bool threads) {
            Sim s(source, 1U, oracle, Limits{.notes = 1U << 20U});
            s.w->chatty = true;
            s.w->crew = threads ? pool.crew() : Crew{};
            check((oracle.lanes != 1U) == (s.w->side_count != 0U), "independent parts get lanes");
            check(s.w->run(nanos(100.0)) == Status::failed && s.w->run(nanos(100.0)) == Status::failed, "a failing element fails the run");
            std::string out = text(s.w->why) + " at " + std::to_string(s.w->core.now) + " notes " + std::to_string(s.w->notes.len);
            for (const auto& n : s.w->notes) {
                out += " " + std::to_string(n.time) + "/" + std::to_string(n.item) + "/" + std::to_string(static_cast<u32>(n.mark));
            }
            return out;
        };
        const std::string want = end({.lanes = 1U}, false);
        check(end({.lanes = 40U}, false) == want, "the same failure in lanes: " + end({.lanes = 40U}, false).substr(0U, 200U) + ", want " + want.substr(0U, 200U));
        check(end({.lanes = 7U}, true) == want, "the same failure on threads");
    }
    // Handlers that answer themselves or each other in circles.
    for (const char* const to : {"x", "a[mod(index + 1, 2000)].x"}) {
        const std::string source = std::string{"run 10 s\npart A {\n  var x = 0\n  link l { latency 100 ms }\n  at 1 s { send l { "} + to + " = x + 1 } }\n  on x { send l { " + to + " = x + 1 } }\n}\nuse a[2000] = A()\n";
        Sim one(source, 1U, {.lanes = 1U});
        Sim many(source, 1U);
        one.run(10.0);
        many.run(10.0);
        check(many.w->side_count > 1U && one.w->hash() == many.w->hash() && many.get("a[5].x") > 80.0, "circular answers run in lanes");
    }
    // Lanes that would meet too often are not worth having. The answer must not
    // depend on the seed, or snapshots would not fit.
    for (const bool far : {false, true}) {
        const std::string source = std::string{"run 20 s\nvar news = 0\nvar all = 0\non news { all += news }\npart A {\n  var x = index\n  link l { latency "} + (far ? "200 ms" : "10 us") + " }\n  every exponential(1 s) { x += 1; send l { a[mod(index * 7, 4000)].x = x / 2 } }\n  every 2 s { send l { news = x } }\n}\nuse a[4000] = A()\n";
        Sim one(source, 3U, {.lanes = 1U});
        Sim many(source, 3U);
        Sim other(source, 4U);
        one.run(10.0);
        many.run(10.0);
        check((many.w->side_count != 0U) == far && many.w->side_count == other.w->side_count, "lanes only where the delay is long enough");
        check(one.w->hash() == many.w->hash(), "reports to the top level change nothing");
        Vec<u8> held{};
        many.w->save(held);
        check(other.w->restore(held.ptr, held.len) && other.w->hash() == many.w->hash(), "a snapshot fits a world with another seed");
    }
    // Limits hold for the world, not per lane.
    const std::string busy = "run 1e6 s\npart A {\n  var x = 1\n  every 1 ms + index * 1 us { x += 1 }\n}\nuse a[64] = A()\n";
    for (const bool threads : {false, true}) {
        Sim s(busy, 1U, {.lanes = 64U}, Limits{.events = 3000000U});
        s.w->crew = threads ? pool.crew() : Crew{};
        check(s.w->run(nanos(1e6)) == Status::failed && text(s.w->why).starts_with("the event limit was reached at 4"), "the event limit holds: " + text(s.w->why));
        check(s.w->core.events > 3000000U && s.w->core.events < 3000000U + (64U << 15U), "lanes stop near the limit: " + std::to_string(s.w->core.events));
    }
    // Snapshots of many lanes: a forged one is refused, or runs within bounds.
    Sim s("run 1000 s\nvar all = 0\npart A {\n  var u = 1\n  var got = 0\n  link bus { rate 9 bps; latency 50 ms; queue 4 }\n  state x = 1 rate (u - x) / 3 s\n  every 1 s + index * 7 ms { u = 1.5 - x; send bus 2 B { got = x } }\n"
          "  on got { u += got / 100 }\n  when x > 1.1 { x = 0.9 }\n}\nuse a[24] = A()\nevery 5 s { all = sum(a.x) }\n",
          1U,
          {.lanes = 24U});
    check(s.w->side_count > 8U, "the snapshot scenario has lanes");
    s.run(20.3);
    Vec<u8> image{};
    s.w->save(image);
    u32 accepted = 0U;
    for (u32 round = 0U; round < 2000U; ++round) {
        Vec<u8> bad{};
        bad.assign(image);
        const u32 at = 24U + static_cast<u32>(random::fold(round, 1U) % (bad.len - 24U));
        bad[at] = static_cast<u8>(random::fold(round, 2U));
        const u64 sum = World::digest(bad.ptr + 24U, bad.len - 24U);
        copy(bad.ptr + 16U, &sum, 8U);
        World w{s.p, 1U, Limits{.queue = 100000U, .work = 20000U}, {.lanes = 24U}};
        if (w.restore(bad.ptr, bad.len)) {
            ++accepted;
            w.run(nanos(24.0), round % 2U == 0U ? 200U : ~u64{0U});
        }
    }
    check(accepted > 50U && accepted < 2000U, "forged lanes meet the range checks: " + std::to_string(accepted));
    World one{s.p, 1U, {}, {.lanes = 1U}};
    check(!one.restore(image.ptr, image.len), "a snapshot for another number of lanes is refused");
}

// Each element of an array must equal a world that holds it alone.
void test_sparse()
{
    Sim many(R"(run 100 s
part Tank { param k = 1 + index; state x = 1 rate -x * k / 50 s; every 7 s { x += 0.1 } }
use tank[20] = Tank()
)");
    many.run(100.0);
    for (u32 i = 0U; i < 20U; i += 7U) {
        Sim one("run 100 s\nstate x = 1 rate -x * " + std::to_string(1U + i) + " / 50 s\nevery 7 s { x += 0.1 }\n");
        one.run(100.0);
        close_to(many.get("tank[" + std::to_string(i) + "].x"), one.get("x"), 1e-15, "element equals a lone copy");
    }
}

void test_golden(const std::string& root)
{
    std::istringstream lines(slurp(root + "/engine/tests/golden.txt"));
    std::string digest;
    std::string file;
    u32 seen = 0U;
    while (lines >> digest >> file) {
        Sim s(slurp(root + "/scenarios/" + file), 0U);
        if (!s.w) {
            continue;
        }
        World w{s.p, s.p.syntax.seed};
        w.recording = false;
        w.run(nanos(s.p.syntax.span));
        Text got{};
        put_hash(got, w.hash());
        check(text(got) == digest, file + " digest is " + text(got) + ", recorded " + digest);
        for (u32 i = 0U; i < s.p.expects.len; ++i) {
            check(w.expect(i), file + " expectation " + std::to_string(i));
        }
        ++seen;
    }
    check(seen >= 5U, "golden digests were found");
}

// ---- 4. hostile input -------------------------------------------------------

void test_errors()
{
    const std::pair<const char*, const char*> bad[] = {
        {"let x = 1 m + 1 s", "mixes `m` and `s`"},
        {"let x = y", "unknown name `y`"},
        {"let a = b\nlet b = a", "depends on itself"},
        {"state x = 1 m rate 1 m", "rate"},
        {"var x = 0\nvar x = 1", "already declared"},
        {"let x = 20 degC + 5 degC", "273.15"},
        {"param p = 1\nat 1 s { p = 2 }", "cannot be assigned"},
        {"every 1 { }", "a period mixes"},
        {"let x = sin(1 m)", "plain number"},
        {"let x = normal(0, 1)", "random draws"},
        {"part P { in a }\nuse p = P()", "not connected"},
        {"part P { in a }\nuse p = P(b = 1)", "no input or parameter named `b`"},
        {"use p = Nope()", "unknown part"},
        {"part P { var x = 0 }\nuse p[3] = P()\nlet y = p.x", "every element"},
        {"part P { var x = 0 }\nuse p[0] = P()", "whole element count"},
        {"part P { use p = P() }\nuse p = P()", "nested too deeply"},
        {"every 1 s {", "no closing brace"},
        {"let x = (1", "expected `)`"},
        {"let x = 3 furlong", "unknown unit `furlong`"},
        {"measure m = max(time)\nvar x = 0\nevery 1 s { if m > 1 s { x = 1 } }", "is a measure"},
        {"let x = \"", "closing quote"},
        {"link l { speed 3 }", "a link has rate"},
        {"var x = 0\nvar i = 0\npart P { state y = 0 rate p[i].y / 1 s }\nuse p[2] = P()", "known before the run"},
        {"banana", "expected a declaration"},
        {"solver euler", "auto, rk45 or rk4"},
        {"run 5", "a duration"},
        {"let time = 3", "reserved"},
    };
    for (const auto& [source, want] : bad) {
        Program p{};
        check(!compile(p, Str{source}), std::string("should not compile: ") + source);
        const std::string got = text(p.syntax.fault.text);
        check(got.find(want) != std::string::npos, std::string("message for `") + source + "` should mention `" + want + "`, got `" + got + "`");
    }
    const auto fails = [](const std::string& source, const char* want, const Limits& limits = {}) {
        Sim s(source, 1U, {}, limits);
        if (s.w) {
            check(s.run(10.0) == Status::failed && text(s.w->why).find(want) != std::string::npos, "run should fail with `" + std::string(want) + "`, got `" + text(s.w->why) + "`");
        }
    };
    fails("var x = 1\nat 1 s { x = 1 / (x - 1) }", "stopped being finite");
    fails("state x = 1 rate x * x * x / 1 s", "finite");
    fails("part P { var x = 0 }\nuse p[3] = P()\nvar i = 9\nat 1 s { p[i].x = 1 }", "out of range");
    fails("var n = 1\nevery n * 1 s { n = 0 }", "period");
    fails("at 1 s { require 1 > 2 \"sums\" }", "sums");
    fails("link l { loss 2 }\nvar x = 0\nat 1 s { send l { x = 1 } }", "link setting");
    fails("var x = 0\nevery 1 ms { x += 1 }", "event limit", Limits{.events = 500U});
    fails("var x = 0\nevery 1 ms { x += 1 }", "compute limit", Limits{.work = 5000U});
    fails("link l { latency 1 h }\nvar x = 0\nevery 1 ms { send l { x = 1 } }", "too many pending", Limits{.queue = 100U});
    Program big{};
    big.syntax.limits.slots = 1000U;
    check(!compile(big, "part P { var x = 0 }\nuse p[2000] = P()"), "slot limit");
    // Each limit refuses with a message instead of growing without bound.
    const auto refuses = [](const std::string& source, const char* want, const auto& tune) {
        Program p{};
        tune(p.syntax.limits);
        const bool good = compile(p, view(source));
        check(!good && text(p.syntax.fault.text).find(want) != std::string::npos, std::string(want) + ": " + text(p.syntax.fault.text));
    };
    const auto none_ = [](Limits&) {};
    refuses(std::string((1U << 20U) + 1U, ' '), "too long", none_);
    refuses("let x = " + std::string(100000U, '('), "nested too deeply", none_);
    refuses("let x = " + std::string(100000U, '-') + "1", "nested too deeply", none_);
    refuses("let x = 1\nlet y = x + x + x + x + x + x", "too large", [](Limits& l) { l.nodes = 10U; });
    refuses("part P { var x = 0 }\nuse p[1e9] = P()", "", none_);
    fails("var a = 0\nwhen a == 0 { a = 1 }\nwhen a == 1 { a = 0 }", "without time passing");
}

// Damaged text and snapshots must be refused or run; never crash. Run this
// under the sanitizers (tools/engine.sh test --sanitize).
void test_damage(const std::string& root)
{
    std::vector<std::string> seeds;
    for (const char* name : {"greenhouse", "pcba", "iot", "motor", "rack"}) {
        seeds.push_back(slurp(root + "/scenarios/" + name + ".arc"));
    }
    const std::string marks = "{}()[]=+-*/<>?:.,;#\"\n 09aekmsW%^!";
    u32 compiled = 0U;
    for (u32 round = 0U; round < 3000U; ++round) {
        u64 draw = 0U;
        const auto pick = [&](const size_t n) { return static_cast<size_t>(random::fold(round, ++draw) % n); };
        std::string source = seeds[pick(seeds.size())];
        for (size_t i = 0U; i <= pick(4U); ++i) {
            const size_t at = pick(source.size());
            switch (pick(4U)) {
                case 0U:
                    source.erase(at, 1U + pick(30U));
                    break;
                case 1U:
                    source[at] = marks[pick(marks.size())];
                    break;
                case 2U:
                    source.insert(at, source.substr(pick(source.size()), pick(60U)));
                    break;
                default:
                    source.insert(at, 1U, static_cast<char>(pick(256U)));
                    break;
            }
        }
        Program p{};
        p.syntax.limits.slots = 200000U;
        p.syntax.limits.edges = 2000000U;
        if (compile(p, view(source))) {
            ++compiled;
            World w{p, 1U, Limits{.queue = 100000U, .work = 300000U}};
            w.run(nanos(p.syntax.span), 2000U);
        } else {
            check(p.syntax.fault.text.buf.len != 0U, "a refusal has a message");
        }
    }
    std::printf("  3000 damaged scenarios: %u still compiled and ran within limits\n", compiled);

    Sim s(seeds[2]);
    s.run(7300.0);
    Vec<u8> image{};
    s.w->save(image);
    u32 refused = 0U;
    u32 accepted = 0U;
    for (u32 round = 0U; round < 3000U; ++round) {
        Vec<u8> bad{};
        bad.assign(image);
        const u32 at = 24U + static_cast<u32>(random::fold(round, 1U) % (bad.len - 24U));
        bad[at] = static_cast<u8>(random::fold(round, 2U));
        if (round % 2U == 1U) {
            // A forged digest gets past the checksum and meets the range checks.
            const u64 sum = World::digest(bad.ptr + 24U, bad.len - 24U);
            copy(bad.ptr + 16U, &sum, 8U);
        }
        World w{s.p, 1U, Limits{.queue = 100000U, .work = 20000U}};
        if (w.restore(bad.ptr, bad.len)) {
            ++accepted;
            w.run(nanos(7400.0), 200U);
        } else {
            ++refused;
        }
    }
    std::printf("  3000 damaged snapshots: %u refused, %u accepted and run within limits\n", refused, accepted);
    check(refused >= 1400U, "the digest catches accidental damage");
    check(accepted > 100U, "forged digests reach the range checks");
    check(s.w->restore(image.ptr, image.len), "the undamaged snapshot is accepted");
    check(!s.w->restore(image.ptr, image.len / 2U) && !s.w->restore(image.ptr, 3U), "truncated snapshots are refused");
}

// Every case here was found by review after the first version passed its tests.
void test_regress()
{
    const auto measure = [](const std::string& source, const u32 at, const std::string& sets = {}) {
        auto p = std::make_unique<Program>();
        if (const size_t cut = sets.find('='); cut != std::string::npos) {
            override_with(*p, Str{sets.c_str(), static_cast<u32>(cut)}, std::stod(sets.substr(cut + 1U)));
        }
        if (!compile(*p, view(source))) {
            check(false, text(p->syntax.fault.text));
            return 0.0;
        }
        World w{*p, p->syntax.seed, Limits{.work = 400000000U}};
        const Status end = w.run(nanos(p->syntax.span));
        check(end != Status::failed, text(w.why));
        return w.v[w.slot_of(p->measures[at].symbol, 0U)];
    };
    const auto near = [](const double got, const double want, const double slack, const char* what) {
        check(std::fabs(got - want) <= slack * std::fabs(want), std::string(what) + ": got " + std::to_string(got) + ", want " + std::to_string(want));
    };
    const auto refused = [](const std::string& source, const char* want) {
        Program p{};
        check(!compile(p, view(source)) && text(p.syntax.fault.text).find(want) != std::string::npos, std::string(want) + ": " + text(p.syntax.fault.text));
    };
    const auto breaks = [](const std::string& source, const char* want, const u64 work = ~u64{0U}) {
        Program p{};
        check(compile(p, view(source)), text(p.syntax.fault.text));
        World w{p, 1U, Limits{.work = work}};
        check(w.run(nanos(p.syntax.span)) == Status::failed && text(w.why).find(want) != std::string::npos, std::string(want) + ": " + text(w.why));
    };

    // Links: a backlog of centuries.
    breaks("run 10 s\nvar n = 0\nlink l { rate 1 bps }\nevery 1 s { send l 4.4e9 bit { n = 1 } }", "pile up");
    // Faults last as long as they say, whatever their start.
    const std::string faults = "run 100 s\npart P { fault f at uniform(10 s, 40 s) for 5 s\nstate up = 0 s rate f }\nuse p[20] = P()\n";
    near(measure(faults + "measure stuck = final(sum(p.f) + 1)", 0U), 1.0, 0.0, "no fault sticks");
    near(measure(faults + "measure up = final(sum(p.up))", 0U), 100.0, 1e-6, "fault duration");
    // Changing an element's index parameter rewires the model.
    const std::string rows = "run 10 s\npart N { param src = 0\nstate x = 1 rate 0 / 1 s\nstate y = 0 rate (row[src].x - y) / 1 s }\nuse row[3] = N()\nat 1 s { row[2].x = 100 }\nmeasure y = final(row[0].y)";
    near(measure(rows, 0U, "row[0].src=2"), 100.0 - 99.0 * std::exp(-9.0) - std::exp(-10.0), 1e-5, "override of an index");
    // Looking ahead must not fail a run that never gets there.
    near(measure("run 10 s\nstate x = 1 rate x * x / 1 s\nat 0.5 s { x = 0 }\nvar seen = 0\nwhen x > 100 { seen = 1 }\nmeasure m = final(x + 1)", 0U), 1.0, 0.0, "blow-up averted by an event");
    near(measure("run 10 s\nvar n = 0\nstate x = 1 rate x * x / 1 s\nwhen x > 5 { x = 1\nn += 1 }\nmeasure m = final(n)", 0U), 12.0, 0.0, "integrate and fire");
    breaks("run 10 s\nstate x = 1 rate x * x / 1 s\nvar n = 0\nwhen x < 0 { n = 1 }", "finite");
    // Small values are solved as carefully as large ones.
    const std::string small = "run 10 s\nrecord every 1 s\nstate qa = 10e-9 C rate (qb - qa) / 1 s - qa / 1 s\nstate qb = 0 C rate (qa - qb) / 1 s - qb / 1 s\nmeasure a = final(qa)\nmeasure b = final(qb)";
    near(measure(small, 0U), 5e-9 * (std::exp(-10.0) + std::exp(-30.0)), 1e-3, "small value a");
    near(measure(small, 1U), 5e-9 * (std::exp(-10.0) - std::exp(-30.0)), 1e-3, "small value b");
    near(measure("run 10 s\nstate a = 0 rate 1 / 1 s\nstate b = 0 rate (a + 0 * c) / 1 s\nstate c = 0 rate b / 1 s\nmeasure m = final(c)", 0U), 1000.0 / 6.0, 1e-6, "chain from rest");
    near(measure("run 1 min\nstate x = 1 rate -x / 1 s\nmeasure m = final(x)", 0U), std::exp(-60.0), 1e-12, "deep decay");
    near(measure("run 1 min\nstate x = 1 rate (2e-9 - x) / 1 s\nmeasure m = final(x)", 0U), 2e-9, 1e-12, "decay to a small level");
    // Work is bounded inside one long integration, and while compiling.
    breaks("run 9e9 s\nsolver rk45 step 1 ns\nstate x = 0 rate 1 / 1 s\nmeasure m = final(x)", "compute limit", 1000000U);
    std::string tower = "param a0 = 1\n";
    for (u32 i = 1U; i <= 40U; ++i) {
        tower += "let a" + std::to_string(i) + " = a" + std::to_string(i - 1U) + " + a" + std::to_string(i - 1U) + "\n";
    }
    near(measure("run 1 s\n" + tower + "state x = 0 rate a40 / 1 s\nmeasure m = final(x)", 0U), 1099511627776.0, 1e-9, "tower of lets");
    {
        Program p{};
        p.syntax.limits.edges = 1000000U;
        check(!compile(p, view(tower + "part R { state q = 0 rate 1 / 1 s }\nuse r[2] = R()\nvar n = 0\nwhen r[a40 * 0].q > 1 { n = 1 }")), "a tower in an index is refused");
    }
    near(measure("run 100 ns\nvar n = 0\nevery 10 ns { n += 1 }\nmeasure m = final(n)", 0U), 11.0, 0.0, "a run of 100 ns");
    near(measure("run 1 s\nparam t = -5 degC in -40 degC..50 degC\nmeasure m = final(t)", 0U), 268.15, 1e-15, "below zero Celsius");
    near(measure("run 1 s\npart R { state x = 0 rate count(row) / 1 s }\nuse row[3] = R()\nmeasure m = final(row[0].x)", 0U), 3.0, 1e-12, "count in a rate");
    near(measure("run 1 s\nvar x = (-1) ^ 65\nmeasure m = final(x)", 0U), -1.0, 1e-12, "odd power of a negative");
    check(math::round(0.49999999999999994) == 0.0 && math::round(4503599627370497.0) == 4503599627370497.0 && math::round(-2.5) == -3.0 && math::round(2.5) == 3.0, "rounding");
    // Nonsense is refused, not interpreted.
    refused("seed 1e30", "seed");
    refused("seed 1.7", "seed");
    refused("run 1 s\nrun 2 s", "already");
    refused("link l { loss 0\nloss 1 }", "twice");
    refused("part P { in x }\nuse p = P(x = 1, x = 2)", "twice");
    breaks("param k = 50 in 0..9", "range");
    breaks("var x = 0\nat 1 s { x = exponential(-3) }", "negative");
    breaks("var x = 0\nat 1 s { x = normal(0, -4) }", "negative");
    {
        Program p{};
        check(compile(p, "run 1 s\nparam k = 5 in 0..9\nfault f"), "ranges");
        World w{p, 1U};
        u32 symbol = 0U;
        u32 item = 0U;
        check(w.resolve("k", symbol, item) && !w.poke(symbol, item, 50.0, 1) && w.poke(symbol, item, 9.0, 1), "a change outside the range is refused");
        check(w.resolve("f", symbol, item) && !w.poke(symbol, item, 7.5, 1) && w.poke(symbol, item, 1.0, 1), "a fault is 0 or 1");
    }
}

// Overrides obey the same unit rules as the language.
void test_override()
{
    const auto compiles = [](const char* name, const char* raw) {
        Program p{};
        double value = 0.0;
        Dim dim{};
        check(parse_value(Str{raw, static_cast<u32>(std::strlen(raw))}, value, dim), "value parses");
        override_with(p, Str{name, static_cast<u32>(std::strlen(name))}, value, dim);
        const std::string source = "run 1 s\npart Zone { param goal = 20 degC\nvar open = 0 }\nuse zone[3] = Zone()\nlet twice = 2\n";
        return compile(p, Str{source.data(), static_cast<u32>(source.size())});
    };
    check(compiles("zone.goal", "28 degC"), "sets the whole array");
    check(compiles("zone[2].goal", "301 K"), "sets one element");
    check(!compiles("zone[3].goal", "28 degC"), "element out of range");
    check(!compiles("zone[2].gaol", "28 degC"), "misspelled element");
    check(!compiles("zone.goal", "28"), "missing unit");
    check(!compiles("zone.open", "1 s"), "unit on a plain number");
    check(!compiles("twice", "3"), "formulas cannot be set");
}

// A crossing blames the handler that set it in motion, not the solver.
void test_cause()
{
    Sim s("run 20 s\nvar heat = 0\nstate x = 0 rate heat / 1 s\nat 2 s { heat = 1 }\nevery 3 s { seen = x\nlog \"tick\" }\nvar seen = 0\nwhen x > 5 { log \"hot\" }\n");
    s.w->chatty = true;
    s.run(20.0);
    const auto find = [&](const char* what, const u32 from) {
        u32 at = from;
        while (at < s.w->notes.len && !(s.w->notes[at].mark == Mark::note && s.p.node(s.w->notes[at].ref).text == Str{what, static_cast<u32>(std::strlen(what))})) {
            ++at;
        }
        return at;
    };
    const u32 hot = find("hot", 0U);
    check(hot < s.w->notes.len, "the crossing was noted");
    u32 blamed = none;
    for (u32 i = 0U; i < hot; ++i) {
        blamed = s.w->notes[i].mark == Mark::fire && s.w->notes[i].id == s.w->notes[hot].cause ? i : blamed;
    }
    check(blamed != none && s.w->notes[blamed].time == nanos(2.0), "the crossing blames the heater");
    check(s.w->notes[find("tick", 0U)].cause == 0U, "a clock has no cause");
}

void test_report()
{
    Sim s("scenario \"quote \\ me\"\nrun 10 s\nparam p = 3 degC in 0 degC..9 degC \"help\"\nstate x = 1 m rate 1 m/s\nmeasure top = max(x)\nexpect top > 1 m\nat 1 s { log \"hi\", x / 1 m }\n");
    s.run(10.0);
    Text a{};
    describe(s.p, *s.w, a);
    Text b{};
    describe_report(s.p, *s.w, b);
    Text c{};
    describe_notes(s.p, *s.w, c);
    check(text(a).find("\"low\":273.15") != std::string::npos, "describe carries ranges: " + text(a));
    check(text(b).find("\"value\":11") != std::string::npos, "report carries measures: " + text(b));
    check(text(c).find("hi 2") != std::string::npos, "notes carry text: " + text(c));
}

}  // namespace

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IOLBF, 1U << 16U);
    const std::string root = argc > 1 ? argv[1] : ".";
    const std::string only = argc > 2 ? argv[2] : "";
    const u64 part = argc > 4 ? std::strtoull(argv[3], nullptr, 10) : 0U;
    const u64 parts = argc > 4 ? std::max<u64>(1U, std::strtoull(argv[4], nullptr, 10)) : 1U;
    const std::pair<const char*, std::function<void()>> groups[] = {
        {"math", test_math},
        {"random", test_random},
        {"units", test_units},
        {"analytic", test_analytic},
        {"convergence", test_convergence},
        {"links", test_links},
        {"order", test_order},
        {"queue", test_queue},
        {"sparse", test_sparse},
        {"equivalence", [&] { test_equivalence(part, parts); }},
        {"lanes", [&] { test_lanes(part, parts, invent_wide); }},
        {"tables", [&] { test_tables(root); }},
        {"vast", test_vast},
        {"mail", [&] { test_lanes(part, parts, invent_mail); }},
        {"apart", test_apart},
        {"golden", [&] { test_golden(root); }},
        {"errors", test_errors},
        {"damage", [&] { test_damage(root); }},
        {"override", test_override},
        {"cause", test_cause},
        {"regress", test_regress},
        {"report", test_report},
    };
    for (const auto& [name, body] : groups) {
        if (!only.empty() && only != name) {
            continue;
        }
        const int before = failures;
        const auto begin = std::chrono::steady_clock::now();
        body();
        const std::chrono::duration<double> took = std::chrono::steady_clock::now() - begin;
        std::printf("%-12s %s  %.2f s\n", name, failures == before ? "ok" : "FAILED", took.count());
    }
    std::printf("arc engine tests: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
