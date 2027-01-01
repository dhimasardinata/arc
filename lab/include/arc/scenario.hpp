#pragma once
namespace arc::lab {

inline constexpr unsigned input_limit = 512;
inline constexpr unsigned max_hours = 168;

// One description drives range validation and the text format.
struct Scenario {
    unsigned hours = 24;
    unsigned seed = 42;
    unsigned initial_c = 22;
    unsigned initial_rh = 72;
    unsigned peak_c = 27;
    unsigned target_c = 28;
    unsigned noise_mc = 200;
    unsigned delay_s = 20;
    unsigned fan_w = 180;
    unsigned failure_min = 720;
    unsigned outage_min = 0;
    bool operator==(const Scenario&) const = default;
};
struct Field {
    const char* key;
    unsigned Scenario::*member;
    unsigned low, high;
};
inline constexpr Field fields[] = {
    {"hours", &Scenario::hours, 1, max_hours},
    {"seed", &Scenario::seed, 0, 0xffffffffU},
    {"initial_c", &Scenario::initial_c, 5, 45},
    {"initial_rh", &Scenario::initial_rh, 10, 100},
    {"peak_c", &Scenario::peak_c, 15, 40},
    {"target_c", &Scenario::target_c, 16, 40},
    {"noise_mc", &Scenario::noise_mc, 0, 2000},
    {"delay_s", &Scenario::delay_s, 0, 300},
    {"fan_w", &Scenario::fan_w, 10, 1000},
    {"failure_min", &Scenario::failure_min, 0, max_hours * 60},
    {"outage_min", &Scenario::outage_min, 0, max_hours * 60}};
inline unsigned invalid_line(const Scenario& s) noexcept
{
    unsigned line = 1;
    for (auto f : fields) {
        ++line;
        if (s.*f.member < f.low || s.*f.member > f.high)
            return line;
    }
    if (s.outage_min && s.failure_min >= s.hours * 60)
        return 11;
    return 0;
}

// Return the offending 1-based line. Do not publish a partial scenario.
[[nodiscard]] inline unsigned parse(const char* data, unsigned length, Scenario& out) noexcept
{
    if (!data || length > input_limit)
        return 1;
    unsigned pos = 0;
    auto match = [&](const char* literal) {
        while (*literal) {
            if (pos == length || data[pos++] != *literal++)
                return false;
        }
        return true;
    };
    auto newline = [&] {
        if (pos == length)
            return true;
        if (data[pos] == '\r')
            ++pos;
        return match("\n");
    };
    if (!match("arc.greenhouse/1") || !newline())
        return 1;
    Scenario s;
    unsigned line = 1;
    for (auto field : fields) {
        ++line;
        if (!match(field.key) || !match("="))
            return line;
        unsigned begin = pos;
        unsigned x = 0;
        while (pos < length && data[pos] >= '0' && data[pos] <= '9') {
            unsigned digit = data[pos++] - '0';
            if (x > (0xffffffffU - digit) / 10)
                return line;
            x = x * 10 + digit;
        }
        if (begin == pos || !newline())
            return line;
        s.*field.member = x;
    }
    if (pos != length)
        return line + 1;
    if (auto error = invalid_line(s))
        return error;
    out = s;
    return 0;
}

}  // namespace arc::lab
