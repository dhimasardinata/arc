#pragma once

// Build and run scenarios from C++.
//
// This is a front end, not a second engine: every call appends scenario text,
// and source() returns it. Whatever works here works in a file, and back.

#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "arc/engine/describe.hpp"

namespace arc::lab {

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class World;

// A formula. Arithmetic on it builds a larger formula.
class Expr {
public:
    Expr(const double value)  // NOLINT: numbers convert on purpose
    {
        char cell[40];
        std::snprintf(cell, sizeof(cell), "%.17g", value < 0.0 ? -value : value);
        text_ = value < 0.0 ? "(-" + std::string(cell) + ")" : cell;
    }
    explicit Expr(std::string text)
        : text_(std::move(text))
    {
    }
    [[nodiscard]] const std::string& text() const noexcept
    {
        return text_;
    }

private:
    std::string text_;
};

// A number with a unit, e.g. q(5.5, "W/m2/K").
[[nodiscard]] inline Expr q(const double value, const std::string_view unit)
{
    return Expr{Expr{value}.text() + " " + std::string(unit)};
}

#define ARC_LAB_OPERATOR(sign, word)                                      \
    [[nodiscard]] inline Expr operator sign(const Expr& a, const Expr& b) \
    {                                                                     \
        return Expr{"(" + a.text() + " " word " " + b.text() + ")"};      \
    }
ARC_LAB_OPERATOR(+, "+")
ARC_LAB_OPERATOR(-, "-")
ARC_LAB_OPERATOR(*, "*")
ARC_LAB_OPERATOR(/, "/")
ARC_LAB_OPERATOR(<, "<")
ARC_LAB_OPERATOR(<=, "<=")
ARC_LAB_OPERATOR(>, ">")
ARC_LAB_OPERATOR(>=, ">=")
ARC_LAB_OPERATOR(&&, "and")
ARC_LAB_OPERATOR(||, "or")
#undef ARC_LAB_OPERATOR

[[nodiscard]] inline Expr operator-(const Expr& a)
{
    return Expr{"(-" + a.text() + ")"};
}
[[nodiscard]] inline Expr operator!(const Expr& a)
{
    return Expr{"(not " + a.text() + ")"};
}

// Any engine function: fn("sin", x), fn("clamp", x, 0, 1), fn("normal", 0, s).
template <typename... Args>
[[nodiscard]] Expr fn(const std::string_view name, const Args&... args)
{
    std::string out = std::string(name) + "(";
    bool first = true;
    ((out += (first ? "" : ", ") + Expr{args}.text(), first = false), ...);
    return Expr{out + ")"};
}

[[nodiscard]] inline Expr pick(const Expr& test, const Expr& yes, const Expr& no)
{
    return Expr{"(" + test.text() + " ? " + yes.text() + " : " + no.text() + ")"};
}

inline const Expr now{std::string("time")};

// A named value. Assigning to it inside a handler body records a statement.
class Signal : public Expr {
public:
    Signal(World& world, std::string name)
        : Expr(name)
        , world_(&world)
    {
    }
    Signal(const Signal&) = default;
    Signal& operator=(const Expr& value);
    Signal& operator=(const Signal& value)
    {
        return *this = static_cast<const Expr&>(value);
    }
    Signal& operator+=(const Expr& value)
    {
        return *this = *this + value;
    }
    Signal& operator-=(const Expr& value)
    {
        return *this = *this - value;
    }

private:
    World* world_;
};

class World {
public:
    using Body = std::function<void()>;

    explicit World(const std::string_view title = "untitled")
    {
        line("scenario \"" + std::string(title) + "\"");
    }

    // Loads scenario text instead of building it.
    [[nodiscard]] static World from(std::string source)
    {
        return World{Raw{}, std::move(source)};
    }

    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&& other) noexcept = delete;
    World& operator=(World&&) = delete;

    // ---- building --------------------------------------------------------

    World& seed(const std::uint64_t value)
    {
        seed_ = value;
        return *this;
    }
    World& line(const std::string& text)
    {
        if (program_) {
            throw Error("this world is already running; build it first, then run it");
        }
        source_ += text + "\n";
        return *this;
    }

    Signal param(const std::string& name, const Expr& value)
    {
        return declare("param " + name + " = " + value.text(), name);
    }
    Signal var(const std::string& name, const Expr& value)
    {
        return declare("var " + name + " = " + value.text(), name);
    }
    Signal let(const std::string& name, const Expr& value)
    {
        return declare("let " + name + " = " + value.text(), name);
    }

    // `rate` may mention the state itself through Expr{"name"} or the callback.
    Signal state(const std::string& name, const Expr& start, const std::function<Expr(const Signal&)>& rate)
    {
        const Signal self{*this, name};
        return declare("state " + name + " = " + start.text() + " rate " + rate(self).text(), name);
    }

    World& when(const Expr& test, const Body& body)
    {
        return handler("when " + test.text(), body);
    }
    World& every(const Expr& period, const Body& body)
    {
        return handler("every " + period.text(), body);
    }
    World& at(const Expr& time, const Body& body)
    {
        return handler("at " + time.text(), body);
    }
    World& expect(const Expr& test, const std::string& what)
    {
        return line("expect " + test.text() + " \"" + what + "\"");
    }
    World& measure(const std::string& name, const std::string& kind, const Expr& value)
    {
        return line("measure " + name + " = " + kind + "(" + value.text() + ")");
    }

    void record(const std::string& statement)
    {
        if (!inside_) {
            throw Error("assign to a signal inside when(), every() or at()");
        }
        source_ += "    " + statement + "\n";
    }

    [[nodiscard]] const std::string& source() const noexcept
    {
        return source_;
    }

    // ---- running ---------------------------------------------------------

    engine::World& core()
    {
        if (!world_) {
            auto program = std::make_unique<engine::Program>();
            if (!engine::compile(*program, view(source_))) {
                throw Error(text(program->syntax.fault.text) + " (line " + std::to_string(line_of(program->syntax.fault.at)) + ")");
            }
            program_ = std::move(program);
            world_ = std::make_unique<engine::World>(*program_, seed_ == 0U ? program_->syntax.seed : seed_);
            world_->recording = false;
        }
        return *world_;
    }

    // Runs for a span of simulated time from wherever the world is now.
    void run(const Expr& span)
    {
        run_to(now_ns() + engine::nanos(number(span)));
    }

    void run_to(const std::int64_t when)
    {
        if (core().run(when) == engine::Status::failed) {
            throw Error(text(core().why));
        }
    }

    [[nodiscard]] std::int64_t now_ns()
    {
        return core().core.now;
    }
    [[nodiscard]] double seconds()
    {
        return engine::seconds(now_ns());
    }

    // Reads a stored value in SI units without disturbing the run.
    [[nodiscard]] double get(const std::string& name)
    {
        const auto [symbol, item] = find(name);
        if (!core().stored(symbol)) {
            throw Error("`" + name + "` is computed, not stored; read it through a measure or a var");
        }
        return core().peek(symbol, item);
    }

    // Changes a value in SI units at the next instant.
    void set(const std::string& name, const double value)
    {
        const auto [symbol, item] = find(name);
        if (!core().poke(symbol, item, value, core().core.now + (core().core.begun != 0U ? 1 : 0))) {
            throw Error("`" + name + "` cannot be changed");
        }
    }

    [[nodiscard]] std::string digest()
    {
        engine::Text out{};
        engine::put_hash(out, core().hash());
        return text(out);
    }

    // The report as JSON.
    [[nodiscard]] std::string report()
    {
        engine::Text out{};
        engine::describe_report(*program_, core(), out);
        return text(out);
    }

    [[nodiscard]] std::vector<std::uint8_t> save()
    {
        engine::Vec<engine::u8> image{};
        core().save(image);
        return {image.begin(), image.end()};
    }
    void restore(const std::vector<std::uint8_t>& image)
    {
        if (!core().restore(image.data(), static_cast<engine::u32>(image.size()))) {
            throw Error("this snapshot is damaged or belongs to another scenario");
        }
    }

private:
    struct Raw {};
    World(Raw, std::string source)
        : source_(std::move(source))
    {
    }

    [[nodiscard]] static engine::Str view(const std::string& s)
    {
        return {s.data(), static_cast<engine::u32>(s.size())};
    }
    [[nodiscard]] static std::string text(const engine::Text& t)
    {
        return t.buf.len == 0U ? std::string{} : std::string{t.buf.ptr, t.buf.len};
    }

    [[nodiscard]] std::size_t line_of(const std::size_t at) const
    {
        std::size_t line = 1U;
        for (std::size_t i = 0U; i < at && i < source_.size(); ++i) {
            line += source_[i] == '\n' ? 1U : 0U;
        }
        return line;
    }

    std::pair<engine::u32, engine::u32> find(const std::string& name)
    {
        engine::u32 symbol = 0U;
        engine::u32 item = 0U;
        if (!core().resolve(view(name), symbol, item)) {
            throw Error("nothing is named `" + name + "`");
        }
        return {symbol, item};
    }

    [[nodiscard]] static double number(const Expr& value)
    {
        double out = 0.0;
        engine::Dim dim{};
        if (!engine::parse_value(view(value.text()), out, dim) || !(dim == engine::dim_time || dim.plain())) {
            throw Error("expected a duration such as q(24, \"h\"), not `" + value.text() + "`");
        }
        return out;
    }

    Signal declare(const std::string& text, const std::string& name)
    {
        line(text);
        return Signal{*this, name};
    }

    World& handler(const std::string& head, const Body& body)
    {
        line(head + " {");
        inside_ = true;
        body();
        inside_ = false;
        return line("}");
    }

    std::string source_{};
    std::uint64_t seed_{};
    bool inside_{};
    std::unique_ptr<engine::Program> program_{};
    std::unique_ptr<engine::World> world_{};
};

inline Signal& Signal::operator=(const Expr& value)
{
    world_->record(text() + " = " + value.text());
    return *this;
}

namespace literals {

#define ARC_LAB_UNIT(name)                                                      \
    [[nodiscard]] inline Expr operator""_##name(const unsigned long long value) \
    {                                                                           \
        return q(static_cast<double>(value), #name);                            \
    }                                                                           \
    [[nodiscard]] inline Expr operator""_##name(const long double value)        \
    {                                                                           \
        return q(static_cast<double>(value), #name);                            \
    }
ARC_LAB_UNIT(degC)
ARC_LAB_UNIT(K)
ARC_LAB_UNIT(ms)
ARC_LAB_UNIT(s)
ARC_LAB_UNIT(min)
ARC_LAB_UNIT(h)
ARC_LAB_UNIT(day)
ARC_LAB_UNIT(m)
ARC_LAB_UNIT(kg)
ARC_LAB_UNIT(V)
ARC_LAB_UNIT(A)
ARC_LAB_UNIT(W)
ARC_LAB_UNIT(kW)
ARC_LAB_UNIT(J)
ARC_LAB_UNIT(ohm)
ARC_LAB_UNIT(Hz)
#undef ARC_LAB_UNIT

}  // namespace literals

}  // namespace arc::lab
