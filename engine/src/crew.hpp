#pragma once

// Lends threads to a world. Results never depend on how many.

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <thread>
#include <vector>

#include "arc/engine/world.hpp"

namespace arc::engine {

class Pool {
public:
    explicit Pool(const u32 width)
        : spins_(width <= std::thread::hardware_concurrency() ? 4000U : 0U)
        , shares_(width == 0U ? 1U : width)
    {
        for (u32 i = 1U; i < width; ++i) {
            threads_.emplace_back([this, i] { serve(i); });
        }
    }
    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;
    ~Pool()
    {
        closing_ = true;
        announce();
        for (auto& thread : threads_) {
            thread.join();
        }
    }

    [[nodiscard]] Crew crew()
    {
        if (threads_.empty()) {
            return {};
        }
        return Crew{.self = this, .run = [](void* self, const u32 count, void* context, void (*job)(void*, u32)) { static_cast<Pool*>(self)->run(count, context, job); }};
    }

private:
    struct alignas(64) Share {
        std::atomic<u32> next{};
        u32 end{};
    };

    void run(const u32 count, void* context, void (*job)(void*, u32))
    {
        // Nobody reads these now: the last round ended when everyone had left it.
        job_ = job;
        context_ = context;
        const u64 width = shares_.size();
        for (u64 i = 0U; i < width; ++i) {
            shares_[i].next.store(static_cast<u32>(count * i / width), std::memory_order_relaxed);
            shares_[i].end = static_cast<u32>(count * (i + 1U) / width);
        }
        inside_.store(static_cast<u32>(threads_.size()), std::memory_order_relaxed);
        announce();
        work(0U);
        await(rest_, [this] { return inside_.load(std::memory_order_acquire) == 0U; });
    }

    void announce()
    {
        {
            const std::scoped_lock lock(gate_);
            round_.fetch_add(1U, std::memory_order_release);
        }
        wake_.notify_all();
    }

    // Windows are often so short that sleeping would cost more than the work.
    // So look for a few microseconds before going to sleep.
    template <typename Ready>
    void await(std::condition_variable& bell, const Ready& ready)
    {
        for (u32 i = 0U; i < spins_; ++i) {
            if (ready()) {
                return;
            }
#if defined(__x86_64__)
            __builtin_ia32_pause();
#endif
        }
        std::unique_lock lock(gate_);
        bell.wait(lock, ready);
    }

    // Everyone starts on a stretch of its own, as neighbours share cache lines,
    // and then helps the others.
    void work(const size_t self)
    {
        for (size_t i = 0U; i < shares_.size(); ++i) {
            Share& share = shares_[(self + i) % shares_.size()];
            for (u32 at = share.next.fetch_add(1U, std::memory_order_relaxed); at < share.end; at = share.next.fetch_add(1U, std::memory_order_relaxed)) {
                job_(context_, at);
            }
        }
    }

    void serve(const size_t self)
    {
        for (u64 seen = 0U;; ++seen) {
            await(wake_, [&] { return round_.load(std::memory_order_acquire) != seen; });
            if (closing_) {
                return;
            }
            work(self);
            if (inside_.fetch_sub(1U, std::memory_order_acq_rel) == 1U) {
                const std::scoped_lock lock(gate_);
                rest_.notify_one();
            }
        }
    }

    u32 spins_;
    std::vector<Share> shares_;
    std::vector<std::thread> threads_{};
    std::mutex gate_{};
    std::condition_variable wake_{};
    std::condition_variable rest_{};
    alignas(64) std::atomic<u64> round_{};
    alignas(64) std::atomic<u32> inside_{};
    bool closing_{};
    void* context_{};
    void (*job_)(void*, u32){};
};

}  // namespace arc::engine
