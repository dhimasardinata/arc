#pragma once

// The compiled, immutable form of a scenario. Many worlds can share one.

#include "arc/engine/random.hpp"
#include "arc/engine/syntax.hpp"

namespace arc::engine {

enum class Op : u16 {
    end,
    num,    // d = literal (b, c)
    time,   // d = simulated seconds
    index,  // d = element number
    ld,     // d = slot[b]
    ldr,    // d = element[b]
    ldx,    // d = block c, element reg a, offset b
    lds,    // as ld/ldr/ldx, but bring the owning island up to date first
    ldsr,
    ldsx,
    st,   // slot[b] = a
    str,  // element[b] = a
    stx,  // block c, element reg d, offset b = a
    mov,
    neg,
    inv,
    add,
    sub,
    mul,
    div,
    pow,
    lt,
    le,
    gt,
    ge,
    eq,
    ne,
    both,
    any,
    min,
    max,
    mod,
    abs,
    floor,
    round,
    sign,
    sqrt,
    exp,
    log,
    log10,
    sin,
    cos,
    tanh,
    db,
    undb,
    jump,  // goto b
    skip,  // if !a goto b
    uniform,
    normal,
    chance,
    expo,
    rate,  // rate[b] = a
    out,   // column[b] = a
    call,  // d = routine b on element reg a
    sum,   // d = aggregate of routine b over every element
    mean,
    least,
    most,
    send,  // plan b
    note,  // text node b, value a
    need,  // text node b, condition a
    stop,
};

struct Ins {
    Op op{};
    u16 d{};
    u32 a{};
    u32 b{};
    u32 c{};
};
static_assert(sizeof(Ins) == 16U);

// Shared by the interpreter and the constant evaluator.
[[nodiscard]] inline double apply(const Op op, const double a, const double b) noexcept
{
    switch (op) {
        case Op::mov:
            return a;
        case Op::neg:
            return -a;
        case Op::inv:
            return a == 0.0 ? 1.0 : 0.0;
        case Op::add:
            return a + b;
        case Op::sub:
            return a - b;
        case Op::mul:
            return a * b;
        case Op::div:
            return a / b;
        case Op::pow:
            return math::pow(a, b);
        case Op::lt:
            return a < b ? 1.0 : 0.0;
        case Op::le:
            return a <= b ? 1.0 : 0.0;
        case Op::gt:
            return a > b ? 1.0 : 0.0;
        case Op::ge:
            return a >= b ? 1.0 : 0.0;
        case Op::eq:
            return a == b ? 1.0 : 0.0;
        case Op::ne:
            return a != b ? 1.0 : 0.0;
        case Op::both:
            return a != 0.0 && b != 0.0 ? 1.0 : 0.0;
        case Op::any:
            return a != 0.0 || b != 0.0 ? 1.0 : 0.0;
        case Op::min:
            return b < a ? b : a;
        case Op::max:
            return a < b ? b : a;
        case Op::mod:
            return math::mod(a, b);
        case Op::abs:
            return math::abs(a);
        case Op::floor:
            return math::floor(a);
        case Op::round:
            return math::round(a);
        case Op::sign:
            return a > 0.0 ? 1.0 : a < 0.0 ? -1.0
                                           : 0.0;
        case Op::sqrt:
            return math::sqrt(a);
        case Op::exp:
            return math::exp(a);
        case Op::log:
            return math::log(a);
        case Op::log10:
            return math::log10(a);
        case Op::sin:
            return math::sin(a);
        case Op::cos:
            return math::cos(a);
        case Op::tanh:
            return math::tanh(a);
        case Op::db:
            return 10.0 * math::log10(a);
        case Op::undb:
            return math::exp(a * 0.23025850929940456840);
        default:
            return 0.0;
    }
}

enum class Need : u8 { slot,
                       item,
                       pick,
                       call,
                       each,
                       time };

// One thing a routine reads, as needed to wire islands and guards.
struct Dep {
    Need need{};
    u32 block{};
    u32 off{};
    u32 node{};  // index expression
    u32 scope{};
    u32 sub{};  // routine for call/each
};

struct Routine {
    u32 start{};
    u32 count{};
    u32 regs{};  // registers, including those of nested routines
    u32 block{};
    u32 dep{};
    u32 deps{};
    bool random{};
};

struct Block {
    u32 count{1U};
    u32 stride{};
    u32 base{};
};

struct Symbol {
    Str name{};
    Kind kind{};
    u32 scope{};
    u32 block{};
    u32 off{};
    u32 node{};       // declaration
    u32 init{};       // expression for the initial value, let or input
    u32 from{};       // scope the init expression is read in
    u32 inner{none};  // scope of a used part
    u32 array{none};  // block of an array of parts
    u32 on{none};     // handler run when a message lands here
    u32 plan{none};   // link plan
    u32 next{none};   // next symbol in the scope
    Dim dim{};
    Str unit{};
    double low{-math::inf};  // declared range of a parameter
    double high{math::inf};
    bool ready{};
    bool busy{};
    bool fixed{};  // shaped the program: changing it needs a rebuild
};

struct Scope {
    Str name{};
    u32 up{none};     // lexical parent
    u32 owner{none};  // scope holding the `use`, for qualified names
    u32 block{};
    u32 first{none};
    u32 last{none};
    u32 tasks{};
    bool array{};
};

enum class Job : u8 { every,
                      at,
                      when,
                      on,
                      raise,
                      clear,
                      record };

struct Task {
    Job job{};
    bool cohort{};  // one queue entry serves every element
    u32 block{};
    u32 scope{};
    u32 body{none};
    u32 timer{none};
    u32 phase{none};
    u32 guard{};  // first guard instance
    u32 off{};    // fault slot for raise/clear
    u32 node{};
    u64 stream{};
    u32 draw{};  // first draw counter
};

struct Init {
    u32 symbol{};
    u32 routine{};
    u64 stream{};
};

struct LinkPlan {
    u32 block{};
    u32 off{};    // first statistic slot
    u32 first{};  // first instance
    u32 routine[7]{none, none, none, none, none, none, none};
};
enum LinkField : u32 { link_rate,
                       link_latency,
                       link_jitter,
                       link_loss,
                       link_queue,
                       link_retry,
                       link_timeout };
enum LinkStat : u32 { stat_sent,
                      stat_arrived,
                      stat_lost,
                      stat_dropped,
                      stat_airtime,
                      stat_count };

struct Target {
    u32 block{};
    u32 off{};
    u32 index{none};  // register holding the element, or none for "mine"
    u32 value{};      // register holding the payload
    u32 on{none};
};

struct SendPlan {
    u32 link{};
    u32 index{none};
    u32 size{none};
    u32 count{};
    Target target[4]{};
};

// States of one block whose rates depend on each other, compiled together.
struct Cluster {
    u32 block{};
    u32 routine{};
    u32 slope{none};  // d(rate)/d(state) for a lone linear state
    u32 first{};      // into `state_off`
    u32 count{};
    u32 base{};  // first instance
};

struct Member {
    u32 cluster{};
    u32 item{};
};

struct Measure {
    u32 symbol{};
    u32 routine{};
    u32 kind{};
};

struct Column {
    u32 name{};  // into `names`
    u32 size{};
    double scale{1.0};
    double shift{};
    u32 unit{};
    u32 unit_size{};
    u32 symbol{none};
};

struct Override {
    u32 name{};
    u32 size{};
    double value{};
    Dim dim{};
    bool exact{};  // the value is already in SI units; skip the unit check
};

struct Program {
    Syntax syntax{};
    Vec<char> source{};
    Vec<Scope> scopes{};
    Vec<Symbol> symbols{};
    Vec<Block> blocks{};
    Vec<Routine> routines{};
    Vec<Ins> code{};
    Vec<u32> where{};  // source offset per instruction
    Vec<Dep> deps{};
    Vec<Init> inits{};
    Vec<Task> tasks{};
    Vec<LinkPlan> links{};
    Vec<SendPlan> sends{};
    Vec<Measure> measures{};
    Vec<u32> expects{};  // routine per expectation
    Vec<u32> expect_nodes{};
    Vec<Column> columns{};
    Text names{};
    Vec<Override> overrides{};
    Text override_names{};
    u32 record{none};  // routine that fills one trace row

    u32 slots{};
    u32 link_count{};
    u32 guard_count{};
    u32 draws{};
    Vec<Cluster> clusters{};
    Vec<u32> state_off{};
    Vec<u32> home{};       // slot -> island, for states; empty if there are none
    Vec<u32> member_at{};  // island -> members (CSR)
    Vec<Member> members{};
    Vec<u32> watch_at{};  // slot -> readers (CSR), empty if there are none; high bit marks a guard
    Vec<u32> watchers{};
    Vec<u32> guard_home{};  // guard -> island, or none when discrete
    Vec<u32> island_guard_at{};
    Vec<u32> island_guards{};
    bool shortcut{};  // `islands()` needed no general partition
    u32 widest{};     // most states in one island
    u32 regs{};
    u64 hash{};

    [[nodiscard]] u32 islands() const noexcept
    {
        return member_at.len == 0U ? 0U : member_at.len - 1U;
    }
    // The island that holds a slot's state, or none.
    [[nodiscard]] u32 island(const u32 slot) const noexcept
    {
        return home.len == 0U ? none : home[slot];
    }
    [[nodiscard]] const Node& node(const u32 at) const noexcept
    {
        return syntax.nodes[at];
    }

    void put_scope(Text& out, const u32 scope, const u32 item) const noexcept
    {
        const Scope& s = scopes[scope];
        if (s.owner == none) {
            return;
        }
        put_scope(out, s.owner, item);
        out.put(s.name);
        if (s.array && item != none) {
            out.put('[').put(u64{item}).put(']');
        }
        out.put('.');
    }

    void put_symbol(Text& out, const u32 symbol, const u32 item) const noexcept
    {
        put_scope(out, symbols[symbol].scope, item);
        out.put(symbols[symbol].name);
    }

    // Finds `zone[3].temp`. False if nothing has exactly that name.
    [[nodiscard]] bool resolve(const Str name, u32& symbol, u32& element) const noexcept
    {
        element = 0U;
        for (u32 i = 0U; i < name.len; ++i) {
            if (name.ptr[i] == '[') {
                element = 0U;
                for (u32 k = i + 1U; k < name.len && digit(name.ptr[k]); ++k) {
                    element = least(element, 100000000U) * 10U + static_cast<u32>(name.ptr[k] - '0');
                }
            }
        }
        for (symbol = 0U; symbol < symbols.len; ++symbol) {
            const Symbol& sym = symbols[symbol];
            if (sym.name.len > name.len || element >= blocks[sym.block].count || !(Str{name.ptr + name.len - sym.name.len, sym.name.len} == sym.name)) {
                continue;
            }
            Text full{};
            put_symbol(full, symbol, element);
            if (full.view() == name) {
                return true;
            }
        }
        return false;
    }
};

inline constexpr u32 guard_bit = 0x80000000U;

}  // namespace arc::engine
