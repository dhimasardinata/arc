#pragma once

// Freestanding foundation for the Arc engine.
//
// The engine includes no standard library header beyond <stddef.h> and
// <stdint.h>. That is what lets one source tree build natively and to
// WebAssembly with a stock clang, and it removes libm as a source of
// cross-platform divergence.

#include <stddef.h>
#include <stdint.h>

namespace arc::engine {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i32 = int32_t;
using i64 = int64_t;

static_assert(sizeof(double) == 8 && __DBL_MANT_DIG__ == 53, "the engine needs IEEE-754 binary64");
#if defined(__FLT_EVAL_METHOD__) && __FLT_EVAL_METHOD__ != 0
#error "the engine needs FLT_EVAL_METHOD == 0 (no excess precision)"
#endif
#if defined(__FAST_MATH__)
#error "the engine's determinism contract does not survive -ffast-math"
#endif

inline constexpr u32 none = 0xffffffffU;

// Supplied by the platform: src/host_rt.cpp or src/wasm_rt.cpp.
[[nodiscard]] void* take(size_t bytes) noexcept;
void give(void* block) noexcept;
[[noreturn]] void panic(const char* why) noexcept;

inline void copy(void* to, const void* from, const size_t bytes) noexcept
{
    if (bytes != 0U) {
        __builtin_memcpy(to, from, bytes);
    }
}

[[nodiscard]] constexpr u64 bits(const double value) noexcept
{
    return __builtin_bit_cast(u64, value);
}

[[nodiscard]] constexpr double real(const u64 value) noexcept
{
    return __builtin_bit_cast(double, value);
}

[[nodiscard]] constexpr bool finite(const double value) noexcept
{
    return (bits(value) & 0x7ff0000000000000ULL) != 0x7ff0000000000000ULL;
}

template <typename T>
[[nodiscard]] constexpr T least(const T a, const T b) noexcept
{
    return b < a ? b : a;
}

template <typename T>
[[nodiscard]] constexpr T most(const T a, const T b) noexcept
{
    return a < b ? b : a;
}

// Constructs in place without the standard header.
struct Here {};

}  // namespace arc::engine

inline void* operator new(decltype(sizeof(0)), void* where, arc::engine::Here) noexcept
{
    return where;
}

namespace arc::engine {

// A growable array of trivially copyable values. Every piece of mutable engine
// state lives in one of these, so a snapshot is a sequence of memory copies.
template <typename T>
struct Vec {
    static_assert(__is_trivially_copyable(T), "engine state must be trivially copyable");

    T* ptr{};
    u32 len{};
    u32 cap{};

    Vec() noexcept = default;
    Vec(const Vec&) = delete;
    Vec& operator=(const Vec&) = delete;

    Vec(Vec&& other) noexcept
        : ptr(other.ptr)
        , len(other.len)
        , cap(other.cap)
    {
        other.ptr = nullptr;
        other.len = 0U;
        other.cap = 0U;
    }

    Vec& operator=(Vec&& other) noexcept
    {
        if (this != &other) {
            give(ptr);
            ptr = other.ptr;
            len = other.len;
            cap = other.cap;
            other.ptr = nullptr;
            other.len = 0U;
            other.cap = 0U;
        }
        return *this;
    }

    ~Vec()
    {
        give(ptr);
    }

    [[nodiscard]] T& operator[](const u32 at) noexcept
    {
#if defined(ARC_ENGINE_CHECKED)
        if (at >= len) {
            panic("index past the end of an engine array");
        }
#endif
        return ptr[at];
    }

    [[nodiscard]] const T& operator[](const u32 at) const noexcept
    {
#if defined(ARC_ENGINE_CHECKED)
        if (at >= len) {
            panic("index past the end of an engine array");
        }
#endif
        return ptr[at];
    }

    [[nodiscard]] T* begin() noexcept
    {
        return ptr;
    }
    [[nodiscard]] T* end() noexcept
    {
        return ptr + len;
    }
    [[nodiscard]] const T* begin() const noexcept
    {
        return ptr;
    }
    [[nodiscard]] const T* end() const noexcept
    {
        return ptr + len;
    }
    [[nodiscard]] T& back() noexcept
    {
        return ptr[len - 1U];
    }
    [[nodiscard]] bool empty() const noexcept
    {
        return len == 0U;
    }

    void reserve(const u32 want) noexcept
    {
        if (want <= cap) {
            return;
        }
        u64 next = cap < 8U ? 8U : u64{cap} * 2U;
        if (next < want) {
            next = want;
        }
        if (next > 0xfffffff0ULL || next * sizeof(T) > static_cast<u64>(PTRDIFF_MAX)) {
            panic("engine array is too large");
        }
        auto* fresh = static_cast<T*>(take(static_cast<size_t>(next) * sizeof(T)));
        copy(fresh, ptr, size_t{len} * sizeof(T));
        give(ptr);
        ptr = fresh;
        cap = static_cast<u32>(next);
    }

    u32 push(const T& value) noexcept
    {
        const T held = value;
        reserve(len + 1U);
        ptr[len] = held;
        return len++;
    }

    void resize(const u32 want, const T& fill = T{}) noexcept
    {
        reserve(want);
        for (u32 i = len; i < want; ++i) {
            ptr[i] = fill;
        }
        len = want;
    }

    void clear() noexcept
    {
        len = 0U;
    }

    void assign(const Vec& other) noexcept
    {
        reserve(other.len);
        copy(ptr, other.ptr, size_t{other.len} * sizeof(T));
        len = other.len;
    }
};

// A borrowed run of characters.
struct Str {
    const char* ptr{};
    u32 len{};

    constexpr Str() noexcept = default;
    constexpr Str(const char* text, const u32 size) noexcept
        : ptr(text)
        , len(size)
    {
    }
    constexpr Str(const char* text) noexcept  // NOLINT: literals convert on purpose
        : ptr(text)
    {
        while (text[len] != '\0') {
            ++len;
        }
    }

    [[nodiscard]] constexpr bool operator==(const Str other) const noexcept
    {
        if (len != other.len) {
            return false;
        }
        for (u32 i = 0U; i < len; ++i) {
            if (ptr[i] != other.ptr[i]) {
                return false;
            }
        }
        return true;
    }
};

// Text builder with a hard ceiling; output past it is dropped and flagged.
struct Text {
    Vec<char> buf{};
    u32 limit{64U << 20U};
    bool full{};

    Text& put(const char c) noexcept
    {
        if (buf.len >= limit) {
            full = true;
            return *this;
        }
        buf.push(c);
        return *this;
    }

    Text& put(const Str text) noexcept
    {
        for (u32 i = 0U; i < text.len; ++i) {
            put(text.ptr[i]);
        }
        return *this;
    }

    Text& put(u64 value) noexcept
    {
        char digits[20];
        u32 n = 0U;
        do {
            digits[n++] = static_cast<char>('0' + value % 10U);
            value /= 10U;
        } while (value != 0U);
        while (n != 0U) {
            put(digits[--n]);
        }
        return *this;
    }

    // Prints up to nine significant digits. For people, not for round trips.
    Text& put(double value) noexcept
    {
        if (!finite(value)) {
            return put(Str{"null"});
        }
        if (value < 0.0) {
            put('-');
            value = -value;
        }
        if (value == 0.0) {
            return put('0');
        }
        i32 exp = 0;
        while (value >= 1e9) {
            value /= 10.0;
            ++exp;
        }
        while (value < 1e8) {
            value *= 10.0;
            --exp;
        }
        auto whole = static_cast<u64>(value + 0.5);
        while (whole % 10U == 0U) {
            whole /= 10U;
            ++exp;
        }
        char digits[24];
        i32 n = 0;
        for (u64 rest = whole; rest != 0U; rest /= 10U) {
            digits[n++] = static_cast<char>('0' + rest % 10U);
        }
        const i32 point = n + exp;
        if (point > 15 || point < -5) {
            put(digits[n - 1]);
            if (n > 1) {
                put('.');
                for (i32 i = n - 2; i >= 0; --i) {
                    put(digits[i]);
                }
            }
            put('e');
            i32 power = point - 1;
            if (power < 0) {
                put('-');
                power = -power;
            }
            return put(static_cast<u64>(power));
        }
        if (point <= 0) {
            put(Str{"0."});
            for (i32 i = point; i < 0; ++i) {
                put('0');
            }
            for (i32 i = n - 1; i >= 0; --i) {
                put(digits[i]);
            }
            return *this;
        }
        for (i32 i = 0; i < n || i < point; ++i) {
            if (i == point) {
                put('.');
            }
            put(i < n ? digits[n - 1 - i] : '0');
        }
        return *this;
    }

    [[nodiscard]] Str view() const noexcept
    {
        return Str{buf.ptr, buf.len};
    }
};

}  // namespace arc::engine
