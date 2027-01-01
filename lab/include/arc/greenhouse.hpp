#pragma once
#include "scenario.hpp"
#include "timeline.hpp"

namespace arc::lab {

// Constant forcing between events. [2/2] Pade approximation of exp(-x).
inline double relax(double value, double equilibrium, double x) noexcept
{
    return value + (equilibrium - value) * (12 * x) / (12 + 6 * x + x * x);
}

struct Air {
    double temperature{}, humidity{}, outside{}, sun{};
    void weather(unsigned minute, unsigned peak) noexcept
    {
        const double hour = (minute % 1440) / 60.0;
        const double offset = (hour - 12) / 6;
        sun = offset > -1 && offset < 1 ? 1 - offset * offset : 0;
        const double phase = (hour >= 2 ? hour - 2 : hour + 22) / 12;
        const double t = phase > 1 ? 2 - phase : phase;
        outside = peak - 12 + 12 * t * t * (3 - 2 * t);
    }
    // Model contract: at most 60 s under constant forcing.
    void advance(unsigned seconds, bool fan) noexcept
    {
        const double rate = fan ? 6 : 1;
        temperature = relax(temperature, outside + 14 * sun / rate, seconds * rate / 3600);
        humidity = relax(humidity, 78 - 14 * sun - (fan ? 14 : 0), seconds * rate / 5400);
    }
};

struct Probe {
    unsigned state{};
    double sample(double actual, unsigned noise_mc) noexcept
    {
        state = 1664525U * state + 1013904223U;
        const double unit = (state >> 8) / 16777216.0;
        return actual + (2 * unit - 1) * noise_mc / 1000;
    }
};

struct Relay {
    bool demand{}, failed{};
    bool high() const noexcept
    {
        return demand && !failed;
    }
};

struct Thermostat {
    bool demand{};
    bool request(double reading, double target) noexcept
    {
        if (reading >= target)
            demand = true;
        else if (reading <= target - 1)
            demand = false;
        return demand;
    }
};

enum class Action : unsigned { sample,
                               enable,
                               disable,
                               fail,
                               recover };
struct Record {
    Event<Action> event;
    unsigned fan;
    bool operator==(const Record&) const = default;
};
struct Frame {
    unsigned minute, air_mc, rh_milli, outside_mc, probe_mc, sun_milli, fan, failed, energy_j, events;
    bool operator==(const Frame&) const = default;
};
inline constexpr unsigned event_limit = 2 * (max_hours * 60 + 1) + 2;

// Controllers are trusted, self-contained value types. Their state belongs to
// the checkpoint. No pointers to external device state or wall-clock input.
template <template <class, unsigned> class Queue = Sorted, class Controller = Thermostat>
class Experiment {
    Scenario config{};
    Timeline<Action, 8, Queue> time{event_limit};
    Air air{};
    Probe probe{};
    Relay relay{};
    Controller controller{};
    static_assert(noexcept(Controller{}.request(0., 0.)));
    static_assert(__is_trivially_copyable(Controller));
    double measured{};
    unsigned cursor{}, energy{}, count{};
    Status status = Status::invalid;

    Status dispatch(Event<Action> e) noexcept
    {
        switch (e.action) {
            case Action::fail:
                relay.failed = true;
                break;
            case Action::recover:
                relay.failed = false;
                break;
            case Action::enable:
                relay.demand = true;
                break;
            case Action::disable:
                relay.demand = false;
                break;
            case Action::sample: {
                air.weather(e.tick / 60, config.peak_c);
                measured = probe.sample(air.temperature, config.noise_mc);
                auto command = controller.request(measured, config.target_c) ? Action::enable : Action::disable;
                auto result = time.schedule(e.tick + config.delay_s, command, e.id);
                if (result != Status::ok)
                    return result;
                if (e.tick < config.hours * 3600)
                    return time.schedule(e.tick + 60, Action::sample, e.id);
                break;
            }
        }
        return Status::ok;
    }
    static unsigned milli(double v) noexcept
    {
        return static_cast<unsigned>(v * 1000 + 0.5);
    }

public:
    [[nodiscard]] Status start(Scenario s = {}) noexcept
    {
        if (invalid_line(s))
            return Status::invalid;
        *this = Experiment{};
        config = s;
        air.temperature = s.initial_c;
        air.humidity = s.initial_rh;
        probe.state = s.seed;
        if (s.outage_min) {
            status = time.schedule(s.failure_min * 60, Action::fail);
            if (status != Status::ok)
                return status;
            status = time.schedule((s.failure_min + s.outage_min) * 60, Action::recover);
            if (status != Status::ok)
                return status;
        }
        return status = time.schedule(0, Action::sample);
    }

    // Inclusive minute boundary. The observer must not mutate this experiment.
    // If it throws, require a restart or restore before further advances.
    template <class Observer>
    [[nodiscard]] Status next(Frame& frame, Observer observe)
    {
        if (status != Status::ok)
            return status;
        if (cursor > config.hours * 60)
            return Status::done;
        while (time.due(cursor * 60)) {
            const unsigned before = time.now();
            Event<Action> e;
            status = time.step(e);
            if (status != Status::ok)
                return status;
            const unsigned dt = e.tick - before;
            if (relay.high())
                energy += dt * config.fan_w;
            air.advance(dt, relay.high());
            status = dispatch(e);
            if (status != Status::ok)
                return status;
            ++count;
            status = Status::invalid;
            observe(Record{e, relay.high()});
            status = Status::ok;
        }
        frame = {cursor++, milli(air.temperature), milli(air.humidity), milli(air.outside), milli(measured), milli(air.sun), relay.high(), relay.failed, energy, count};
        return Status::ok;
    }
    [[nodiscard]] Status next(Frame& frame) noexcept
    {
        return next(frame, [](Record) {});
    }
    [[nodiscard]] bool retarget(unsigned degrees) noexcept
    {
        if (cursor > config.hours * 60 || status != Status::ok || degrees < 16 || degrees > 40)
            return false;
        config.target_c = degrees;
        return true;
    }
};
using Greenhouse = Experiment<>;

}  // namespace arc::lab
