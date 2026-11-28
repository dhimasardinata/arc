#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "arc/fence.hpp"
#include "arc/mask.hpp"
#include "arc/sdk.hpp"
#include "esp_attr.h"

namespace arc {

[[nodiscard]] IRAM_ATTR [[gnu::always_inline]] inline bool seq_before(
    const std::uint32_t value,
    const std::uint32_t target) noexcept
{
    return (value - target) >= 0x8000'0000U;
}

[[nodiscard]] IRAM_ATTR [[gnu::always_inline]] inline bool seq_reached(
    const std::uint32_t value,
    const std::uint32_t target) noexcept
{
    return !seq_before(value, target);
}

// Writers must be serialized. Readers validate a copy against the publication
// sequence, which must not wrap completely during a single read attempt.
template <typename T>
struct alignas(cache_line) SeqReg {
    static_assert(sizeof(T) > sizeof(std::uint32_t), "prefer arc::Reg<T> for one-word payloads");
    static_assert(std::is_trivially_copyable_v<T>, "seq payload must be trivially copyable");
    static_assert(std::is_default_constructible_v<T>, "seq payload must be default constructible");

    void write(const T& value) noexcept
    {
#if ARC_TARGET_ARCH_XTENSA
        Critical guard;
#endif
        write_unmasked(value);
    }

    void write_unmasked(const T& value) noexcept
    {
        const auto seq = __atomic_load_n(&seq_, __ATOMIC_RELAXED);
        const auto next = seq + 1U;
        Words words{};
        std::memcpy(words.data(), &value, sizeof(T));

        // A reader that sees a reused slot's new words must also see
        // the intervening publication when it validates its sequence.
        release_fence();
        auto& slot = slots_[index(next)];
        for (std::size_t i = 0; i < count; ++i) {
            __atomic_store_n(&slot.words[i], words[i], __ATOMIC_RELAXED);
        }
        __atomic_store_n(&seq_, next, __ATOMIC_RELEASE);
    }

    [[nodiscard]] IRAM_ATTR [[gnu::always_inline]] T read() const noexcept
    {
        T value{};
        while (!try_read(value)) {
            pause();
        }
        return value;
    }

    // Preserve the caller's last accepted value on contention.
    [[nodiscard]] IRAM_ATTR [[gnu::always_inline]] bool try_read(T& value) const noexcept
    {
        const auto head = __atomic_load_n(&seq_, __ATOMIC_ACQUIRE);
        const auto& slot = slots_[index(head)];
        Words words;
        for (std::size_t i = 0; i < count; ++i) {
            words[i] = __atomic_load_n(&slot.words[i], __ATOMIC_RELAXED);
        }
        acquire_fence();

        if (head != __atomic_load_n(&seq_, __ATOMIC_RELAXED)) {
            return false;
        }
        std::memcpy(static_cast<void*>(&value), words.data(), sizeof(T));
        return true;
    }

private:
    using Word = std::conditional_t<__atomic_always_lock_free(sizeof(std::uint64_t), nullptr),
                                    std::uint64_t,
                                    std::uint32_t>;
    static constexpr std::size_t count = 1U + (sizeof(T) - 1U) / sizeof(Word);
    using Words = std::array<Word, count>;

    struct alignas(alignof(T) > alignof(Word) ? alignof(T) : alignof(Word)) Slot {
        Words words{};
    };

    [[nodiscard]] static constexpr std::size_t index(const std::uint32_t seq) noexcept
    {
        return seq & 1U;
    }

    alignas(4) std::uint32_t seq_{0};
    std::array<Slot, 2> slots_{};
};

}  // namespace arc
