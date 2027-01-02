// The smallest useful simulation: a warm room, a fan, a thermostat.

#include <iostream>

#include "arc/lab/world.hpp"

int main()
{
    using namespace arc::lab::literals;
    arc::lab::World world{"Room with a fan"};

    const auto outside = world.param("outside", 35_degC);
    auto fan = world.var("fan", 0);
    const auto room = world.state("room", 30_degC, [&](const auto& t) { return (outside - t) / 30_min - fan * 8_K / 20_min; });

    world.when(room > 32_degC, [&] { fan = 1; });
    world.when(room < 28_degC, [&] { fan = 0; });
    world.measure("hottest", "max", room);
    world.expect(arc::lab::Expr{std::string("hottest")} < 33_degC, "the fan keeps up");

    world.run(24_h);
    std::cout << world.report() << '\n';
}
