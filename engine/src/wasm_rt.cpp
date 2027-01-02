// WebAssembly platform layer: a size-class allocator, block operations, panic.

#include "arc/engine/base.hpp"

extern "C" unsigned char __heap_base;

extern "C" {
__attribute__((import_module("env"), import_name("panic"))) void arc_panic(const char* why, unsigned size);

void* memset(void* to, int value, size_t bytes)
{
    auto* p = static_cast<unsigned char*>(to);
    for (size_t i = 0U; i < bytes; ++i) {
        p[i] = static_cast<unsigned char>(value);
    }
    return to;
}

void* memcpy(void* __restrict to, const void* __restrict from, size_t bytes)
{
    auto* p = static_cast<unsigned char*>(to);
    const auto* q = static_cast<const unsigned char*>(from);
    for (size_t i = 0U; i < bytes; ++i) {
        p[i] = q[i];
    }
    return to;
}
}

namespace arc::engine {

namespace {

// Blocks are powers of two with a 16-byte header. Engine arrays double as they
// grow, so freed blocks are soon reused and fragmentation stays bounded.
struct Head {
    u32 rung;
    u32 pad;
    Head* next;
    u32 more;
};
static_assert(sizeof(Head) == 16U);

Head* bins[32]{};
size_t top = 0U;

}  // namespace

void* take(const size_t bytes) noexcept
{
    if (bytes > 0x7fff0000U) {
        panic("out of memory");
    }
    u32 rung = 5U;
    while ((size_t{1U} << rung) < bytes + sizeof(Head)) {
        ++rung;
    }
    Head* block = bins[rung];
    if (block != nullptr) {
        bins[rung] = block->next;
        return block + 1;
    }
    if (top == 0U) {
        top = (reinterpret_cast<size_t>(&__heap_base) + 15U) & ~size_t{15U};
    }
    const u64 end = u64{top} + (u64{1U} << rung);
    const u64 have = u64{__builtin_wasm_memory_size(0)} << 16U;
    if (end > have && (end > 0xffff0000ULL || __builtin_wasm_memory_grow(0, static_cast<size_t>((end - have + 65535U) >> 16U)) == static_cast<size_t>(-1))) {
        panic("out of memory");
    }
    block = reinterpret_cast<Head*>(top);
    top = static_cast<size_t>(end);
    block->rung = rung;
    return block + 1;
}

void give(void* at) noexcept
{
    if (at == nullptr) {
        return;
    }
    Head* block = static_cast<Head*>(at) - 1;
    block->next = bins[block->rung];
    bins[block->rung] = block;
}

void panic(const char* why) noexcept
{
    arc_panic(why, Str{why}.len);
    __builtin_trap();
}

}  // namespace arc::engine
