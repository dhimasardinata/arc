#pragma once

// Counter-based randomness: draw n of stream s is a pure function of
// (seed, s, n). Streams are keyed by name, so adding a component to a scenario
// does not disturb the noise seen by the others, and a snapshot only has to
// carry counters.

#include "arc/engine/math.hpp"

namespace arc::engine::random {

[[nodiscard]] constexpr u64 mix(u64 x) noexcept
{
    x ^= x >> 30U;
    x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27U;
    x *= 0x94d049bb133111ebULL;
    return x ^ (x >> 31U);
}

[[nodiscard]] constexpr u64 fold(const u64 state, const u64 value) noexcept
{
    return mix((state ^ value) + 0x9e3779b97f4a7c15ULL);
}

[[nodiscard]] constexpr u64 hash(const Str text, u64 state = 0xcbf29ce484222325ULL) noexcept
{
    for (u32 i = 0U; i < text.len; ++i) {
        state = (state ^ static_cast<u8>(text.ptr[i])) * 0x100000001b3ULL;
    }
    return mix(state);
}

// Uniform on the open interval (0, 1): never 0 and never 1.
[[nodiscard]] constexpr double unit(const u64 seed, const u64 stream, const u64 draw) noexcept
{
    const u64 raw = fold(fold(seed, stream), draw);
    return (static_cast<double>(raw >> 12U) + 0.5) * 2.220446049250313e-16;
}

}  // namespace arc::engine::random
