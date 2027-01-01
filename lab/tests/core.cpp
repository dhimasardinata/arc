#include "arc/greenhouse.hpp"
#include <cassert>
#include <cstdio>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace arc::lab;

void boundaries()
{
    Timeline<unsigned, 2> q(3);
    Event<unsigned> e;
    assert(q.step(e) == Status::empty);
    assert(q.schedule(7, 11, 1) == Status::invalid);
    assert(q.schedule(7, 11) == Status::ok);
    assert(q.schedule(7, 23) == Status::ok);
    assert(q.schedule(8, 5) == Status::full);
    assert(!q.due(6) && q.due(7) && q.size() == 2);
    assert(q.step(e) == Status::ok && e.action == 11 && e.id == 1);
    assert(q.schedule(6, 12) == Status::past);
    assert(q.schedule(7, 33, e.id) == Status::ok);
    assert(q.step(e) == Status::ok && e.action == 23 && e.id == 2);
    assert(q.step(e) == Status::ok && e.action == 33 && e.parent == 1 && e.id == 3);
    assert(q.schedule(7, 44) == Status::limit);
    assert(!q.size() && q.now() == 7);
    Timeline<unsigned, 1> far(1);
    assert(far.schedule(~0U, 1) == Status::ok);
    assert(far.step(e) == Status::ok && far.now() == ~0U);
    assert(far.schedule(0, 2) == Status::past);

    Frame f;
    Greenhouse g;
    assert(g.next(f) == Status::invalid);
    assert(g.start() == Status::ok);
    assert(g.start({.hours = max_hours + 1}) == Status::invalid);
    assert(g.next(f) == Status::ok && f.minute == 0);
    assert(!g.retarget(41));
    auto saved = g;
    try {
        (void)g.next(f, [](Record) { throw 1; });
        assert(false);
    } catch (int) {
        assert(g.next(f) == Status::invalid);
    }
    g = saved;
    assert(g.next(f) == Status::ok && f.minute == 1);
}

std::string encode(Scenario s)
{
    std::string source = "arc.greenhouse/1\n";
    for (auto field : fields)
        source += std::string(field.key) + "=" + std::to_string(s.*field.member) + "\n";
    return source;
}

void parser()
{
    const auto input = encode({});
    Scenario out{.hours = 3};
    for (unsigned n = 0; n < input.size() - 2; ++n) {
        assert(parse(input.data(), n, out) != 0 && out.hours == 3);
    }
    assert(!parse(input.data(), input.size(), out) && out == Scenario{});
    for (auto invalid : {std::string("4294967296"), std::string("-1"), std::string("41 "), std::string(600, '9')}) {
        auto s = input;
        s.replace(s.find("42"), 2, invalid);
        assert(parse(s.data(), s.size(), out) && out == Scenario{});
    }
    assert(invalid_line({.hours = 1, .failure_min = 60, .outage_min = 1}));
    std::mt19937 gen(42);
    for (int i = 0; i < 30000; ++i) {
        auto s = input;
        for (int j = 0; j < 1 + i % 7; ++j)
            s[gen() % s.size()] = static_cast<char>(gen());
        Scenario sentinel{.seed = 123};
        out = sentinel;
        if (parse(s.data(), s.size(), out))
            assert(out == sentinel);
        else {
            assert(!invalid_line(out));
            auto canonical = encode(out);
            assert(!parse(canonical.data(), canonical.size(), sentinel) && sentinel == out);
        }
    }
}

void check(Scenario s)
{
    Greenhouse a;
    Experiment<Heap> b;
    assert(a.start(s) == Status::ok && b.start(s) == Status::ok);
    std::vector<Record> left, right;
    auto log = [&](Record r) { left.push_back(r); };
    Frame x{}, y{};
    unsigned previous = 0;
    std::vector<bool> seen(event_limit + 1);
    for (unsigned m = 0; m <= s.hours * 60; ++m) {
        left.clear();
        right.clear();
        auto before = a;
        assert(a.next(x, log) == Status::ok);
        assert(b.next(y, [&](Record r) { right.push_back(r); }) == Status::ok);
        assert(x == y && left == right);
        assert(x.minute == m && x.energy_j <= s.fan_w * m * 60 && x.energy_j >= previous);
        assert(x.air_mc >= 3000 && x.air_mc <= 54000 && x.rh_milli <= 100000 && x.probe_mc >= 1000);
        assert(!x.failed || !x.fan);
        previous = x.energy_j;
        for (auto [e, fan] : left) {
            assert(e.tick <= m * 60 && e.id && e.id <= event_limit && !seen[e.id]);
            if (e.parent)
                assert(e.parent < e.id && seen[e.parent]);
            seen[e.id] = true;
        }
        if (m % 13 == 0) {
            Frame replay{};
            assert(before.next(replay) == Status::ok && replay == x);
        }
    }
    assert(a.next(x) == Status::done);
    assert(b.next(y) == Status::done);
}

void branch()
{
    Greenhouse world;
    assert(world.start() == Status::ok);
    Frame x{}, y{}, z{};
    for (unsigned m = 0; m < 700; ++m)
        assert(world.next(x) == Status::ok);
    auto checkpoint = world;
    auto alternative = world;
    assert(alternative.retarget(40));
    for (unsigned m = 700; m <= 840; ++m) {
        assert(world.next(x) == Status::ok);
        assert(checkpoint.next(y) == Status::ok && y == x);
        assert(alternative.next(z) == Status::ok);
    }
    assert(z.air_mc > x.air_mc && z.energy_j < x.energy_j);
}

// A stateful firmware policy, independent of virtual time and device I/O.
struct Cycle {
    unsigned samples{};
    bool request(double, double) noexcept
    {
        return samples++ % 3 == 0;
    }
};
void custom()
{
    Experiment<Sorted, Cycle> world;
    assert(world.start({.hours = 1, .delay_s = 20}) == Status::ok);
    Frame f{}, replay{};
    for (unsigned minute = 0; minute <= 60; minute++) {
        auto checkpoint = world;
        assert(world.next(f) == Status::ok);
        assert(checkpoint.next(replay) == Status::ok && replay == f);
        assert(f.fan == (minute % 3 == 1));
    }
    assert(f.energy_j == 20 * 60 * 180);
}

int main()
{
    custom();
    boundaries();
    parser();
    branch();
    std::thread parallel(check, Scenario{.hours = 168, .seed = ~0U, .delay_s = 300, .failure_min = 10079, .outage_min = 1});
    check({.hours = 168, .seed = 0, .delay_s = 0, .failure_min = 0, .outage_min = 1});
    std::mt19937 gen(22);
    for (unsigned i = 0; i < 128; ++i) {
        Scenario s;
        for (auto f : fields)
            s.*f.member = f.low + static_cast<unsigned>(gen()) % (1ULL + f.high - f.low);
        s.hours = 24;
        s.failure_min %= 1440;
        check(s);
    }
    parallel.join();
    std::puts("Core tests OK");
}
