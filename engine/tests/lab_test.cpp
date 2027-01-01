// The C++ front end and the virtual board.

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "arc/lab/board.hpp"

using namespace arc::lab;
using namespace arc::lab::literals;

namespace {

int failures = 0;

void check(const bool good, const char* what)
{
    if (!good) {
        ++failures;
        std::printf("FAIL: %s\n", what);
    }
}

template <typename Fn>
bool throws(Fn&& fn)
{
    try {
        fn();
    } catch (const Error&) {
        return true;
    }
    return false;
}

void test_builder()
{
    World w{"tank"};
    const auto inflow = w.param("inflow", q(2, "L/s"));
    const auto level = w.state("level", q(0, "L"), [&](const auto& v) { return inflow - v / 50_s; });
    auto alarm = w.var("alarm", 0);
    w.when(level > q(60, "L"), [&] { alarm = 1; });
    w.run(60_s);
    check(std::fabs(w.get("level") - 0.1 * (1.0 - std::exp(-60.0 / 50.0))) < 1e-9, "tank fills along the exponential");
    check(w.get("alarm") == 1.0, "handler ran");

    // The generated text is the scenario: same source, same digest.
    auto again = World::from(w.source());
    again.run(60_s);
    check(again.digest() == w.digest(), "source round trip");

    const auto image = w.save();
    const auto digest = w.digest();
    w.run(100_s);
    w.restore(image);
    check(w.digest() == digest, "snapshot through the front end");
    auto cut = image;
    cut.resize(cut.size() / 2U);
    check(throws([&] { w.restore(cut); }), "a cut snapshot is refused");

    check(throws([&] { w.set("nope", 1.0); }), "unknown names throw");
    check(throws([&] { alarm = 2; }), "assignment outside a handler throws");
    World bad{};
    bad.let("x", 1_m + 1_s);
    check(throws([&] { bad.run(1_s); }), "unit errors reach the caller");
}

void test_pins()
{
    auto w = World::from("run 10 s\nvar led = 0\nvar button = 0\nvar x = 0.5 V\nvar y = 0 V\nat 3.000000007 s { button = 1 }\nat 5 s { button = 0 }\nat 6 s { button = 1 }\n");
    Board b{w};
    b.output(2, "led");
    b.input(0, "button");
    b.adc(1, "x", {.low = 0.0, .high = 1.0, .bits = 10U});
    b.dac(1, "y", {.low = 0.0, .high = 2.0, .bits = 8U});
    std::vector<Board::Nanos> edges;
    b.on_rise(0, [&] {
        edges.push_back(b.now());
        b.write(2, true);
    });
    b.run_to(4'000'000'000);
    check(edges.size() == 1U && edges[0] == 3'000'000'007, "interrupt at the exact instant");
    check(w.get("led") == 1.0, "pin write reached the world");
    b.run_to(7'000'000'000);
    check(edges.size() == 2U, "second edge");
    check(b.sample(1) == 512U, "ADC rounds to the nearest code");
    b.drive(1, 255U);
    b.run_to(7'000'000'100);
    check(w.get("y") == 2.0, "DAC full scale");
    check(throws([&] { b.write(9, true); }), "unconnected pin throws");
}

void test_buses()
{
    auto w = World::from("run 10 s\nvar x = 0\n");
    Board b{w};
    std::uint8_t reg[4]{1, 2, 3, 4};
    b.i2c[0x40] = {.read = [&](const std::uint8_t r) { return reg[r & 3U]; }, .write = [&](const std::uint8_t r, const std::uint8_t v) { reg[r & 3U] = v; }};
    std::uint8_t got[2]{};
    check(b.i2c_read(0x40, 1, got) && got[0] == 2 && got[1] == 3, "I2C register read");
    const std::uint8_t put[1]{9};
    check(b.i2c_write(0x40, 0, put) && reg[0] == 9, "I2C register write");
    check(!b.i2c_read(0x41, 0, got), "absent device does not acknowledge");
    b.i2c[0x40].fault = Board::Fault::stuck;
    check(!b.i2c_read(0x40, 0, got), "stuck bus reports failure");

    // 9600 baud, 10 bits a byte: 1.0417 ms each. The FIFO holds three.
    Board::Serial line{b, 9600.0, 3U};
    const std::uint8_t word[5]{'h', 'e', 'l', 'l', 'o'};
    line.send(word);
    b.run_to(2'000'000);
    check(line.take() == std::uint8_t{'h'} && !line.take(), "one byte after 2 ms");
    b.run_to(20'000'000);
    check(line.overflows == 1U, "FIFO overflow is counted");

    Board::Can can{b, 500e3};
    std::vector<std::uint16_t> order;
    std::vector<Board::Nanos> when;
    can.listen([&](const Board::Frame& f) {
        order.push_back(f.id);
        when.push_back(b.now());
    });
    const auto start = b.now();
    can.send({.id = 0x300, .size = 8U});
    can.send({.id = 0x100, .size = 0U});
    can.send({.id = 0x200, .size = 2U});
    b.run_to(start + 10'000'000);
    check((order == std::vector<std::uint16_t>{0x100, 0x200, 0x300}), "CAN arbitration by id");
    check(when.size() == 3U && when[0] - start == 94'000 && when[2] - start == 94'000 + 126'000 + 222'000, "CAN frame times");

    int runs = 0;
    b.every(1'000'000, [&] {
        ++runs;
        b.busy(runs == 2 ? 2'500'000 : 100'000);
    });
    b.run_to(b.now() + 6'000'000);
    check(b.overruns >= 1U && runs >= 4 && runs <= 6, "an overlong task delays the next one and is counted");
}

}  // namespace

int main()
{
    test_builder();
    test_pins();
    test_buses();
    std::printf("arc lab tests: %s\n", failures == 0 ? "OK" : "FAILED");
    return failures;
}
