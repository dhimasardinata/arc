// Native allocation and failure hooks for the engine.

#include <cstdio>
#include <cstdlib>

#include "arc/engine/base.hpp"

namespace arc::engine {

void* take(const size_t bytes) noexcept
{
    void* block = std::malloc(bytes == 0U ? 1U : bytes);
    if (block == nullptr) {
        panic("out of memory");
    }
    return block;
}

void give(void* block) noexcept
{
    std::free(block);
}

void panic(const char* why) noexcept
{
    std::fprintf(stderr, "arc engine: %s\n", why);
    std::abort();
}

}  // namespace arc::engine
