// Optional host bridge. Isolate legacy static pins in one process.
#include "arc/greenhouse.hpp"
#include "arc/sim.hpp"
#include <cassert>
#include <cstdio>

using Log = arc::sim::TraceLog<3000>;
using Alarm = arc::sim::Sense<5, 1, Log>;
using Led = arc::sim::Drive<4, Log>;

using FanLog = arc::sim::TraceLog<3001>;
using Fan = arc::sim::Drive<7, FanLog>;

int main()
{
    arc::lab::Greenhouse world;
    assert(world.start({.outage_min = 120}) == arc::lab::Status::ok);
    Log::reset();
    FanLog::reset();
    Fan::out();
    Alarm::in();
    Led::out();
    arc::lab::Frame f{};
    for (unsigned minute = 0; minute <= 1440; ++minute) {
        assert(world.next(f, [](arc::lab::Record record) {
            FanLog::step(record.event.tick - FanLog::now);
            if (record.fan)
                Fan::on();
            else
                Fan::off();
        }) == arc::lab::Status::ok);
        assert(Fan::high() == static_cast<bool>(f.fan));
        assert(Alarm::feed(f.failed));
        assert(Alarm::tick());
        // Same decision as main/app_main.cpp, using a virtual alarm input.
        if (Alarm::high())
            Led::on();
        else
            Led::off();
        assert(Led::high() == (minute >= 720 && minute < 840));
        Log::step(60);
    }
    assert(!Log::overflow() && Log::events().size() == 2882);
    const auto& edge = Log::events()[720 * 2 + 1];
    assert(edge.tick == 43200 && edge.pin == 4 && edge.level);
    unsigned energy = 0, previous = 0;
    bool high = false;
    assert(!FanLog::overflow() && FanLog::events().size() == f.events);
    for (auto e : FanLog::events()) {
        if (high)
            energy += (e.tick - previous) * 180;
        previous = e.tick;
        high = e.level;
    }
    assert(energy == f.energy_j && energy == 3056400);
    std::puts("Host GPIO bridge OK");
}
