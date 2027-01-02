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
        : shares_(width == 0U ? 1U : width)
    {
        for (u32 i = 1U; i < width; ++i) {
            threads_.emplace_back([this, i] { serve(i); });
        }
    }
    Pool(const Pool&) = delete;
    Pool& operator=(const Pool&) = delete;
    ~Pool()
    {
        {
            const std::scoped_lock lock(gate_);
            closing_ = true;
        }
        wake_.notify_all();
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
    void run(const u32 count, void* context, void (*job)(void*, u32))
    {
        {
            const std::scoped_lock lock(gate_);
            job_ = job;
            context_ = context;
            const u64 width = shares_.size();
            for (u64 i = 0U; i < width; ++i) {
                shares_[i].next.store(static_cast<u32>(count * i / width), std::memory_order_relaxed);
                shares_[i].end = static_cast<u32>(count * (i + 1U) / width);
            }
            inside_ = static_cast<u32>(threads_.size());
            ++round_;
        }
        wake_.notify_all();
        work(0U);
        std::unique_lock lock(gate_);
        rest_.wait(lock, [this] { return inside_ == 0U; });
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
        u64 seen = 0U;
        for (;;) {
            {
                std::unique_lock lock(gate_);
                wake_.wait(lock, [&] { return closing_ || round_ != seen; });
                if (closing_) {
                    return;
                }
                seen = round_;
            }
            work(self);
            bool last = false;
            {
                const std::scoped_lock lock(gate_);
                last = --inside_ == 0U;
            }
            if (last) {
                rest_.notify_one();
            }
        }
    }

    struct alignas(64) Share {
        std::atomic<u32> next{};
        u32 end{};
    };

    std::vector<Share> shares_;
    std::vector<std::thread> threads_{};
    std::mutex gate_{};
    std::condition_variable wake_{};
    std::condition_variable rest_{};
    u64 round_{};
    u32 inside_{};
    bool closing_{};
    void* context_{};
    void (*job_)(void*, u32){};
};

}  // namespace arc::engine
