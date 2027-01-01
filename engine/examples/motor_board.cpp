// Software in the loop: the firmware PID from arc/dsp.hpp, unmodified, runs on a
// virtual board against a simulated motor. No hardware, no ESP-IDF.

#include <cmath>
#include <cstdio>

#include "arc/dsp.hpp"
#include "arc/lab/board.hpp"

int main()
{
    auto world = arc::lab::World::from(R"(
scenario "Motor on a virtual board"
run 2 s
solver rk45 tol 1e-8 step 1 ms
var volts = 0 V
var load = 0 N*m
state current = 0 A rate (volts - 1.1 ohm * current - 0.05 N*m/A * speed) / 0.9 mH
state speed [rad/s] = 0 rad/s rate (0.05 N*m/A * current - 0.00002 N*m*s * speed - load) / 0.00012 kg*m2
at 1 s { load = 0.05 N*m }
)");
    arc::lab::Board board{world};
    board.adc(0, "speed", {.low = 0.0, .high = 250.0, .bits = 12U});   // tachometer
    board.dac(0, "volts", {.low = -24.0, .high = 24.0, .bits = 11U});  // averaged bridge

    using Pid = arc::dsp::Pid<float>;
    Pid::State state{};
    board.every(1'000'000, [&] {
        const auto speed = static_cast<float>(board.volts(0));
        const float volts = Pid::step(state, {.kp = 0.12F, .ki = 1.6F, .kd = 0.0F}, {.out_min = -24.0F, .out_max = 24.0F, .i_min = -6.0F, .i_max = 6.0F}, 100.0F, speed, 0.001F);
        board.drive(0, static_cast<std::uint32_t>(std::lround((volts + 24.0F) / 48.0F * 2047.0F)));
        board.busy(60'000);  // what-if figure, not a silicon measurement
    });

    for (int i = 1; i <= 8; ++i) {
        board.run_to(i * 250'000'000LL);
        std::printf("%4d ms  %7.2f rad/s  %6.2f V\n", i * 250, world.get("speed"), world.get("volts"));
    }
    const double error = std::fabs(world.get("speed") - 100.0);
    std::printf("error %.2f rad/s, overruns %llu, digest %s\n", error, static_cast<unsigned long long>(board.overruns), world.digest().c_str());
    return error < 1.0 && board.overruns == 0U ? 0 : 1;
}
