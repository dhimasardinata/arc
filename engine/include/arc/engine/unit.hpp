#pragma once

// Physical units. Values are stored in SI; a unit is a dimension plus an affine
// map onto SI. Data size (bit) is a base dimension, so a bandwidth cannot be
// added to a frequency by mistake.

#include "arc/engine/math.hpp"

namespace arc::engine {

// Exponents of m, kg, s, A, K, mol, bit, in half steps so sqrt() stays exact.
struct Dim {
    signed char half[7]{};

    [[nodiscard]] constexpr bool operator==(const Dim& other) const noexcept
    {
        for (u32 i = 0U; i < 7U; ++i) {
            if (half[i] != other.half[i]) {
                return false;
            }
        }
        return true;
    }
    [[nodiscard]] constexpr bool plain() const noexcept
    {
        return *this == Dim{};
    }
};

[[nodiscard]] constexpr Dim blend(const Dim& a, const Dim& b, const i32 sign) noexcept
{
    Dim out{};
    for (u32 i = 0U; i < 7U; ++i) {
        // Saturates: an absurd power must not wrap around to a plain number.
        out.half[i] = static_cast<signed char>(least(127, most(-127, a.half[i] + sign * b.half[i])));
    }
    return out;
}

struct Unit {
    Dim dim{};
    double scale{1.0};
    double shift{};  // SI = value * scale + shift
};

struct NamedUnit {
    Str name;
    signed char e[7];
    double scale;
    double shift;
    bool prefix;
};

inline constexpr NamedUnit unit_table[] = {
    {"m", {1, 0, 0, 0, 0, 0, 0}, 1.0, 0.0, true},
    {"g", {0, 1, 0, 0, 0, 0, 0}, 1e-3, 0.0, true},
    {"s", {0, 0, 1, 0, 0, 0, 0}, 1.0, 0.0, true},
    {"A", {0, 0, 0, 1, 0, 0, 0}, 1.0, 0.0, true},
    {"K", {0, 0, 0, 0, 1, 0, 0}, 1.0, 0.0, true},
    {"mol", {0, 0, 0, 0, 0, 1, 0}, 1.0, 0.0, true},
    {"bit", {0, 0, 0, 0, 0, 0, 1}, 1.0, 0.0, true},
    {"B", {0, 0, 0, 0, 0, 0, 1}, 8.0, 0.0, true},
    {"bps", {0, 0, -1, 0, 0, 0, 1}, 1.0, 0.0, true},
    {"min", {0, 0, 1, 0, 0, 0, 0}, 60.0, 0.0, false},
    {"h", {0, 0, 1, 0, 0, 0, 0}, 3600.0, 0.0, false},
    {"day", {0, 0, 1, 0, 0, 0, 0}, 86400.0, 0.0, false},
    {"degC", {0, 0, 0, 0, 1, 0, 0}, 1.0, 273.15, false},
    {"Hz", {0, 0, -1, 0, 0, 0, 0}, 1.0, 0.0, true},
    {"rpm", {0, 0, -1, 0, 0, 0, 0}, 0.10471975511965977, 0.0, false},
    {"rad", {0, 0, 0, 0, 0, 0, 0}, 1.0, 0.0, true},
    {"deg", {0, 0, 0, 0, 0, 0, 0}, 0.017453292519943295, 0.0, false},
    {"%", {0, 0, 0, 0, 0, 0, 0}, 0.01, 0.0, false},
    {"ppm", {0, 0, 0, 0, 0, 0, 0}, 1e-6, 0.0, false},
    {"N", {1, 1, -2, 0, 0, 0, 0}, 1.0, 0.0, true},
    {"Pa", {-1, 1, -2, 0, 0, 0, 0}, 1.0, 0.0, true},
    {"bar", {-1, 1, -2, 0, 0, 0, 0}, 1e5, 0.0, true},
    {"J", {2, 1, -2, 0, 0, 0, 0}, 1.0, 0.0, true},
    {"Wh", {2, 1, -2, 0, 0, 0, 0}, 3600.0, 0.0, true},
    {"W", {2, 1, -3, 0, 0, 0, 0}, 1.0, 0.0, true},
    {"V", {2, 1, -3, -1, 0, 0, 0}, 1.0, 0.0, true},
    {"ohm", {2, 1, -3, -2, 0, 0, 0}, 1.0, 0.0, true},
    {"F", {-2, -1, 4, 2, 0, 0, 0}, 1.0, 0.0, true},
    {"H", {2, 1, -2, -2, 0, 0, 0}, 1.0, 0.0, true},
    {"C", {0, 0, 1, 1, 0, 0, 0}, 1.0, 0.0, true},
    {"Ah", {0, 0, 1, 1, 0, 0, 0}, 3600.0, 0.0, true},
    {"L", {3, 0, 0, 0, 0, 0, 0}, 1e-3, 0.0, true},
};

[[nodiscard]] constexpr double prefix(const char c) noexcept
{
    switch (c) {
        case 'n':
            return 1e-9;
        case 'u':
            return 1e-6;
        case 'm':
            return 1e-3;
        case 'c':
            return 1e-2;
        case 'k':
            return 1e3;
        case 'M':
            return 1e6;
        case 'G':
            return 1e9;
        case 'T':
            return 1e12;
        default:
            return 0.0;
    }
}

[[nodiscard]] inline bool atom(const Str name, Unit& out) noexcept
{
    const auto load = [&out](const NamedUnit& unit, const double factor) {
        for (u32 i = 0U; i < 7U; ++i) {
            out.dim.half[i] = static_cast<signed char>(2 * unit.e[i]);
        }
        out.scale = unit.scale * factor;
        out.shift = unit.shift;
    };
    for (const auto& unit : unit_table) {
        if (unit.name == name) {
            load(unit, 1.0);
            return true;
        }
    }
    if (name.len < 2U || prefix(name.ptr[0]) == 0.0) {
        return false;
    }
    const Str rest{name.ptr + 1, name.len - 1U};
    for (const auto& unit : unit_table) {
        if (unit.prefix && unit.name == rest) {
            load(unit, prefix(name.ptr[0]));
            return true;
        }
    }
    return false;
}

[[nodiscard]] constexpr bool letter(const char c) noexcept
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

[[nodiscard]] constexpr bool digit(const char c) noexcept
{
    return c >= '0' && c <= '9';
}

// Parses `W/m2/K`, `J/(kg*K)`, `m^3/s`, `1/s`. No blanks inside a unit.
struct UnitReader {
    Str text{};
    u32 at{};
    u32 depth{};

    [[nodiscard]] char peek() const noexcept
    {
        return at < text.len ? text.ptr[at] : '\0';
    }

    [[nodiscard]] bool factor(Unit& out) noexcept
    {
        if (peek() == '(') {
            if (++depth > 8U) {
                return false;
            }
            ++at;
            if (!product(out) || peek() != ')') {
                return false;
            }
            ++at;
            --depth;
        } else if (peek() == '1') {
            ++at;
            out = Unit{};
            return true;
        } else {
            const u32 from = at;
            while (letter(peek()) || peek() == '%') {
                ++at;
            }
            if (from == at || !atom(Str{text.ptr + from, at - from}, out)) {
                return false;
            }
        }
        i32 power = 1;
        if (peek() == '^') {
            ++at;
            if (!digit(peek())) {
                return false;
            }
        }
        if (digit(peek())) {
            power = peek() - '0';
            ++at;
            if (power == 0) {
                return false;
            }
        }
        if (power != 1) {
            const Unit base = out;
            for (i32 i = 1; i < power; ++i) {
                out.dim = blend(out.dim, base.dim, 1);
                out.scale *= base.scale;
            }
            out.shift = 0.0;
        }
        return true;
    }

    [[nodiscard]] bool product(Unit& out) noexcept
    {
        if (!factor(out)) {
            return false;
        }
        while (peek() == '*' || peek() == '/') {
            const bool over = peek() == '/';
            ++at;
            Unit next{};
            if (!factor(next)) {
                return false;
            }
            out.dim = blend(out.dim, next.dim, over ? -1 : 1);
            out.scale = over ? out.scale / next.scale : out.scale * next.scale;
            out.shift = 0.0;
        }
        return true;
    }
};

[[nodiscard]] inline bool parse_unit(const Str text, Unit& out) noexcept
{
    UnitReader reader{.text = text};
    return reader.product(out) && reader.at == text.len;
}

// Writes a readable unit for a dimension: `W`, `J/K`, or base units.
inline void put_dim(Text& out, const Dim& dim) noexcept
{
    if (dim.plain()) {
        return;
    }
    constexpr Str good[] = {"m", "kg", "s", "A", "K", "mol", "bit", "W", "J", "V", "ohm", "Hz", "bps", "Pa", "N", "F", "H", "C", "J/K", "W/K", "m/s", "m3", "m3/s", "K/s", "kg/s", "W/m2"};
    for (const auto name : good) {
        Unit unit{};
        if (parse_unit(name, unit) && unit.dim == dim) {
            out.put(name);
            return;
        }
    }
    constexpr Str base[7] = {"m", "kg", "s", "A", "K", "mol", "bit"};
    bool first = true;
    for (u32 side = 0U; side < 2U; ++side) {
        const bool above = side == 0U;
        for (u32 i = 0U; i < 7U; ++i) {
            const i32 power = dim.half[i];
            if (power == 0 || (power > 0) != above) {
                continue;
            }
            if (!above) {
                out.put(Str{first ? "1/" : "/"});
            } else if (!first) {
                out.put('*');
            }
            first = false;
            out.put(base[i]);
            const i32 size = power < 0 ? -power : power;
            if (size != 2) {
                if (size % 2 == 0) {
                    out.put(static_cast<u64>(size / 2));
                } else {
                    out.put('^').put(static_cast<double>(size) / 2.0);
                }
            }
        }
    }
}

// Decimal text to double. Exact rounding for up to 15 digits and |exp| <= 22.
[[nodiscard]] inline bool parse_number(const Str text, u32& at, double& out) noexcept
{
    u64 whole = 0U;
    i32 exp = 0;
    u32 seen = 0U;
    const auto peek = [&](const u32 ahead) { return at + ahead < text.len ? text.ptr[at + ahead] : '\0'; };
    const auto digits = [&](const i32 step) {
        while (digit(peek(0U)) || (peek(0U) == '_' && digit(peek(1U)))) {
            if (peek(0U) != '_') {
                if (whole < 100000000000000000ULL) {
                    whole = whole * 10U + static_cast<u64>(peek(0U) - '0');
                    exp += step;
                } else {
                    exp += step + 1;
                }
                ++seen;
            }
            ++at;
        }
    };
    digits(0);
    if (peek(0U) == '.' && digit(peek(1U))) {
        ++at;
        digits(-1);
    }
    if (seen == 0U) {
        return false;
    }
    if ((peek(0U) == 'e' || peek(0U) == 'E') && (digit(peek(1U)) || ((peek(1U) == '-' || peek(1U) == '+') && digit(peek(2U))))) {
        ++at;
        const bool minus = peek(0U) == '-';
        if (!digit(peek(0U))) {
            ++at;
        }
        i32 power = 0;
        while (digit(peek(0U))) {
            power = least(power * 10 + (peek(0U) - '0'), 9999);
            ++at;
        }
        exp += minus ? -power : power;
    }
    auto value = static_cast<double>(whole);
    for (; exp > 0 && value != 0.0 && finite(value); exp -= least(exp, 22)) {
        value *= math::pow(10.0, least(exp, 22));
    }
    for (; exp < 0 && value != 0.0; exp += least(-exp, 22)) {
        value /= math::pow(10.0, least(-exp, 22));
    }
    out = value;
    return finite(value);
}

}  // namespace arc::engine
