#pragma once

// A virtual board: run firmware logic against a simulated world.
//
// Fidelity: behavioural and timing-aware. Bus transfers take the time their
// bits take, converters quantise, devices can fail. Code itself takes no
// simulated time unless the task says so with busy(). Nothing here predicts how
// long real silicon takes.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "arc/lab/world.hpp"

namespace arc::lab {

class Board {
public:
    using Nanos = std::int64_t;
    using Job = std::function<void()>;

    explicit Board(World& world)
        : world_(world)
    {
    }
    Board(const Board&) = delete;
    Board& operator=(const Board&) = delete;

    // ---- time ------------------------------------------------------------

    [[nodiscard]] Nanos now() const noexcept
    {
        return now_;
    }

    void after(const Nanos wait, Job job)
    {
        jobs_.emplace(std::pair{now_ + std::max<Nanos>(wait, 0), order_++}, std::move(job));
    }

    // A periodic task. If a run overstays its period the next one starts late
    // and `overruns` counts it, as a watchdog would.
    void every(const Nanos period, Job job)
    {
        if (period <= 0) {
            throw Error("a task period must be positive");
        }
        loop(now_, period, std::move(job));
    }

    // Spends simulated time inside a task, like a busy CPU.
    void busy(const Nanos span)
    {
        debt_ += std::max<Nanos>(span, 0);
    }

    std::uint64_t overruns{};

    // Runs world and firmware together up to an absolute time.
    void run_to(const Nanos end)
    {
        for (;;) {
            const Nanos next = jobs_.empty() ? end : std::min(end, jobs_.begin()->first.first);
            advance(next);
            if (jobs_.empty() || jobs_.begin()->first.first > end) {
                return;
            }
            auto job = std::move(jobs_.begin()->second);
            jobs_.erase(jobs_.begin());
            job();
        }
    }

    // ---- pins ------------------------------------------------------------

    void output(const int pin, const std::string& name)
    {
        out_[pin] = name;
    }
    void input(const int pin, const std::string& name)
    {
        in_[pin] = name;
    }

    void write(const int pin, const bool level)
    {
        set(at(out_, pin, "output"), level ? 1.0 : 0.0);
    }
    [[nodiscard]] bool read(const int pin)
    {
        return world_.get(at(in_, pin, "input")) != 0.0;
    }

    // Runs `job` at the event that raises the pin. Conditions that are formulas
    // should be latched into a var by the scenario with `when`.
    void on_rise(const int pin, Job job)
    {
        irqs_.push_back(Irq{at(in_, pin, "input"), std::move(job), read(pin)});
    }

    // ---- converters ------------------------------------------------------

    // Maps `low..high` in SI units onto the full code range.
    struct Range {
        double low{};
        double high{};
        unsigned bits{12U};
    };

    void adc(const int channel, const std::string& name, const Range& range)
    {
        adc_[channel] = {name, checked(range)};
    }
    void dac(const int channel, const std::string& name, const Range& range)
    {
        dac_[channel] = {name, checked(range)};
    }

    [[nodiscard]] std::uint32_t sample(const int channel)
    {
        const auto& [name, r] = at(adc_, channel, "ADC");
        const double top = std::ldexp(1.0, static_cast<int>(r.bits)) - 1.0;
        const double x = (world_.get(name) - r.low) / (r.high - r.low);
        return static_cast<std::uint32_t>(std::clamp(std::floor(x * top + 0.5), 0.0, top));
    }
    [[nodiscard]] double volts(const int channel)
    {
        const auto& r = at(adc_, channel, "ADC").second;
        return r.low + (r.high - r.low) * sample(channel) / (std::ldexp(1.0, static_cast<int>(r.bits)) - 1.0);
    }
    // Sets a DAC or an averaged PWM duty by code.
    void drive(const int channel, const std::uint32_t code)
    {
        const auto& [name, r] = at(dac_, channel, "DAC");
        const double top = std::ldexp(1.0, static_cast<int>(r.bits)) - 1.0;
        set(name, r.low + (r.high - r.low) * std::min<double>(code, top) / top);
    }

    // ---- buses -----------------------------------------------------------

    enum class Fault { none,
                       absent,
                       stuck };

    // An I2C device with byte registers and auto-increment.
    struct Device {
        std::function<std::uint8_t(std::uint8_t)> read;
        std::function<void(std::uint8_t, std::uint8_t)> write;
        Fault fault{Fault::none};
    };

    double i2c_hz{400e3};
    std::map<std::uint8_t, Device> i2c{};

    // False means no acknowledge, or a bus held low. Time passes either way.
    [[nodiscard]] bool i2c_read(const std::uint8_t address, const std::uint8_t reg, const std::span<std::uint8_t> out)
    {
        const auto it = i2c.find(address);
        busy(clocks((3U + out.size()) * 9U + 3U, i2c_hz));
        if (it == i2c.end() || it->second.fault != Fault::none || !it->second.read) {
            return false;
        }
        for (std::size_t i = 0U; i < out.size(); ++i) {
            out[i] = it->second.read(static_cast<std::uint8_t>(reg + i));
        }
        return true;
    }
    [[nodiscard]] bool i2c_write(const std::uint8_t address, const std::uint8_t reg, const std::span<const std::uint8_t> in)
    {
        const auto it = i2c.find(address);
        busy(clocks((2U + in.size()) * 9U + 2U, i2c_hz));
        if (it == i2c.end() || it->second.fault != Fault::none || !it->second.write) {
            return false;
        }
        for (std::size_t i = 0U; i < in.size(); ++i) {
            it->second.write(static_cast<std::uint8_t>(reg + i), in[i]);
        }
        return true;
    }

    // SPI: a device answers each byte as it is clocked.
    double spi_hz{10e6};
    std::map<int, std::function<std::uint8_t(std::uint8_t)>> spi{};

    void spi_swap(const int select, const std::span<const std::uint8_t> out, const std::span<std::uint8_t> in)
    {
        const auto it = spi.find(select);
        busy(clocks(out.size() * 8U, spi_hz));
        for (std::size_t i = 0U; i < out.size(); ++i) {
            const std::uint8_t got = it == spi.end() ? std::uint8_t{0xff} : it->second(out[i]);
            if (i < in.size()) {
                in[i] = got;
            }
        }
    }

    // One direction of a UART: 8N1 framing, a bounded receive FIFO.
    class Serial {
    public:
        Serial(Board& board, const double baud, const std::size_t depth)
            : board_(board)
            , baud_(baud)
            , depth_(depth)
        {
        }
        void send(const std::span<const std::uint8_t> bytes)
        {
            for (const auto byte : bytes) {
                free_ = std::max(free_, board_.now_) + clocks(10U, baud_);
                if (broken) {
                    continue;
                }
                board_.after(free_ - board_.now_, [this, byte] {
                    if (fifo_.size() >= depth_) {
                        ++overflows;
                        return;
                    }
                    fifo_.push_back(byte);
                    if (on_byte) {
                        on_byte();
                    }
                });
            }
        }
        [[nodiscard]] std::optional<std::uint8_t> take()
        {
            if (fifo_.empty()) {
                return std::nullopt;
            }
            const auto byte = fifo_.front();
            fifo_.pop_front();
            return byte;
        }
        std::function<void()> on_byte{};
        std::uint64_t overflows{};
        bool broken{};

    private:
        Board& board_;
        double baud_;
        std::size_t depth_;
        Nanos free_{};
        std::deque<std::uint8_t> fifo_{};
    };

    // Classic CAN with 11-bit identifiers: the lowest pending id wins the bus.
    // Frame time uses nominal length without stuff bits.
    struct Frame {
        std::uint16_t id{};
        std::uint8_t size{};
        std::array<std::uint8_t, 8> data{};
    };
    class Can {
    public:
        Can(Board& board, const double rate)
            : board_(board)
            , rate_(rate)
        {
        }
        void listen(std::function<void(const Frame&)> fn)
        {
            nodes_.push_back(std::move(fn));
        }
        void send(const Frame& frame)
        {
            if (frame.id > 0x7ffU || frame.size > 8U) {
                throw Error("a classic CAN frame has an 11-bit id and at most 8 bytes");
            }
            waiting_.emplace(frame.id, frame);
            if (!active_) {
                active_ = true;
                // Nodes that start in the same instant arbitrate together.
                board_.after(0, [this] { next(); });
            }
        }
        bool off{};
        std::uint64_t lost{};

    private:
        void next()
        {
            if (waiting_.empty()) {
                active_ = false;
                return;
            }
            const Frame frame = waiting_.begin()->second;
            waiting_.erase(waiting_.begin());
            board_.after(clocks(47U + 8U * frame.size, rate_), [this, frame] {
                if (off) {
                    ++lost;
                } else {
                    for (const auto& node : nodes_) {
                        node(frame);
                    }
                }
                next();
            });
        }
        Board& board_;
        double rate_;
        std::multimap<std::uint16_t, Frame> waiting_{};
        std::vector<std::function<void(const Frame&)>> nodes_{};
        bool active_{};
    };

    [[nodiscard]] static Nanos clocks(const std::size_t count, const double rate)
    {
        return static_cast<Nanos>(std::ceil(static_cast<double>(count) / rate * 1e9));
    }

private:
    struct Irq {
        std::string name;
        Job job;
        bool level{};
    };

    template <typename T>
    static const T& at(const std::map<int, T>& table, const int key, const char* what)
    {
        const auto it = table.find(key);
        if (it == table.end()) {
            throw Error(std::string(what) + " " + std::to_string(key) + " is not connected");
        }
        return it->second;
    }

    static Range checked(const Range& range)
    {
        if (!(range.high > range.low) || range.bits == 0U || range.bits > 24U) {
            throw Error("a converter needs low < high and 1 to 24 bits");
        }
        return range;
    }

    void set(const std::string& name, const double value)
    {
        world_.set(name, value);
    }

    void loop(const Nanos due, const Nanos period, Job job)
    {
        jobs_.emplace(std::pair{std::max(due, now_), order_++}, [this, due, period, job = std::move(job)]() mutable {
            debt_ = 0;
            job();
            const Nanos done = now_ + debt_;
            Nanos next = due + period;
            if (done > next) {
                ++overruns;
                next = done;
            }
            loop(next, period, std::move(job));
        });
    }

    void advance(const Nanos to)
    {
        if (irqs_.empty()) {
            world_.run_to(to);
            now_ = to;
            return;
        }
        // Step event by event so an edge is seen at the instant it happens.
        auto& core = world_.core();
        for (;;) {
            const auto status = core.run(to, 1U);
            if (status == engine::Status::failed) {
                world_.run_to(to);
            }
            now_ = std::max(now_, core.core.now);
            for (auto& irq : irqs_) {
                const bool level = world_.get(irq.name) != 0.0;
                if (level && !irq.level) {
                    irq.level = true;
                    irq.job();
                }
                irq.level = level;
            }
            if (status != engine::Status::budget) {
                break;
            }
        }
        now_ = to;
    }

    World& world_;
    Nanos now_{};
    Nanos debt_{};
    std::uint64_t order_{};
    std::map<std::pair<Nanos, std::uint64_t>, Job> jobs_{};
    std::map<int, std::string> out_{};
    std::map<int, std::string> in_{};
    std::map<int, std::pair<std::string, Range>> adc_{};
    std::map<int, std::pair<std::string, Range>> dac_{};
    std::vector<Irq> irqs_{};
};

}  // namespace arc::lab
