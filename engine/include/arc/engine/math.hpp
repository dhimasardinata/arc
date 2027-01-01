#pragma once

// Elementary functions built only from + - * / sqrt and integer operations.
//
// IEEE-754 fixes the result of those operations exactly, so every function here
// returns the same bits on every conforming target. libm gives no such promise.
// Measured error bounds are recorded by tests/engine_test.cpp.

#include "arc/engine/base.hpp"

namespace arc::engine::math {

inline constexpr double pi = 3.14159265358979323846;
inline constexpr double ln2_hi = 6.93147180369123816490e-01;
inline constexpr double ln2_lo = 1.90821492927058770002e-10;
inline constexpr double inf = __builtin_inf();

[[nodiscard]] inline double sqrt(const double x) noexcept
{
    return x < 0.0 ? __builtin_nan("") : __builtin_sqrt(x);
}

[[nodiscard]] constexpr double abs(const double x) noexcept
{
    return real(bits(x) & 0x7fffffffffffffffULL);
}

[[nodiscard]] constexpr double floor(const double x) noexcept
{
    if (!(abs(x) < 4503599627370496.0)) {
        return x;
    }
    const auto whole = static_cast<double>(static_cast<i64>(x));
    return whole > x ? whole - 1.0 : whole;
}

[[nodiscard]] constexpr double round(const double x) noexcept
{
    // Adding 0.5 first would round twice; the distance to the floor is exact.
    const double down = floor(abs(x));
    const double out = abs(x) - down >= 0.5 ? down + 1.0 : down;
    return x < 0.0 ? -out : out;
}

// Floored modulo: the result takes the sign of y.
[[nodiscard]] constexpr double mod(const double x, const double y) noexcept
{
    const double out = x - y * floor(x / y);
    return out == y ? 0.0 : out;
}

// 2^k for k in the normal range.
[[nodiscard]] constexpr double exp2i(const i32 k) noexcept
{
    return real(static_cast<u64>(k + 1023) << 52U);
}

// (e^r - 1) for |r| <= ln(2)/2, Taylor to r^14: truncation below 2^-58.
[[nodiscard]] constexpr double expm1_core(const double r) noexcept
{
    double p = 1.0 / 87178291200.0;
    p = p * r + 1.0 / 6227020800.0;
    p = p * r + 1.0 / 479001600.0;
    p = p * r + 1.0 / 39916800.0;
    p = p * r + 1.0 / 3628800.0;
    p = p * r + 1.0 / 362880.0;
    p = p * r + 1.0 / 40320.0;
    p = p * r + 1.0 / 5040.0;
    p = p * r + 1.0 / 720.0;
    p = p * r + 1.0 / 120.0;
    p = p * r + 1.0 / 24.0;
    p = p * r + 1.0 / 6.0;
    p = p * r + 0.5;
    return r + r * r * p;
}

[[nodiscard]] constexpr double exp(const double x) noexcept
{
    if (x != x) {
        return x;
    }
    if (x > 709.782712893384) {
        return inf;
    }
    if (x < -745.2) {
        return 0.0;
    }
    const auto k = static_cast<i32>(floor(x * 1.44269504088896340736 + 0.5));
    const double r = (x - k * ln2_hi) - k * ln2_lo;
    const double y = 1.0 + expm1_core(r);
    if (k >= -1021 && k <= 1023) {
        return y * exp2i(k);
    }
    return k > 0 ? y * exp2i(k - 1) * 2.0 : y * exp2i(k + 60) * exp2i(-60);
}

[[nodiscard]] constexpr double expm1(const double x) noexcept
{
    return abs(x) < 0.34 ? expm1_core(x) : exp(x) - 1.0;
}

[[nodiscard]] constexpr double log(double x) noexcept
{
    if (x != x || x < 0.0) {
        return __builtin_nan("");
    }
    if (x == 0.0) {
        return -inf;
    }
    if (x == inf) {
        return x;
    }
    i32 k = 0;
    if (x < 2.2250738585072014e-308) {
        x *= 18014398509481984.0;
        k = -54;
    }
    u64 raw = bits(x);
    k += static_cast<i32>(raw >> 52U) - 1023;
    raw = (raw & 0x000fffffffffffffULL) | 0x3ff0000000000000ULL;
    double m = real(raw);
    if (m > 1.41421356237309504880) {
        m *= 0.5;
        ++k;
    }
    // log(m) = 2 atanh(s), with s = f/(2+f) and |s| <= 0.1716.
    const double f = m - 1.0;
    const double s = f / (2.0 + f);
    const double z = s * s;
    double p = 2.0 / 23.0;
    p = p * z + 2.0 / 21.0;
    p = p * z + 2.0 / 19.0;
    p = p * z + 2.0 / 17.0;
    p = p * z + 2.0 / 15.0;
    p = p * z + 2.0 / 13.0;
    p = p * z + 2.0 / 11.0;
    p = p * z + 2.0 / 9.0;
    p = p * z + 2.0 / 7.0;
    p = p * z + 2.0 / 5.0;
    p = p * z + 2.0 / 3.0;
    const double half = 0.5 * f * f;
    return k * ln2_hi - ((half - (s * (half + z * p) + k * ln2_lo)) - f);
}

[[nodiscard]] constexpr double log10(const double x) noexcept
{
    return log(x) * 0.43429448190325182765;
}

[[nodiscard]] constexpr double sin_core(const double x) noexcept
{
    const double z = x * x;
    double p = 1.0 / 355687428096000.0;
    p = p * z - 1.0 / 1307674368000.0;
    p = p * z + 1.0 / 6227020800.0;
    p = p * z - 1.0 / 39916800.0;
    p = p * z + 1.0 / 362880.0;
    p = p * z - 1.0 / 5040.0;
    p = p * z + 1.0 / 120.0;
    p = p * z - 1.0 / 6.0;
    return x + x * z * p;
}

[[nodiscard]] constexpr double cos_core(const double x) noexcept
{
    const double z = x * x;
    double p = -1.0 / 6402373705728000.0;
    p = p * z + 1.0 / 20922789888000.0;
    p = p * z - 1.0 / 87178291200.0;
    p = p * z + 1.0 / 479001600.0;
    p = p * z - 1.0 / 3628800.0;
    p = p * z + 1.0 / 40320.0;
    p = p * z - 1.0 / 720.0;
    p = p * z + 1.0 / 24.0;
    return 1.0 - (0.5 * z - z * z * p);
}

// Three-part Cody-Waite reduction. Accurate for |x| below about 1e6 radians;
// larger arguments stay deterministic but lose precision gradually.
[[nodiscard]] constexpr double wave(const double x, const u32 shift) noexcept
{
    if (!finite(x) || abs(x) > 1e9) {
        return __builtin_nan("");
    }
    const double n = floor(x * 0.63661977236758134308 + 0.5);
    const double r = ((x - n * 1.57079632673412561417) - n * 6.07710050630396597660e-11) - n * 2.02226624879595063154e-21;
    const auto q = (static_cast<u64>(static_cast<i64>(n)) + shift) & 3U;
    const double y = (q & 1U) != 0U ? cos_core(r) : sin_core(r);
    return (q & 2U) != 0U ? -y : y;
}

[[nodiscard]] constexpr double sin(const double x) noexcept
{
    return wave(x, 0U);
}

[[nodiscard]] constexpr double cos(const double x) noexcept
{
    return wave(x, 1U);
}

[[nodiscard]] constexpr double tanh(const double x) noexcept
{
    if (abs(x) > 20.0) {
        return x < 0.0 ? -1.0 : 1.0;
    }
    const double e = expm1(2.0 * x);
    return e / (e + 2.0);
}

[[nodiscard]] constexpr double pow(const double x, const double y) noexcept
{
    if (y == 0.0) {
        return 1.0;
    }
    if (floor(y) == y && abs(y) <= 64.0) {
        auto n = static_cast<u32>(abs(y));
        double base = x;
        double out = 1.0;
        for (; n != 0U; n >>= 1U) {
            if ((n & 1U) != 0U) {
                out *= base;
            }
            base *= base;
        }
        return y < 0.0 ? 1.0 / out : out;
    }
    if (x == 0.0) {
        return y > 0.0 ? 0.0 : inf;
    }
    if (x < 0.0 && floor(y) == y) {
        const double size = exp(y * log(-x));
        return mod(y, 2.0) == 1.0 ? -size : size;
    }
    return exp(y * log(x));
}

// Inverse normal CDF: Wichura, algorithm AS 241 (PPND16), |error| about 1e-16.
[[nodiscard]] inline double probit(const double p) noexcept
{
    const double q = p - 0.5;
    if (abs(q) <= 0.425) {
        const double r = 0.180625 - q * q;
        return q * (((((((2.5090809287301226727e3 * r + 3.3430575583588128105e4) * r + 6.7265770927008700853e4) * r + 4.5921953931549871457e4) * r + 1.3731693765509461125e4) * r + 1.9715909503065514427e3) * r + 1.3314166789178437745e2) * r + 3.3871328727963666080e0) / (((((((5.2264952788528545610e3 * r + 2.8729085735721942674e4) * r + 3.9307895800092710610e4) * r + 2.1213794301586595867e4) * r + 5.3941960214247511077e3) * r + 6.8718700749205790830e2) * r + 4.2313330701600911252e1) * r + 1.0);
    }
    double r = sqrt(-log(q < 0.0 ? p : 1.0 - p));
    double out = 0.0;
    if (r <= 5.0) {
        r -= 1.6;
        out = (((((((7.74545014278341407640e-4 * r + 2.27238449892691845833e-2) * r + 2.41780725177450611770e-1) * r + 1.27045825245236838258e0) * r + 3.64784832476320460504e0) * r + 5.76949722146069140550e0) * r + 4.63033784615654529590e0) * r + 1.42343711074968357734e0) / (((((((1.05075007164441684324e-9 * r + 5.47593808499534494600e-4) * r + 1.51986665636164571966e-2) * r + 1.48103976427480074590e-1) * r + 6.89767334985100004550e-1) * r + 1.67638483018380384940e0) * r + 2.05319162663775882187e0) * r + 1.0);
    } else {
        r -= 5.0;
        out = (((((((2.01033439929228813265e-7 * r + 2.71155556874348757815e-5) * r + 1.24266094738807843860e-3) * r + 2.65321895265761230930e-2) * r + 2.96560571828504891230e-1) * r + 1.78482653991729133580e0) * r + 5.46378491116411436990e0) * r + 6.65790464350110377720e0) / (((((((2.04426310338993978564e-15 * r + 1.42151175831644588870e-7) * r + 1.84631831751005468180e-5) * r + 7.86869131145613259100e-4) * r + 1.48753612908506148525e-2) * r + 1.36929880922735805310e-1) * r + 5.99832206555887937690e-1) * r + 1.0);
    }
    return q < 0.0 ? -out : out;
}

}  // namespace arc::engine::math
