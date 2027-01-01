#include <arc/greenhouse.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

using namespace arc::lab;

void check(bool pass, const char* what, unsigned minute = 0)
{
    if (!pass) {
        std::fprintf(stderr, "science check failed at minute %u: %s\n", minute, what);
        std::exit(EXIT_FAILURE);
    }
}

// Hold forcing for 600 s, one thermal time constant at maximum ventilation.
// Halving dt should reduce the fourth-order scheme's global error by ~16.
void convergence()
{
    const auto error = [](unsigned dt) {
        Air state{45, 90, 20, 0};
        for (unsigned t = 0; t < 600; t += dt)
            state.advance(dt, true);
        return std::abs(state.temperature - (20 + 25 * std::exp(-1.0)));
    };
    double previous = error(60);
    check(previous < 2e-6, "thermal relaxation at 60 s");
    for (unsigned dt : {30U, 15U}) {
        const double current = error(dt);
        check(current > 0 && previous / current > 15 && previous / current < 17, "fourth-order convergence");
        previous = current;
    }
}

void control()
{
    Thermostat controller;
    controller.request(27.5, 28);
    check(!controller.demand, "idle in deadband");
    controller.request(28, 28);
    check(controller.demand, "inclusive activation");
    controller.request(27.5, 28);
    check(controller.demand, "retain demand in deadband");
    controller.request(27, 28);
    check(!controller.demand, "inclusive deactivation");

    Probe probe{0};
    double low = 0, high = 0;
    for (unsigned i = 0; i < 65536; ++i) {
        const double noise = probe.sample(3, 2000) - 3;
        low = std::min(low, noise);
        high = std::max(high, noise);
    }
    check(low >= -2 && low < -1.99 && high > 1.99 && high < 2, "bounded probe noise");
}

// Independent reference: solve both first-order equations exactly for
// each constant input. Address command history by minute instead of using
// the event queue. Delay may split the minute into two intervals.
void trajectory(unsigned delay)
{
    Scenario s;
    s.hours = 48;
    s.noise_mc = 0;
    s.delay_s = delay;
    s.failure_min = 780;
    s.outage_min = 90;

    Greenhouse experiment;
    check(experiment.start(s) == Status::ok, "start trajectory");
    std::vector<bool> requests;
    long double temperature = s.initial_c, rh = s.initial_rh;
    unsigned energy = 0;
    bool demand = false;
    for (unsigned m = 0; m <= s.hours * 60; ++m) {
        const long double hour = (m % 1440) / 60.0L;
        const long double sun = std::max(0.0L, 1 - (hour - 12) * (hour - 12) / 36);
        const long double phase = std::abs(std::abs(hour - 14) - 12) / 12;
        const long double outside = s.peak_c - 12 + 12 * phase * phase * (3 - 2 * phase);
        const bool failed = m >= s.failure_min && m < s.failure_min + s.outage_min;
        demand = demand ? temperature > s.target_c - 1 : temperature >= s.target_c;
        requests.push_back(demand);
        const auto running = [&](unsigned lag) {
            return !failed && m >= lag && requests[m - lag];
        };
        const unsigned lag = delay / 60, split = delay % 60;
        Frame frame{};
        check(experiment.next(frame) == Status::ok, "produce frame", m);
        check(frame.minute == m && frame.failed == failed, "outage interval", m);
        check(frame.fan == running(lag + (split != 0)), "delayed control", m);
        check(frame.energy_j == energy, "integrated power", m);
        // Half a display unit plus 0.00001 for integration and arithmetic.
        const auto close = [](unsigned milli, long double exact) {
            return std::abs(milli / 1000.0L - exact) <= 0.00051L;
        };
        check(close(frame.outside_mc, outside) && close(frame.sun_milli, sun), "daily forcing", m);
        check(close(frame.air_mc, temperature) && frame.air_mc == frame.probe_mc, "air temperature", m);
        check(close(frame.rh_milli, rh), "relative humidity", m);

        const auto advance = [&](unsigned dt, bool on) {
            const long double rate = on ? 6 : 1;
            const auto solve = [&](long double current, long double target, long double tau) {
                return target + (current - target) * std::exp(-rate * dt / tau);
            };
            temperature = solve(temperature, outside + 14 * sun / rate, 3600);
            rh = solve(rh, 78 - 14 * sun - (on ? 14 : 0), 5400);
            if (on)
                energy += dt * s.fan_w;
        };
        advance(split, running(lag + 1));
        advance(60 - split, running(lag));
    }
}

// A permanently hot greenhouse requests ventilation continuously. An outage
// interrupts delivery without clearing demand. Measure exact on-time in seconds.
void recovery()
{
    Scenario s;
    s.hours = max_hours;
    s.initial_c = 45;
    s.peak_c = 40;
    s.target_c = 16;
    s.delay_s = 23;
    s.fan_w = 1000;
    s.failure_min = 3;
    s.outage_min = 7;
    Greenhouse experiment;
    check(experiment.start(s) == Status::ok, "start recovery");
    for (unsigned m = 0; m <= s.hours * 60; ++m) {
        Frame frame{};
        check(experiment.next(frame) == Status::ok, "produce recovery frame", m);
        const unsigned lost = std::clamp(m, 3U, 10U) - 3;
        const unsigned seconds = m ? (m - lost) * 60 - s.delay_s : 0;
        check(frame.energy_j == seconds * 1000, "energy balance across fault", m);
        check(frame.fan == (m > 0 && (m < 3 || m >= 10)), "automatic recovery", m);
    }
}

}  // namespace

int main()
{
    convergence();
    control();
    for (unsigned delay : {0U, 1U, 59U, 60U, 89U, 299U, 300U})
        trajectory(delay);
    recovery();
    std::puts("Greenhouse science checks passed");
}
