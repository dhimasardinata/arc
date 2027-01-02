// The C ABI: one surface for WebAssembly, Python and any other host.
//
// Text goes in as pointer and length. Results come back through arc_text /
// arc_size, which stay valid until the next call on the same session.

#include "arc/engine/describe.hpp"
#if !defined(__wasm__)
#include "crew.hpp"
#endif

using namespace arc::engine;

#define ARC_API extern "C" __attribute__((visibility("default")))

struct Session {
#if !defined(__wasm__)
    Pool* pool{};
#endif
    Program program{};
    World* world{};
    Text text{};
    Vec<u8> image{};
    Vec<double> row{};
};

namespace {

// `name=value` lines; a value is `30 degC` or `#` and 16 hex digits of a double.
// Whole part of a count from outside; anything too large means no limit.
u64 count(const double x) noexcept
{
    return x < 1.8e19 ? static_cast<u64>(x) : ~u64{0U};
}

bool apply_sets(Session& s, const Str sets) noexcept
{
    u32 at = 0U;
    while (at < sets.len) {
        u32 end = at;
        while (end < sets.len && sets.ptr[end] != '\n') {
            ++end;
        }
        u32 split = at;
        while (split < end && sets.ptr[split] != '=') {
            ++split;
        }
        if (split == end && end != at) {
            s.program.syntax.fail(0U, "expected `name=value`, got `", Str{sets.ptr + at, end - at}, "`");
            return false;
        }
        if (split != end) {
            const Str name{sets.ptr + at, split - at};
            const Str raw{sets.ptr + split + 1U, end - split - 1U};
            double value = 0.0;
            Dim dim{};
            const bool exact = raw.len == 17U && raw.ptr[0] == '#';
            if (exact) {
                u64 word = 0U;
                for (u32 i = 1U; i < 17U; ++i) {
                    const char c = raw.ptr[i];
                    if (!digit(c) && !((c | 32) >= 'a' && (c | 32) <= 'f')) {
                        s.program.syntax.fail(0U, "cannot read the value `", raw, "`");
                        return false;
                    }
                    word = (word << 4U) | static_cast<u64>(digit(c) ? c - '0' : (c | 32) - 'a' + 10);
                }
                value = real(word);
            } else if (!parse_value(raw, value, dim)) {
                s.program.syntax.fail(0U, "cannot read the value `", raw, "`");
                return false;
            }
            if (!finite(value)) {
                s.program.syntax.fail(0U, "the value for `", name, "` is not finite");
                return false;
            }
            if (exact) {
                override_with(s.program, name, value);
            } else {
                override_with(s.program, name, value, dim);
            }
        }
        at = end + 1U;
    }
    return true;
}

}  // namespace

ARC_API void* arc_take(const u32 bytes)
{
    return take(bytes);
}

ARC_API void arc_give(void* block)
{
    give(block);
}

// Compiles a scenario and starts a world. Always returns a session; check
// arc_ready(), and read the error with arc_fault(), before using it.
// `seed` below zero means the scenario's own. flags: 1 chatty notes.
ARC_API Session* arc_open(const char* source, const u32 size, const char* sets, const u32 sets_size, const double seed, const double max_work, const u32 flags)
{
    auto* s = ::new (take(sizeof(Session)), Here{}) Session{};
    if (apply_sets(*s, Str{sets, sets_size}) && compile(s->program, Str{source, size})) {
        Limits limits{};
        if (max_work > 0.0) {
            limits.work = count(max_work);
        }
        const u64 chosen = seed >= 0.0 ? count(seed) : s->program.syntax.seed;
        s->world = ::new (take(sizeof(World)), Here{}) World{s->program, chosen, limits};
        s->world->chatty = (flags & 1U) != 0U;
    }
    return s;
}

ARC_API void arc_close(Session* s)
{
    if (s == nullptr) {
        return;
    }
    if (s->world != nullptr) {
        s->world->~World();
        give(s->world);
    }
#if !defined(__wasm__)
    delete s->pool;
#endif
    s->~Session();
    give(s);
}

ARC_API u32 arc_ready(const Session* s)
{
    return s->world != nullptr ? 1U : 0U;
}

ARC_API const char* arc_text(const Session* s)
{
    return s->text.buf.ptr;
}

ARC_API u32 arc_size(const Session* s)
{
    return s->text.buf.len;
}

ARC_API void arc_fault(Session* s)
{
    s->text.buf.clear();
    describe_fault(s->program, s->text);
}

ARC_API void arc_describe(Session* s)
{
    s->text.buf.clear();
    describe(s->program, *s->world, s->text);
}

ARC_API void arc_notes(Session* s)
{
    s->text.buf.clear();
    describe_notes(s->program, *s->world, s->text);
}

ARC_API void arc_report(Session* s)
{
    s->text.buf.clear();
    describe_report(s->program, *s->world, s->text);
}

// How many threads a run may use; 0 means every core. Results never depend on
// it. Worlds whose elements all affect each other use one whatever this says.
ARC_API void arc_threads([[maybe_unused]] Session* s, [[maybe_unused]] const u32 count)
{
#if !defined(__wasm__)
    s->world->crew = {};
    delete s->pool;
    s->pool = nullptr;
    const u32 width = count == 0U ? std::thread::hardware_concurrency() : count > 1024U ? 1024U
                                                                                        : count;
    if (width > 1U && s->world->side_count != 0U) {
        s->pool = new Pool(width);
        s->world->crew = s->pool->crew();
    }
#endif
}

// Returns about every `budget` events; zero means no budget.
// Returns a Status: 0 ok, 1 drain rows, 2 budget used, 3 stopped, 4 failed.
ARC_API u32 arc_run(Session* s, const double until, const double budget)
{
    const double top = !(until >= 0.0) ? 0.0 : until > 9e9 ? 9e9
                                                           : until;
    return static_cast<u32>(budget > 0.0 ? s->world->stroll(nanos(top), count(budget)) : s->world->run(nanos(top)));
}

ARC_API double arc_now(const Session* s)
{
    return seconds(s->world->core.now);
}

ARC_API double arc_events(const Session* s)
{
    return static_cast<double>(s->world->core.events);
}

ARC_API const double* arc_rows(const Session* s)
{
    return s->world->rows.ptr;
}

ARC_API u32 arc_rows_size(const Session* s)
{
    return s->world->rows.len;
}

ARC_API void arc_rows_clear(Session* s)
{
    s->world->rows.clear();
}

// Changes a value in SI units. `at` is in nanoseconds; below zero means the next
// instant. Returns the instant used, or -1 if refused.
ARC_API double arc_poke(Session* s, const char* name, const u32 size, const double value, const double at)
{
    u32 symbol = 0U;
    u32 element = 0U;
    World& w = *s->world;
    if (!(at <= 9e18) || !w.resolve(Str{name, size}, symbol, element)) {
        return -1.0;
    }
    const i64 when = at < 0.0 ? w.core.now + (w.core.begun != 0U ? 1 : 0) : static_cast<i64>(at);
    return w.poke(symbol, element, value, when) ? static_cast<double>(when) : -1.0;
}

ARC_API double arc_peek(Session* s, const char* name, const u32 size)
{
    u32 symbol = 0U;
    u32 element = 0U;
    if (!s->world->resolve(Str{name, size}, symbol, element) || !s->world->stored(symbol)) {
        return __builtin_nan("");
    }
    return s->world->peek(symbol, element);
}

ARC_API u32 arc_save(Session* s)
{
    s->world->save(s->image);
    return s->image.len;
}

ARC_API const u8* arc_image(const Session* s)
{
    return s->image.ptr;
}

ARC_API u32 arc_restore(Session* s, const u8* bytes, const u32 size)
{
    return s->world->restore(bytes, size) ? 1U : 0U;
}

// Time and every column as of now: one row, valid until the next call.
ARC_API const double* arc_sample(Session* s)
{
    s->world->sample(s->row);
    return s->row.ptr;
}

// Whether to note every handler run and arrival, for tracing causes.
ARC_API void arc_trace(Session* s, const u32 on)
{
    s->world->chatty = on != 0U;
}

// Derivative evaluations so far, a machine-independent measure of solver work.
ARC_API double arc_evals(const Session* s)
{
    return static_cast<double>(s->world->evals);
}

ARC_API double arc_bytes(const Session* s)
{
    return static_cast<double>(s->world->bytes());
}
