#pragma once

// Syntax tree to Program: names, dimensions, bytecode, then island wiring.

#include "arc/engine/program.hpp"
#include "arc/engine/queue.hpp"

namespace arc::engine {

inline constexpr Dim dim_time{{0, 0, 2, 0, 0, 0, 0}};
inline constexpr Dim dim_bits{{0, 0, 0, 0, 0, 0, 2}};

struct Compiler {
    enum class Mode : u8 { init,
                           handler,
                           plain,
                           observe };

    struct Val {
        u32 reg{};
        Dim dim{};
        bool zero{};  // a bare 0 matches any dimension
        bool warm{};  // a literal temperature on an offset scale
    };

    struct Held {
        u32 symbol{};
        u32 reg{};
    };

    struct Gen {
        u32 block{};
        Mode mode{};
        bool random{};
        bool each{};  // inside an aggregate: bare array paths mean "this element"
        u32 next{};
        u32 regs{};
        u32 below{};
        Vec<Ins> code{};
        Vec<u32> where{};
        Vec<Dep> deps{};
        Vec<Held> held{};
    };

    Program& p;
    Syntax& s;
    u32 depth{};

    explicit Compiler(Program& program) noexcept
        : p(program)
        , s(program.syntax)
    {
    }

    [[nodiscard]] const Node& n(const u32 at) const noexcept
    {
        return s.nodes[at];
    }
    [[nodiscard]] bool bad() const noexcept
    {
        return s.fault.set;
    }

    struct Nest {
        Compiler& host;
        Nest(Compiler& compiler, const u32 where) noexcept
            : host(compiler)
        {
            if (++host.depth > 2U * host.s.limits.depth) {
                host.s.fail(where, "definitions are nested too deeply");
            }
        }
        ~Nest()
        {
            --host.depth;
        }
        Nest(const Nest&) = delete;
        Nest& operator=(const Nest&) = delete;
    };

    // ---- names ---------------------------------------------------------

    [[nodiscard]] static bool builtin(const Str name) noexcept
    {
        return name == Str{"time"} || name == Str{"index"} || name == Str{"pi"};
    }

    // Open addressing over (scope, name); catches up with new symbols on use.
    Vec<u32> names{};
    u32 indexed{};

    [[nodiscard]] static u32 spot(const u32 scope, const Str name) noexcept
    {
        return static_cast<u32>(random::fold(random::hash(name), scope));
    }

    void index_names() noexcept
    {
        if (names.len < 2U * p.symbols.len + 16U) {
            u32 size = 64U;
            while (size < 4U * p.symbols.len + 16U) {
                size *= 2U;
            }
            names.clear();
            names.resize(size, none);
            indexed = 0U;
        }
        for (; indexed < p.symbols.len; ++indexed) {
            const Symbol& sym = p.symbols[indexed];
            u32 at = spot(sym.scope, sym.name) & (names.len - 1U);
            while (names[at] != none) {
                at = (at + 1U) & (names.len - 1U);
            }
            names[at] = indexed;
        }
    }

    [[nodiscard]] u32 find_in(const u32 scope, const Str name) noexcept
    {
        index_names();
        for (u32 at = spot(scope, name) & (names.len - 1U); names[at] != none; at = (at + 1U) & (names.len - 1U)) {
            const Symbol& sym = p.symbols[names[at]];
            if (sym.scope == scope && sym.name == name) {
                return names[at];
            }
        }
        return none;
    }

    [[nodiscard]] u32 find(u32 scope, const Str name) noexcept
    {
        for (; scope != none; scope = p.scopes[scope].up) {
            const u32 at = find_in(scope, name);
            if (at != none) {
                return at;
            }
        }
        return none;
    }

    u32 enter(const Symbol& symbol, const u32 where) noexcept
    {
        if (find_in(symbol.scope, symbol.name) != none) {
            s.fail(where, "`", symbol.name, "` is already declared here");
            return none;
        }
        constexpr Str reserved[] = {"time", "index", "pi", "and", "or", "not"};
        for (const Str word : reserved) {
            if (symbol.name == word) {
                s.fail(where, "`", word, "` is a reserved name");
                return none;
            }
        }
        if (p.symbols.len >= s.limits.nodes) {
            s.fail(where, "the scenario declares too many names");
            return none;
        }
        const u32 at = p.symbols.push(symbol);
        Scope& scope = p.scopes[symbol.scope];
        if (scope.first == none) {
            scope.first = at;
        } else {
            p.symbols[scope.last].next = at;
        }
        scope.last = at;
        return at;
    }

    struct Path {
        u32 symbol{none};
        u32 stat{};
        u32 index{};  // index expression, if any
        bool all{};   // an array path without an index
        u32 array{none};
    };

    Path resolve(u32 node, const u32 scope, const bool partial = false) noexcept
    {
        Path out{};
        u32 at = scope;
        bool first = true;
        while (!bad()) {
            const Node& ref = n(node);
            const u32 symbol = first ? find(at, ref.name) : find_in(at, ref.name);
            first = false;
            if (symbol == none) {
                s.fail(ref.at, "unknown name `", ref.name, "`");
                break;
            }
            const Symbol& sym = p.symbols[symbol];
            if (sym.kind == Kind::use) {
                if (sym.array != none) {
                    out.array = sym.array;
                    if (ref.a != 0U) {
                        out.index = ref.a;
                    } else {
                        out.all = true;
                    }
                } else if (ref.a != 0U) {
                    s.fail(ref.at, "`", ref.name, "` is not an array");
                    break;
                }
                if (ref.b == 0U) {
                    if (partial) {
                        out.symbol = symbol;
                        return out;
                    }
                    s.fail(ref.at, "`", ref.name, "` is a part; name one of its values");
                    break;
                }
                at = sym.inner;
                node = ref.b;
                continue;
            }
            if (ref.a != 0U) {
                s.fail(ref.at, "`", ref.name, "` is not an array");
                break;
            }
            if (ref.b != 0U) {
                const Node& field = n(ref.b);
                if (sym.kind == Kind::link && field.a == 0U && field.b == 0U) {
                    constexpr Str counters[] = {"sent", "arrived", "lost", "dropped", "airtime"};
                    for (const Str name : counters) {
                        ++out.stat;
                        if (name == field.name) {
                            out.symbol = symbol;
                            return out;
                        }
                    }
                    s.fail(field.at, "a link has sent, arrived, lost, dropped and airtime; not `", field.name, "`");
                    break;
                }
                s.fail(field.at, "`", ref.name, "` is a single value and has no members");
                break;
            }
            out.symbol = symbol;
            return out;
        }
        out.symbol = none;
        return out;
    }

    // ---- constant evaluation --------------------------------------------

    u64 lookups{};

    [[nodiscard]] bool overridden(const u32 symbol, const u32 item, double& out) const noexcept
    {
        if (p.overrides.empty()) {
            return false;
        }
        // Spelled as World::replace() spells it, or the two would disagree.
        Text name{};
        p.put_symbol(name, symbol, p.symbols[symbol].block == 0U ? 0U : item);
        for (u32 i = p.overrides.len; i != 0U; --i) {
            const Override& o = p.overrides[i - 1U];
            if (Str{p.override_names.buf.ptr + o.name, o.size} == name.view()) {
                out = o.value;
                return true;
            }
        }
        return false;
    }

    // Evaluates what is known before the run: literals, parameters, `index`.
    [[nodiscard]] bool known(const u32 node, const u32 scope, const u32 item, double& out) noexcept
    {
        const Nest nest{*this, n(node).at};
        if (++lookups > u64{s.limits.edges} * 2U) {
            s.fail(n(node).at, "working out what is known before the run takes too long; formulas build on each other too often");
        }
        if (bad()) {
            return false;
        }
        const Node& e = n(node);
        double a = 0.0;
        double b = 0.0;
        switch (e.kind) {
            case Kind::num:
                out = e.num;
                return true;
            case Kind::ref: {
                if (e.name == Str{"index"}) {
                    out = item;
                    return true;
                }
                if (e.name == Str{"pi"}) {
                    out = math::pi;
                    return true;
                }
                if (e.name == Str{"time"}) {
                    return false;
                }
                const Path path = resolve(node, scope);
                if (path.symbol == none || path.index != 0U || path.all) {
                    return false;
                }
                Symbol& sym = p.symbols[path.symbol];
                if (sym.kind != Kind::param && sym.kind != Kind::let && sym.kind != Kind::input) {
                    return false;
                }
                sym.fixed = true;
                if (sym.kind == Kind::param && overridden(path.symbol, item, out)) {
                    return true;
                }
                return known(sym.init, sym.from, item, out);
            }
            case Kind::pick:
                return known(e.a, scope, item, a) && known(a != 0.0 ? e.b : e.c, scope, item, out);
            case Kind::call: {
                Op op{};
                u32 arity = 0U;
                if (!function(e.name, op, arity) || e.b != arity || arity > 2U) {
                    if ((e.name == Str{"min"} || e.name == Str{"max"}) && e.b == 2U) {
                        op = e.name == Str{"min"} ? Op::min : Op::max;
                    } else {
                        return false;
                    }
                }
                const u32 second = n(e.a).next;
                if (!known(n(e.a).a, scope, item, a) || (second != 0U && !known(n(second).a, scope, item, b))) {
                    return false;
                }
                out = apply(op, a, b);
                return true;
            }
            case Kind::neg:
            case Kind::inv:
                if (!known(e.a, scope, item, a)) {
                    return false;
                }
                out = apply(e.kind == Kind::neg ? Op::neg : Op::inv, a, 0.0);
                return true;
            default:
                if (e.kind < Kind::add || e.kind > Kind::any) {
                    return false;
                }
                if (!known(e.a, scope, item, a) || !known(e.b, scope, item, b)) {
                    return false;
                }
                out = apply(binary(e.kind), a, b);
                return true;
        }
    }

    [[nodiscard]] static Op binary(const Kind kind) noexcept
    {
        return static_cast<Op>(static_cast<u32>(Op::add) + (static_cast<u32>(kind) - static_cast<u32>(Kind::add)));
    }

    // Functions of plain numbers, plus a few that keep their argument's unit.
    [[nodiscard]] static bool function(const Str name, Op& op, u32& arity) noexcept
    {
        struct Entry {
            Str name;
            Op op;
            u32 arity;
        };
        constexpr Entry table[] = {
            {"sin", Op::sin, 1U},
            {"cos", Op::cos, 1U},
            {"exp", Op::exp, 1U},
            {"log", Op::log, 1U},
            {"log10", Op::log10, 1U},
            {"tanh", Op::tanh, 1U},
            {"db", Op::db, 1U},
            {"undb", Op::undb, 1U},
            {"floor", Op::floor, 1U},
            {"round", Op::round, 1U},
            {"sign", Op::sign, 1U},
            {"abs", Op::abs, 1U},
            {"sqrt", Op::sqrt, 1U},
            {"mod", Op::mod, 2U},
        };
        for (const auto& entry : table) {
            if (entry.name == name) {
                op = entry.op;
                arity = entry.arity;
                return true;
            }
        }
        return false;
    }

    // ---- code generation -------------------------------------------------

    u32 fresh(Gen& g) noexcept
    {
        const u32 reg = g.next++;
        g.regs = most(g.regs, g.next);
        if (reg >= 0xffffU) {
            s.fail(0U, "an expression needs too many temporaries");
            return 0U;
        }
        return reg;
    }

    u32 emit(Gen& g, const u32 where, const Op op, const u32 d, const u32 a = 0U, const u32 b = 0U, const u32 c = 0U) noexcept
    {
        g.where.push(where);
        return g.code.push(Ins{.op = op, .d = static_cast<u16>(d), .a = a, .b = b, .c = c});
    }

    u32 literal(Gen& g, const u32 where, const double value) noexcept
    {
        const u32 reg = fresh(g);
        const u64 raw = bits(value);
        emit(g, where, Op::num, reg, 0U, static_cast<u32>(raw), static_cast<u32>(raw >> 32U));
        return reg;
    }

    u32 seal(Gen& g) noexcept
    {
        emit(g, 0U, Op::end, 0U);
        Routine r{};
        r.start = p.code.len;
        r.count = g.code.len;
        r.regs = g.regs + g.below;
        r.block = g.block;
        r.random = g.random;
        r.dep = p.deps.len;
        r.deps = g.deps.len;
        if (p.code.len + g.code.len > s.limits.code) {
            s.fail(0U, "the scenario compiles to too much code");
            return 0U;
        }
        for (const auto& ins : g.code) {
            p.code.push(ins);
        }
        for (const auto where : g.where) {
            p.where.push(where);
        }
        for (const auto& dep : g.deps) {
            p.deps.push(dep);
        }
        p.regs = most(p.regs, r.regs);
        return p.routines.push(r);
    }

    void clash(const u32 where, const Str what, const Dim& a, const Dim& b) noexcept
    {
        if (bad()) {
            return;
        }
        Text text{};
        const auto show = [&text](const Dim& dim) {
            if (dim.plain()) {
                text.put(Str{"a plain number"});
            } else {
                text.put('`');
                put_dim(text, dim);
                text.put('`');
            }
        };
        text.put(what).put(Str{" mixes "});
        show(a);
        text.put(Str{" and "});
        show(b);
        s.fail(where, text.view());
    }

    void plain(const Val& v, const u32 where, const Str what) noexcept
    {
        if (!v.dim.plain() && !bad()) {
            Text text{};
            text.put(what).put(Str{" needs a plain number, not `"});
            put_dim(text, v.dim);
            text.put('`');
            s.fail(where, text.view());
        }
    }

    Dim join(const Val& a, const Val& b, const u32 where, const Str what) noexcept
    {
        if (a.zero) {
            return b.dim;
        }
        if (!b.zero && !(a.dim == b.dim)) {
            clash(where, what, a.dim, b.dim);
        }
        return a.dim;
    }

    // Computes every let an expression needs, once, ahead of the expression.
    void hoist(Gen& g, const u32 node, const u32 scope) noexcept
    {
        if (node == 0U || bad()) {
            return;
        }
        const Nest nest{*this, n(node).at};
        const Node& e = n(node);
        if (e.kind == Kind::num) {
            return;
        }
        if (e.kind == Kind::ref) {
            if (builtin(e.name)) {
                return;
            }
            const Path path = resolve(node, scope, true);
            if (path.symbol == none) {
                return;
            }
            if (path.index != 0U) {
                hoist(g, path.index, scope);
                return;
            }
            const Symbol& sym = p.symbols[path.symbol];
            if ((!path.all || g.each) && (sym.kind == Kind::let || sym.kind == Kind::input)) {
                static_cast<void>(let(g, path.symbol, e.at));
            }
            return;
        }
        if (e.kind == Kind::call) {
            if (aggregate(e) != Op::end || e.name == Str{"count"}) {
                return;
            }
            for (u32 arg = e.a; arg != 0U; arg = n(arg).next) {
                hoist(g, n(arg).a, scope);
            }
            return;
        }
        hoist(g, e.a, scope);
        hoist(g, e.b, scope);
        hoist(g, e.c, scope);
    }

    u32 let(Gen& g, const u32 symbol, const u32 where) noexcept
    {
        for (const auto& held : g.held) {
            if (held.symbol == symbol) {
                return held.reg;
            }
        }
        Symbol& sym = p.symbols[symbol];
        if (sym.busy) {
            s.fail(where, "`", sym.name, "` depends on itself within one instant; break the loop with a state or a var");
            return 0U;
        }
        sym.busy = true;
        const u32 init = sym.init;
        const u32 from = sym.from;
        const Str unit_text = sym.unit;
        const Node& decl = n(sym.node);
        const bool noted = sym.kind == Kind::let && (decl.flag & 2U) != 0U;
        const Dim want = decl.dim;
        hoist(g, init, from);
        const u32 reg = fresh(g);
        const u32 keep = g.next;
        const Val v = value(g, init, from);
        emit(g, n(init).at, Op::mov, reg, v.reg);
        g.next = keep;
        Symbol& again = p.symbols[symbol];
        again.busy = false;
        again.dim = v.dim;
        if (noted && !v.zero && !(v.dim == want)) {
            clash(n(init).at, "this definition", want, v.dim);
        }
        if (unit_text.len == 0U && n(init).kind == Kind::num) {
            again.unit = n(init).text;
        } else if (unit_text.len == 0U && n(init).kind == Kind::ref && !builtin(n(init).name)) {
            const Path path = resolve(init, from);
            if (path.symbol != none) {
                p.symbols[symbol].unit = p.symbols[path.symbol].unit;
            }
        }
        g.held.push(Held{.symbol = symbol, .reg = reg});
        return reg;
    }

    [[nodiscard]] Op aggregate(const Node& call) const noexcept
    {
        if (call.b != 1U) {
            return Op::end;
        }
        return call.name == Str{"sum"} ? Op::sum : call.name == Str{"mean"} ? Op::mean
            : call.name == Str{"min"}                                       ? Op::least
            : call.name == Str{"max"}                                       ? Op::most
                                                                            : Op::end;
    }

    // Finds the array an aggregate's argument ranges over.
    void spread(const u32 node, const u32 scope, u32& array) noexcept
    {
        if (node == 0U || bad()) {
            return;
        }
        const Nest nest{*this, n(node).at};
        const Node& e = n(node);
        if (e.kind == Kind::num) {
            return;
        }
        if (e.kind == Kind::ref) {
            if (builtin(e.name)) {
                return;
            }
            const Path path = resolve(node, scope, true);
            if (path.all) {
                if (array != none && array != path.array) {
                    s.fail(e.at, "one aggregate cannot range over two arrays");
                }
                array = path.array;
            }
            return;
        }
        if (e.kind == Kind::call) {
            for (u32 arg = e.a; arg != 0U; arg = n(arg).next) {
                spread(n(arg).a, scope, array);
            }
            return;
        }
        spread(e.a, scope, array);
        spread(e.b, scope, array);
        spread(e.c, scope, array);
    }

    Val load(Gen& g, const u32 node, const u32 scope) noexcept
    {
        const u32 where = n(node).at;
        const Path path = resolve(node, scope);
        if (path.symbol == none) {
            return {};
        }
        if (path.all && !g.each) {
            s.fail(where, "this names every element of an array; pick one with [i] or use sum, mean, min or max");
            return {};
        }
        const Symbol sym = p.symbols[path.symbol];
        if (sym.kind == Kind::let || sym.kind == Kind::input) {
            if (path.index == 0U) {
                const u32 reg = let(g, path.symbol, where);
                return Val{.reg = reg, .dim = p.symbols[path.symbol].dim};
            }
            Gen sub{};
            sub.block = sym.block;
            sub.mode = g.mode;
            const u32 reg = let(sub, path.symbol, where);
            emit(sub, where, Op::mov, 0U, reg);
            return invoke(g, sub, Op::call, where, path.index, scope, p.symbols[path.symbol].dim);
        }
        if (sym.kind == Kind::link && path.stat == 0U) {
            s.fail(where, "`", sym.name, "` is a link; read one of its counters, such as .lost");
            return {};
        }
        if (sym.kind == Kind::measure && g.mode != Mode::observe) {
            s.fail(where, "`", sym.name, "` is a measure; only `expect` may read it, so that observing never changes a run");
            return {};
        }
        if (g.mode == Mode::init && !sym.ready) {
            s.fail(where, "`", sym.name, "` has no value yet; declare it earlier");
            return {};
        }
        const u32 off = sym.off + (path.stat == 0U ? 0U : path.stat - 1U);
        Val out{};
        out.dim = sym.kind != Kind::link ? sym.dim : path.stat == stat_airtime + 1U ? dim_time
                                                                                    : Dim{};
        const bool sync = sym.kind == Kind::state && (g.mode == Mode::handler || g.mode == Mode::observe);
        if (path.index != 0U) {
            if (g.mode == Mode::init) {
                s.fail(where, "initial values cannot read another element");
                return {};
            }
            const Val at = value(g, path.index, scope);
            plain(at, where, "an array index");
            g.deps.push(Dep{.need = Need::pick, .block = sym.block, .off = off, .node = path.index, .scope = scope});
            out.reg = fresh(g);
            emit(g, where, sync ? Op::ldsx : Op::ldx, out.reg, at.reg, off, sym.block);
            return out;
        }
        out.reg = fresh(g);
        if (sym.block == 0U) {
            g.deps.push(Dep{.need = Need::slot, .off = off});
            emit(g, where, sync ? Op::lds : Op::ld, out.reg, 0U, off);
        } else {
            g.deps.push(Dep{.need = Need::item, .block = sym.block, .off = off});
            emit(g, where, sync ? Op::ldsr : Op::ldr, out.reg, 0U, off);
        }
        return out;
    }

    Val invoke(Gen& g, Gen& sub, const Op op, const u32 where, const u32 index, const u32 scope, const Dim& dim) noexcept
    {
        g.random = g.random || sub.random;
        g.below = most(g.below, sub.regs + sub.below);
        const u32 block = sub.block;
        const u32 routine = seal(sub);
        Val out{.dim = dim};
        u32 at = 0U;
        if (op == Op::call) {
            const Val v = value(g, index, scope);
            plain(v, where, "an array index");
            at = v.reg;
            g.deps.push(Dep{.need = Need::call, .block = block, .node = index, .scope = scope, .sub = routine});
        } else {
            g.deps.push(Dep{.need = Need::each, .block = block, .sub = routine});
        }
        out.reg = fresh(g);
        emit(g, where, op, out.reg, at, routine, block);
        return out;
    }

    Val call(Gen& g, const u32 node, const u32 scope) noexcept
    {
        const Node e = n(node);
        const Op gather = aggregate(e);
        if (gather != Op::end) {
            u32 array = none;
            spread(n(e.a).a, scope, array);
            if (array == none) {
                s.fail(e.at, "`", e.name, "` with one argument needs an array of parts, as in sum(node.power)");
                return {};
            }
            if (g.each) {
                s.fail(e.at, "aggregates cannot be nested");
                return {};
            }
            Gen sub{};
            sub.block = array;
            sub.mode = g.mode;
            sub.each = true;
            hoist(sub, n(e.a).a, scope);
            const Val v = value(sub, n(e.a).a, scope);
            emit(sub, e.at, Op::mov, 0U, v.reg);
            return invoke(g, sub, gather, e.at, 0U, scope, v.dim);
        }
        if (e.name == Str{"count"}) {
            const Path path = e.b == 1U && n(n(e.a).a).kind == Kind::ref ? resolve(n(e.a).a, scope, true) : Path{};
            if (path.array == none) {
                s.fail(e.at, "count(...) takes an array of parts");
                return {};
            }
            return Val{.reg = literal(g, e.at, p.blocks[path.array].count)};
        }
        Val arg[8]{};
        u32 count = 0U;
        for (u32 at = e.a; at != 0U && !bad(); at = n(at).next) {
            if (count == 8U) {
                s.fail(e.at, "a call takes at most eight arguments");
                return {};
            }
            arg[count++] = value(g, n(at).a, scope);
        }
        Op op{};
        u32 arity = 0U;
        if (function(e.name, op, arity)) {
            if (count != arity) {
                s.fail(e.at, "`", e.name, arity == 1U ? "` takes one argument" : "` takes two arguments");
                return {};
            }
            Val out{};
            if (op == Op::abs) {
                out.dim = arg[0].dim;
            } else if (op == Op::mod) {
                out.dim = join(arg[0], arg[1], e.at, "mod");
            } else if (op == Op::sqrt) {
                for (u32 i = 0U; i < 7U; ++i) {
                    if (arg[0].dim.half[i] % 2 != 0) {
                        s.fail(e.at, "this square root has no representable unit");
                        return {};
                    }
                    out.dim.half[i] = static_cast<signed char>(arg[0].dim.half[i] / 2);
                }
            } else if (op != Op::sign) {
                plain(arg[0], e.at, e.name);
            }
            out.reg = fresh(g);
            emit(g, e.at, op, out.reg, arg[0].reg, arg[1].reg);
            return out;
        }
        if ((e.name == Str{"min"} || e.name == Str{"max"}) && count >= 2U) {
            Val out = arg[0];
            for (u32 i = 1U; i < count; ++i) {
                out.dim = join(out, arg[i], e.at, e.name);
                out.zero = out.zero && arg[i].zero;
                const u32 reg = fresh(g);
                emit(g, e.at, e.name == Str{"min"} ? Op::min : Op::max, reg, out.reg, arg[i].reg);
                out.reg = reg;
            }
            return out;
        }
        if (e.name == Str{"clamp"} && count == 3U) {
            Val out = arg[0];
            out.dim = join(out, arg[1], e.at, "clamp");
            out.zero = out.zero && arg[1].zero;
            out.dim = join(out, arg[2], e.at, "clamp");
            const u32 low = fresh(g);
            emit(g, e.at, Op::max, low, arg[0].reg, arg[1].reg);
            out.reg = fresh(g);
            out.zero = false;
            emit(g, e.at, Op::min, out.reg, low, arg[2].reg);
            return out;
        }
        const Op draw = e.name == Str{"uniform"} && count == 2U ? Op::uniform : e.name == Str{"normal"} && count == 2U ? Op::normal
            : e.name == Str{"chance"} && count == 1U                                                                   ? Op::chance
            : e.name == Str{"exponential"} && count == 1U                                                              ? Op::expo
                                                                                                                       : Op::end;
        if (draw != Op::end) {
            if (g.mode != Mode::init && g.mode != Mode::handler) {
                s.fail(e.at, "random draws belong in handlers and initial values, where they happen once");
                return {};
            }
            g.random = true;
            Val out{};
            if (draw == Op::chance) {
                plain(arg[0], e.at, "a probability");
            } else if (draw == Op::normal && arg[0].warm) {
                clash(e.at, "normal", arg[0].dim, arg[1].dim);
            } else {
                out.dim = draw == Op::expo ? arg[0].dim : join(arg[0], arg[1], e.at, e.name);
            }
            out.reg = fresh(g);
            emit(g, e.at, draw, out.reg, arg[0].reg, arg[1].reg);
            return out;
        }
        s.fail(e.at, "unknown function `", e.name, "`, or the wrong number of arguments");
        return {};
    }

    Val value(Gen& g, const u32 node, const u32 scope) noexcept
    {
        const Nest nest{*this, n(node).at};
        if (bad() || node == 0U) {
            return {};
        }
        const Node e = n(node);
        switch (e.kind) {
            case Kind::num:
                return Val{.reg = literal(g, e.at, e.num), .dim = e.dim, .zero = e.num == 0.0 && e.text.len == 0U, .warm = (e.flag & 1U) != 0U};
            case Kind::ref: {
                if (e.name == Str{"time"} && e.b == 0U) {
                    g.deps.push(Dep{.need = Need::time});
                    const u32 reg = fresh(g);
                    emit(g, e.at, Op::time, reg);
                    return Val{.reg = reg, .dim = dim_time};
                }
                if (e.name == Str{"pi"} && e.b == 0U) {
                    return Val{.reg = literal(g, e.at, math::pi)};
                }
                if (e.name == Str{"index"} && e.b == 0U) {
                    if (g.block == 0U && scope == 0U) {
                        s.fail(e.at, "`index` only has a meaning inside an array of parts");
                    }
                    const u32 reg = fresh(g);
                    emit(g, e.at, Op::index, reg);
                    return Val{.reg = reg};
                }
                return load(g, node, scope);
            }
            case Kind::call:
                return call(g, node, scope);
            case Kind::neg:
            case Kind::inv: {
                Val v = value(g, e.a, scope);
                if (e.kind == Kind::inv) {
                    plain(v, e.at, "not");
                    v.zero = false;
                }
                const u32 reg = fresh(g);
                emit(g, e.at, e.kind == Kind::neg ? Op::neg : Op::inv, reg, v.reg);
                v.reg = reg;
                v.warm = false;
                return v;
            }
            case Kind::pick: {
                const Val test = value(g, e.a, scope);
                plain(test, e.at, "a condition");
                const u32 reg = fresh(g);
                const u32 keep = g.next;
                const u32 skip = emit(g, e.at, Op::skip, 0U, test.reg);
                const Val yes = value(g, e.b, scope);
                emit(g, e.at, Op::mov, reg, yes.reg);
                const u32 jump = emit(g, e.at, Op::jump, 0U);
                g.next = keep;
                g.code[skip].b = g.code.len;
                const Val no = value(g, e.c, scope);
                emit(g, e.at, Op::mov, reg, no.reg);
                g.next = keep;
                g.code[jump].b = g.code.len;
                return Val{.reg = reg, .dim = join(yes, no, e.at, "this choice"), .zero = yes.zero && no.zero};
            }
            case Kind::pow: {
                const Val base = value(g, e.a, scope);
                const Val power = value(g, e.b, scope);
                plain(power, e.at, "an exponent");
                Val out{};
                if (!base.dim.plain()) {
                    double k = 0.0;
                    if (!known(e.b, scope, 0U, k) || k * 2.0 != math::floor(k * 2.0) || math::abs(k) > 8.0) {
                        s.fail(e.at, "a quantity with a unit needs a fixed whole or half exponent");
                        return {};
                    }
                    for (u32 i = 0U; i < 7U; ++i) {
                        out.dim.half[i] = static_cast<signed char>(base.dim.half[i] * k);
                    }
                }
                out.reg = fresh(g);
                emit(g, e.at, Op::pow, out.reg, base.reg, power.reg);
                return out;
            }
            default:
                break;
        }
        if (e.kind < Kind::add || e.kind > Kind::any) {
            s.fail(e.at, "this is not a value");
            return {};
        }
        const Val a = value(g, e.a, scope);
        const Val b = value(g, e.b, scope);
        Val out{};
        switch (e.kind) {
            case Kind::add:
                if (a.warm || b.warm) {
                    s.fail(e.at, "adding a `degC` literal would also add its 273.15 K offset; write the difference in `K`");
                }
                [[fallthrough]];
            case Kind::sub:
                out.dim = join(a, b, e.at, e.kind == Kind::add ? "this sum" : "this difference");
                break;
            case Kind::mul:
                out.dim = blend(a.dim, b.dim, 1);
                break;
            case Kind::div:
                out.dim = blend(a.dim, b.dim, -1);
                break;
            case Kind::both:
            case Kind::any:
                plain(a, e.at, "and/or");
                plain(b, e.at, "and/or");
                break;
            default:
                static_cast<void>(join(a, b, e.at, "this comparison"));
                break;
        }
        out.reg = fresh(g);
        emit(g, e.at, binary(e.kind), out.reg, a.reg, b.reg);
        return out;
    }

    // One self-contained expression: result in register 0.
    u32 routine(const u32 node, const u32 scope, const Mode mode, const Dim* want, const Str what, Dim* got = nullptr) noexcept
    {
        Gen g{};
        g.block = p.scopes[scope].block;
        return routine(g, node, scope, mode, want, what, got);
    }

    u32 routine(Gen& g, const u32 node, const u32 scope, const Mode mode, const Dim* want, const Str what, Dim* got) noexcept
    {
        g.mode = mode;
        static_cast<void>(fresh(g));
        hoist(g, node, scope);
        const Val v = value(g, node, scope);
        emit(g, n(node).at, Op::mov, 0U, v.reg);
        if (want != nullptr && !v.zero && !(v.dim == *want)) {
            clash(n(node).at, what, *want, v.dim);
        }
        if (got != nullptr) {
            *got = v.dim;
        }
        return seal(g);
    }

    // ---- handlers --------------------------------------------------------

    void restart(Gen& g) noexcept
    {
        g.next = 0U;
        g.held.clear();
    }

    void body(Gen& g, u32 node, const u32 scope) noexcept
    {
        for (; node != 0U && !bad(); node = n(node).next) {
            const Nest nest{*this, n(node).at};
            const Node e = n(node);
            restart(g);
            switch (e.kind) {
                case Kind::set:
                    assign(g, e, scope);
                    break;
                case Kind::test: {
                    hoist(g, e.a, scope);
                    const Val test = value(g, e.a, scope);
                    plain(test, e.at, "a condition");
                    const u32 skip = emit(g, e.at, Op::skip, 0U, test.reg);
                    body(g, e.b, scope);
                    if (e.c != 0U) {
                        const u32 jump = emit(g, e.at, Op::jump, 0U);
                        g.code[skip].b = g.code.len;
                        body(g, e.c, scope);
                        g.code[jump].b = g.code.len;
                    } else {
                        g.code[skip].b = g.code.len;
                    }
                    break;
                }
                case Kind::send:
                    message(g, e, scope);
                    break;
                case Kind::note: {
                    u32 reg = none;
                    if (e.a != 0U) {
                        hoist(g, e.a, scope);
                        reg = value(g, e.a, scope).reg;
                    }
                    emit(g, e.at, Op::note, 0U, reg, node);
                    break;
                }
                case Kind::need: {
                    hoist(g, e.a, scope);
                    const Val test = value(g, e.a, scope);
                    plain(test, e.at, "a requirement");
                    emit(g, e.at, Op::need, 0U, test.reg, node);
                    break;
                }
                case Kind::stop:
                    emit(g, e.at, Op::stop, 0U);
                    break;
                default:
                    s.fail(e.at, "this is not a statement");
                    break;
            }
        }
    }

    [[nodiscard]] Path slot(const u32 node, const u32 scope) noexcept
    {
        Path path = resolve(node, scope);
        if (path.symbol == none) {
            return path;
        }
        const Symbol& sym = p.symbols[path.symbol];
        if (path.all) {
            s.fail(n(node).at, "pick one element to assign to, as in node[i].x");
        } else if (sym.kind != Kind::var && sym.kind != Kind::state && sym.kind != Kind::fault) {
            s.fail(n(node).at, "`", sym.name, "` cannot be assigned; only var, state and fault can");
        }
        return path;
    }

    void assign(Gen& g, const Node& e, const u32 scope) noexcept
    {
        const Path path = slot(e.a, scope);
        if (bad()) {
            return;
        }
        hoist(g, e.b, scope);
        hoist(g, path.index, scope);
        const Val v = value(g, e.b, scope);
        const Symbol& sym = p.symbols[path.symbol];
        if (!v.zero && !(v.dim == sym.dim)) {
            clash(e.at, "this assignment", sym.dim, v.dim);
        }
        if (path.index != 0U) {
            const Val at = value(g, path.index, scope);
            plain(at, e.at, "an array index");
            emit(g, e.at, Op::stx, at.reg, v.reg, sym.off, sym.block);
        } else {
            emit(g, e.at, sym.block == 0U ? Op::st : Op::str, 0U, v.reg, sym.off);
        }
    }

    void message(Gen& g, const Node& e, const u32 scope) noexcept
    {
        const Path link = resolve(e.a, scope);
        if (bad()) {
            return;
        }
        if (p.symbols[link.symbol].kind != Kind::link || link.all || link.stat != 0U) {
            s.fail(e.at, "`send` needs a link");
            return;
        }
        SendPlan plan{};
        plan.link = p.symbols[link.symbol].plan;
        hoist(g, e.b, scope);
        hoist(g, link.index, scope);
        for (u32 at = e.c; at != 0U; at = n(at).next) {
            hoist(g, n(at).b, scope);
            const Path to = slot(n(at).a, scope);
            hoist(g, to.index, scope);
        }
        if (e.b != 0U) {
            const Val size = value(g, e.b, scope);
            if (!size.zero && !(size.dim == dim_bits)) {
                clash(e.at, "a message size", dim_bits, size.dim);
            }
            plan.size = size.reg;
        }
        if (link.index != 0U) {
            plan.index = value(g, link.index, scope).reg;
        }
        for (u32 at = e.c; at != 0U && !bad(); at = n(at).next) {
            const Path path = slot(n(at).a, scope);
            if (bad()) {
                return;
            }
            const Symbol& sym = p.symbols[path.symbol];
            const Val v = value(g, n(at).b, scope);
            if (!v.zero && !(v.dim == sym.dim)) {
                clash(n(at).at, "this message", sym.dim, v.dim);
            }
            Target& target = plan.target[plan.count++];
            target.block = sym.block;
            target.off = sym.off;
            target.value = v.reg;
            target.on = sym.on;
            if (path.index != 0U) {
                target.index = value(g, path.index, scope).reg;
            }
        }
        g.random = true;
        emit(g, e.at, Op::send, 0U, 0U, p.sends.push(plan));
    }

    // ---- declarations ----------------------------------------------------

    struct Pending {
        u32 node{};
        u32 scope{};
        u32 symbol{};
    };
    Vec<Pending> pending{};
    Vec<Pending> states{};

    u32 reserve(const u32 block, const u32 count) noexcept
    {
        const u32 off = p.blocks[block].stride;
        p.blocks[block].stride += count;
        return off;
    }

    // `args` and `caller` describe the use site when expanding a part.
    void expand(u32 node, const u32 scope, const u32 args, const u32 caller) noexcept
    {
        for (; node != 0U && !bad(); node = n(node).next) {
            const Node e = n(node);
            const Nest nest{*this, e.at};
            Symbol sym{};
            sym.name = e.name;
            sym.kind = e.kind;
            sym.scope = scope;
            sym.block = p.scopes[scope].block;
            sym.node = node;
            sym.init = e.a;
            sym.from = scope;
            sym.unit = e.text;
            switch (e.kind) {
                case Kind::param:
                case Kind::input: {
                    for (u32 arg = args; arg != 0U; arg = n(arg).next) {
                        if (n(arg).name == e.name) {
                            sym.init = n(arg).a;
                            sym.from = caller;
                        }
                    }
                    if (sym.init == 0U) {
                        s.fail(e.at, "input `", e.name, "` is not connected where this part is used");
                        return;
                    }
                    if (e.kind == Kind::param) {
                        sym.off = reserve(sym.block, 1U);
                    }
                    const u32 at = enter(sym, e.at);
                    if (e.kind == Kind::param && at != none) {
                        p.inits.push(Init{.symbol = at});
                    }
                    break;
                }
                case Kind::let:
                    enter(sym, e.at);
                    break;
                case Kind::state:
                case Kind::var:
                case Kind::fault: {
                    sym.off = reserve(sym.block, 1U);
                    const u32 at = enter(sym, e.at);
                    if (at == none) {
                        return;
                    }
                    if (e.kind != Kind::fault) {
                        p.inits.push(Init{.symbol = at});
                    } else {
                        p.symbols[at].ready = true;
                        pending.push(Pending{.node = node, .scope = scope, .symbol = at});
                    }
                    if (e.kind == Kind::state) {
                        states.push(Pending{.node = node, .scope = scope, .symbol = at});
                    }
                    break;
                }
                case Kind::link: {
                    sym.off = reserve(sym.block, stat_count);
                    sym.ready = true;
                    sym.plan = p.links.push(LinkPlan{.block = sym.block, .off = sym.off});
                    const u32 at = enter(sym, e.at);
                    pending.push(Pending{.node = node, .scope = scope, .symbol = at});
                    break;
                }
                case Kind::measure: {
                    sym.off = reserve(sym.block, 2U);
                    sym.ready = true;
                    const u32 at = enter(sym, e.at);
                    pending.push(Pending{.node = node, .scope = scope, .symbol = at});
                    break;
                }
                case Kind::use:
                    use(e, sym, scope);
                    break;
                default:
                    pending.push(Pending{.node = node, .scope = scope, .symbol = none});
                    break;
            }
        }
    }

    void use(const Node& e, Symbol sym, const u32 scope) noexcept
    {
        u32 part = s.parts;
        while (part != 0U && !(n(part).name == e.text)) {
            part = n(part).next;
        }
        if (part == 0U) {
            s.fail(e.d, "unknown part `", e.text, "`");
            return;
        }
        for (u32 arg = e.a; arg != 0U; arg = n(arg).next) {
            bool hit = false;
            for (u32 d = n(part).a; d != 0U; d = n(d).next) {
                hit = hit || ((n(d).kind == Kind::input || n(d).kind == Kind::param) && n(d).name == n(arg).name);
            }
            for (u32 other = e.a; other != arg; other = n(other).next) {
                if (n(other).name == n(arg).name) {
                    s.fail(n(arg).at, "`", n(arg).name, "` is given twice");
                    return;
                }
            }
            if (!hit) {
                s.fail(n(arg).at, "this part has no input or parameter named `", n(arg).name, "`");
                return;
            }
        }
        Scope inner{};
        inner.name = e.name;
        inner.up = 0U;
        inner.owner = scope;
        inner.block = sym.block;
        u32 caller = scope;
        if (e.b != 0U) {
            if (sym.block != 0U) {
                s.fail(e.at, "an array of parts cannot contain another array");
                return;
            }
            double count = 0.0;
            if (!known(e.b, scope, 0U, count) || !(count >= 1.0 && count <= 1e8) || count != math::floor(count)) {
                s.fail(e.at, "an array needs a whole element count, at least 1, that is known before the run");
                return;
            }
            sym.array = p.blocks.push(Block{.count = static_cast<u32>(count)});
            inner.block = sym.array;
            inner.array = true;
        }
        // Arguments are read in the caller's scope but on the element's block.
        if (e.b != 0U) {
            Scope view = p.scopes[scope];
            view.block = inner.block;
            view.first = none;
            view.last = none;
            view.up = scope;
            view.owner = none;
            caller = p.scopes.push(view);
        }
        sym.inner = p.scopes.push(inner);
        sym.init = 0U;
        const u32 at = enter(sym, e.at);
        if (at == none) {
            return;
        }
        expand(n(part).a, p.symbols[at].inner, e.a, caller);
    }

    void begin_values() noexcept
    {
        for (auto& init : p.inits) {
            Symbol& sym = p.symbols[init.symbol];
            const Node decl = n(sym.node);
            const bool noted = (decl.flag & 2U) != 0U;
            Dim dim = decl.dim;
            Gen g{};
            g.block = sym.block;
            init.routine = routine(g, sym.init, sym.from, Mode::init, noted ? &dim : nullptr, "this initial value", noted ? nullptr : &dim);
            Symbol& done = p.symbols[init.symbol];
            done.dim = dim;
            done.ready = true;
            if (done.unit.len == 0U) {
                done.unit = n(done.init).kind == Kind::num ? n(done.init).text : Str{};
                if (done.unit.len == 0U && n(done.init).kind == Kind::ref && !builtin(n(done.init).name)) {
                    const Path path = resolve(done.init, done.from);
                    if (path.symbol != none) {
                        done.unit = p.symbols[path.symbol].unit;
                    }
                }
            }
            Text name{};
            p.put_symbol(name, init.symbol, none);
            init.stream = random::hash(name.view());
            if (bad()) {
                return;
            }
        }
    }

    // True when a timer depends on nothing but shared parameters, so that
    // every element of an array wakes at the same instants.
    [[nodiscard]] bool shared(const u32 r) const noexcept
    {
        const Routine& routine_ = p.routines[r];
        if (routine_.random) {
            return false;
        }
        for (u32 i = 0U; i < routine_.count; ++i) {
            const Op op = p.code[routine_.start + i].op;
            if (op == Op::index || op == Op::ldr || op == Op::ldx || op == Op::lds || op == Op::ldsr || op == Op::ldsx || op == Op::call || op == Op::time || (op >= Op::sum && op <= Op::most)) {
                return false;
            }
        }
        for (u32 i = 0U; i < routine_.deps; ++i) {
            const Dep& dep = p.deps[routine_.dep + i];
            bool steady = false;
            for (const auto& sym : p.symbols) {
                steady = steady || (dep.need == Need::slot && sym.kind == Kind::param && sym.block == 0U && sym.off == dep.off);
            }
            if (!steady) {
                return false;
            }
        }
        return true;
    }

    Task task(const Job job, const Pending& item) noexcept
    {
        Task out{};
        out.job = job;
        out.scope = item.scope;
        out.block = p.scopes[item.scope].block;
        out.node = item.node;
        Text name{};
        p.put_scope(name, item.scope, none);
        out.stream = random::fold(random::hash(name.view()), ++p.scopes[item.scope].tasks);
        return out;
    }

    void handlers() noexcept
    {
        // Arrival handlers first: a send must know whether its target has one.
        for (const auto& item : pending) {
            if (n(item.node).kind == Kind::on && !bad()) {
                const Path path = slot(n(item.node).a, item.scope);
                if (bad()) {
                    return;
                }
                Symbol& sym = p.symbols[path.symbol];
                if (path.index != 0U || sym.block != p.scopes[item.scope].block) {
                    s.fail(n(item.node).at, "declare `on` next to the var it listens to");
                } else if (sym.on != none) {
                    s.fail(n(item.node).at, "`", sym.name, "` already has an `on` handler");
                }
                sym.on = p.tasks.push(task(Job::on, item));
            }
        }
        const u32 listeners = p.tasks.len;
        for (const auto& item : pending) {
            if (bad()) {
                return;
            }
            const Node e = n(item.node);
            if (e.kind == Kind::link) {
                wire(e, item);
            }
        }
        for (const auto& item : pending) {
            const Node e = n(item.node);
            if (bad()) {
                return;
            }
            switch (e.kind) {
                case Kind::every: {
                    Task t = task(Job::every, item);
                    t.timer = routine(e.a, item.scope, Mode::handler, &dim_time, "a period");
                    t.cohort = shared(t.timer);
                    if (e.b != 0U) {
                        t.phase = routine(e.b, item.scope, Mode::handler, &dim_time, "a phase");
                        t.cohort = t.cohort && shared(t.phase);
                    }
                    t.body = handler(e.c, item.scope);
                    p.tasks.push(t);
                    break;
                }
                case Kind::at: {
                    Task t = task(Job::at, item);
                    t.timer = routine(e.a, item.scope, Mode::handler, &dim_time, "a time");
                    t.cohort = shared(t.timer);
                    t.body = handler(e.c, item.scope);
                    p.tasks.push(t);
                    break;
                }
                case Kind::when: {
                    Task t = task(Job::when, item);
                    const Dim flag{};
                    t.timer = routine(e.a, item.scope, Mode::plain, &flag, "a condition");
                    t.guard = p.guard_count;
                    p.guard_count += p.blocks[t.block].count;
                    t.body = handler(e.c, item.scope);
                    p.tasks.push(t);
                    break;
                }
                case Kind::fault: {
                    if (e.a == 0U) {
                        break;
                    }
                    Task on = task(Job::raise, item);
                    on.timer = routine(e.a, item.scope, Mode::handler, &dim_time, "a fault time");
                    on.cohort = shared(on.timer);
                    on.off = p.symbols[item.symbol].off;
                    p.tasks.push(on);
                    if (e.b != 0U) {
                        Task off = task(Job::clear, item);
                        off.phase = routine(e.b, item.scope, Mode::handler, &dim_time, "a fault duration");
                        off.cohort = on.cohort && shared(off.phase);  // booked when the fault is raised
                        off.off = on.off;
                        p.tasks.push(off);
                    }
                    break;
                }
                default:
                    break;
            }
        }
        for (u32 i = 0U; i < listeners && !bad(); ++i) {
            const Task t = p.tasks[i];
            p.tasks[i].body = handler(n(t.node).c, t.scope);
        }
        if (p.tasks.len >= unit_limit) {
            s.fail(0U, "the scenario has too many handlers");
        }
    }

    u32 handler(const u32 node, const u32 scope) noexcept
    {
        Gen g{};
        g.block = p.scopes[scope].block;
        g.mode = Mode::handler;
        body(g, node, scope);
        return seal(g);
    }

    void wire(const Node& e, const Pending& item) noexcept
    {
        struct Entry {
            Str name;
            Dim dim;
        };
        constexpr Entry table[7] = {
            {"rate", {{0, 0, -2, 0, 0, 0, 2}}},
            {"latency", dim_time},
            {"jitter", dim_time},
            {"loss", {}},
            {"queue", {}},
            {"retry", {}},
            {"timeout", dim_time},
        };
        for (u32 field = e.a; field != 0U && !bad(); field = n(field).next) {
            u32 at = 0U;
            while (at < 7U && !(table[at].name == n(field).name)) {
                ++at;
            }
            if (at == 7U) {
                s.fail(n(field).at, "a link has rate, latency, jitter, loss, queue, retry and timeout; not `", n(field).name, "`");
                return;
            }
            const u32 r = routine(n(field).a, item.scope, Mode::handler, &table[at].dim, "this link setting");
            if (p.routines[r].random) {
                s.fail(n(field).at, "link settings cannot draw random numbers; jitter and loss already do");
            }
            u32& plan = p.links[p.symbols[item.symbol].plan].routine[at];
            if (plan != none) {
                s.fail(n(field).at, "`", n(field).name, "` is given twice");
            }
            plan = r;
        }
    }

    void observers() noexcept
    {
        for (const auto& item : pending) {
            const Node e = n(item.node);
            if (bad()) {
                return;
            }
            if (e.kind == Kind::measure) {
                Dim dim = e.dim;
                const bool noted = (e.flag & 2U) != 0U;
                const u32 r = routine(e.a, item.scope, Mode::observe, noted ? &dim : nullptr, "this measure", noted ? nullptr : &dim);
                Symbol& sym = p.symbols[item.symbol];
                sym.dim = dim;
                if (sym.unit.len == 0U && n(e.a).kind == Kind::ref) {
                    const Path path = resolve(e.a, item.scope);
                    if (path.symbol != none) {
                        sym.unit = p.symbols[path.symbol].unit;
                    }
                }
                p.measures.push(Measure{.symbol = item.symbol, .routine = r, .kind = e.b});
            }
        }
        for (const auto& item : pending) {
            if (n(item.node).kind == Kind::expect && !bad()) {
                const Dim flag{};
                p.expects.push(routine(n(item.node).a, item.scope, Mode::observe, &flag, "an expectation"));
                p.expect_nodes.push(item.node);
            }
        }
    }

    void column(const Str name, const u32 symbol, const Dim& dim, const Str unit_text) noexcept
    {
        Column c{};
        c.symbol = symbol;
        c.name = p.names.buf.len;
        p.names.put(name);
        c.size = p.names.buf.len - c.name;
        c.unit = p.names.buf.len;
        Unit u{};
        if (unit_text.len != 0U && parse_unit(unit_text, u) && u.dim == dim) {
            p.names.put(unit_text);
            c.scale = u.scale;
            c.shift = u.shift;
        } else if (!dim.plain()) {
            put_dim(p.names, dim);
        }
        c.unit_size = p.names.buf.len - c.unit;
        p.columns.push(c);
    }

    void columns() noexcept
    {
        Gen g{};
        g.mode = Mode::observe;
        if (!s.trace.empty()) {
            for (const u32 node : s.trace) {
                hoist(g, node, 0U);
                const Val v = value(g, node, 0U);
                if (bad()) {
                    return;
                }
                emit(g, n(node).at, Op::out, 0U, v.reg, p.columns.len);
                const Path path = resolve(node, 0U);
                const Symbol& sym = p.symbols[path.symbol];
                column(Str{s.src.ptr + n(node).at, n(node).end - n(node).at}, path.symbol, v.dim, sym.unit);
            }
        } else {
            for (u32 i = 0U; i < p.symbols.len && p.columns.len < 512U && !bad(); ++i) {
                const Symbol sym = p.symbols[i];
                if (sym.block != 0U || (sym.kind != Kind::let && sym.kind != Kind::state && sym.kind != Kind::var && sym.kind != Kind::fault)) {
                    continue;
                }
                u32 reg = 0U;
                if (sym.kind == Kind::let) {
                    reg = let(g, i, n(sym.node).at);
                } else {
                    reg = fresh(g);
                    g.deps.push(Dep{.need = Need::slot, .off = sym.off});
                    emit(g, n(sym.node).at, sym.kind == Kind::state ? Op::lds : Op::ld, reg, 0U, sym.off);
                }
                emit(g, n(sym.node).at, Op::out, 0U, reg, p.columns.len);
                Text name{};
                p.put_symbol(name, i, none);
                column(name.view(), i, p.symbols[i].dim, p.symbols[i].unit);
            }
        }
        p.record = seal(g);
        // Check lets nobody reads, so a broken definition never hides.
        for (u32 i = 0U; i < p.symbols.len && !bad(); ++i) {
            if (p.symbols[i].kind == Kind::let || p.symbols[i].kind == Kind::input) {
                Gen scratch{};
                scratch.block = p.symbols[i].block;
                scratch.mode = Mode::observe;
                static_cast<void>(let(scratch, i, n(p.symbols[i].node).at));
            }
        }
    }

    // ---- islands ---------------------------------------------------------

    [[nodiscard]] static u32 root(Vec<u32>& up, u32 at) noexcept
    {
        while (up[at] != at) {
            up[at] = up[up[at]];
            at = up[at];
        }
        return at;
    }

    static void unite(Vec<u32>& up, const u32 a, const u32 b) noexcept
    {
        const u32 x = root(up, a);
        const u32 y = root(up, b);
        if (x != y) {
            up[most(x, y)] = least(x, y);
        }
    }

    [[nodiscard]] u32 slot_of(const u32 block, const u32 item, const u32 off) const noexcept
    {
        return p.blocks[block].base + item * p.blocks[block].stride + off;
    }

    u64 edges{};

    // Calls fn(slot) for everything a routine reads on one element, and
    // fn(none) if it reads the clock.
    template <typename Fn>
    void reads(const u32 r, const u32 item, const Fn& fn) noexcept
    {
        const Routine routine_ = p.routines[r];
        for (u32 i = 0U; i < routine_.deps && !bad(); ++i) {
            const Dep dep = p.deps[routine_.dep + i];
            if (++edges > s.limits.edges) {
                s.fail(0U, "the scenario has too many couplings between elements");
                return;
            }
            switch (dep.need) {
                case Need::slot:
                    fn(dep.off);
                    break;
                case Need::item:
                    fn(slot_of(dep.block, item, dep.off));
                    break;
                case Need::time:
                    fn(none);
                    break;
                case Need::each:
                    for (u32 k = 0U; k < p.blocks[dep.block].count && !bad(); ++k) {
                        reads(dep.sub, k, fn);
                    }
                    break;
                case Need::pick:
                case Need::call: {
                    double at = 0.0;
                    if (!known(dep.node, dep.scope, item, at)) {
                        s.fail(n(dep.node).at, "inside a rate or a condition, an array index must be known before the run");
                        return;
                    }
                    if (at >= 0.0 && at < p.blocks[dep.block].count) {
                        const auto k = static_cast<u32>(at);
                        if (dep.need == Need::pick) {
                            fn(slot_of(dep.block, k, dep.off));
                        } else {
                            reads(dep.sub, k, fn);
                        }
                    }
                    break;
                }
            }
        }
    }

    u32 visits{};

    // d(node)/d(state): 0 absent, 1 linear (slope in `out`), 2 anything else.
    // A `slope` node of 0 stands for the constant zero.
    u32 slope(const u32 node, const u32 scope, const u32 state, u32& out) noexcept
    {
        const Nest nest{*this, n(node).at};
        out = 0U;
        // Lets that use lets can double the work at each level. Past this
        // budget the numerical solver is the better deal.
        if (++visits > 20000U || bad()) {
            return 2U;
        }
        const Node e = n(node);
        u32 da = 0U;
        u32 db = 0U;
        switch (e.kind) {
            case Kind::num:
                return 0U;
            case Kind::ref: {
                if (e.name == Str{"index"} || e.name == Str{"pi"}) {
                    return 0U;
                }
                if (e.name == Str{"time"}) {
                    return 2U;
                }
                const Path path = resolve(node, scope);
                if (path.symbol == none) {
                    return 2U;
                }
                if (path.symbol == state && path.index == 0U) {
                    Node one{};
                    one.kind = Kind::num;
                    one.at = e.at;
                    one.num = 1.0;
                    out = s.nodes.push(one);
                    return 1U;
                }
                const Symbol sym = p.symbols[path.symbol];
                if (sym.kind == Kind::state || path.index != 0U) {
                    return 2U;
                }
                if (sym.kind == Kind::let || sym.kind == Kind::input) {
                    if (sym.from != scope) {
                        // The slope must read in one scope; only accept independence.
                        return slope(sym.init, sym.from, state, da) == 0U ? 0U : 2U;
                    }
                    return slope(sym.init, sym.from, state, out);
                }
                return 0U;
            }
            case Kind::neg: {
                const u32 a = slope(e.a, scope, state, da);
                if (a == 1U) {
                    out = s.make(Kind::neg, e.at, da);
                }
                return a;
            }
            case Kind::add:
            case Kind::sub: {
                const u32 a = slope(e.a, scope, state, da);
                const u32 b = slope(e.b, scope, state, db);
                if (a == 2U || b == 2U) {
                    return 2U;
                }
                if (a == 1U && b == 1U) {
                    out = s.make(e.kind, e.at, da, db);
                } else if (a == 1U) {
                    out = da;
                } else if (b == 1U) {
                    out = e.kind == Kind::add ? db : s.make(Kind::neg, e.at, db);
                }
                return most(a, b);
            }
            case Kind::mul: {
                const u32 a = slope(e.a, scope, state, da);
                const u32 b = slope(e.b, scope, state, db);
                if (a == 2U || b == 2U || (a == 1U && b == 1U)) {
                    return 2U;
                }
                if (a == 1U) {
                    out = s.make(Kind::mul, e.at, da, e.b);
                } else if (b == 1U) {
                    out = s.make(Kind::mul, e.at, e.a, db);
                }
                return most(a, b);
            }
            case Kind::div: {
                const u32 a = slope(e.a, scope, state, da);
                if (a == 2U || slope(e.b, scope, state, db) != 0U) {
                    return 2U;
                }
                if (a == 1U) {
                    out = s.make(Kind::div, e.at, da, e.b);
                }
                return a;
            }
            case Kind::pick: {
                u32 test = 0U;
                if (slope(e.a, scope, state, test) != 0U) {
                    return 2U;
                }
                const u32 a = slope(e.b, scope, state, da);
                const u32 b = slope(e.c, scope, state, db);
                // Mixed branches would need a typed zero; leave them to the solver.
                if (a != b) {
                    return 2U;
                }
                if (a == 1U) {
                    out = s.make(Kind::pick, e.at, e.a, da, db);
                }
                return a;
            }
            case Kind::call: {
                if (e.name == Str{"count"}) {
                    return 0U;
                }
                if (aggregate(e) != Op::end) {
                    return 2U;
                }
                for (u32 arg = e.a; arg != 0U; arg = n(arg).next) {
                    if (slope(n(arg).a, scope, state, da) != 0U) {
                        return 2U;
                    }
                }
                return 0U;
            }
            default: {
                const u32 a = slope(e.a, scope, state, da);
                const u32 b = e.kind == Kind::inv ? 0U : slope(e.b, scope, state, db);
                return a == 0U && b == 0U ? 0U : 2U;
            }
        }
    }

    void clusters() noexcept
    {
        // Which states of a block feed each other's rates?
        Vec<u32> up{};
        for (u32 i = 0U; i < states.len; ++i) {
            up.push(i);
        }
        Vec<u32> start{};
        Vec<u32> owner{};
        for (const auto& block : p.blocks) {
            start.push(owner.len);
            owner.resize(owner.len + block.stride, none);
        }
        for (u32 i = 0U; i < states.len; ++i) {
            const Symbol& sym = p.symbols[states[i].symbol];
            owner[start[sym.block] + sym.off] = i;
        }
        for (u32 i = 0U; i < states.len && !bad(); ++i) {
            const Symbol sym = p.symbols[states[i].symbol];
            Dim want = blend(sym.dim, dim_time, -1);
            const u32 r = routine(n(sym.node).b, states[i].scope, Mode::plain, &want, "this rate (unit per second)");
            const Routine routine_ = p.routines[r];
            for (u32 k = 0U; k < routine_.deps; ++k) {
                const Dep& dep = p.deps[routine_.dep + k];
                const bool mine = (dep.need == Need::slot && sym.block == 0U) || (dep.need == Need::item && dep.block == sym.block);
                if (mine && owner[start[sym.block] + dep.off] != none) {
                    unite(up, i, owner[start[sym.block] + dep.off]);
                }
            }
        }
        for (u32 i = 0U; i < states.len && !bad(); ++i) {
            if (root(up, i) != i) {
                continue;
            }
            const Symbol first = p.symbols[states[i].symbol];
            Gen g{};
            g.block = first.block;
            g.mode = Mode::plain;
            Cluster c{.block = first.block, .first = p.state_off.len};
            for (u32 k = i; k < states.len && !bad(); ++k) {
                if (root(up, k) != i) {
                    continue;
                }
                const Symbol sym = p.symbols[states[k].symbol];
                const u32 rate = n(sym.node).b;
                hoist(g, rate, states[k].scope);
                const u32 keep = g.next;
                const Val v = value(g, rate, states[k].scope);
                emit(g, n(rate).at, Op::rate, 0U, v.reg, c.count);
                g.next = keep;
                p.state_off.push(sym.off);
                ++c.count;
            }
            c.routine = seal(g);
            if (c.count == 1U && s.solver == 0U && !bad()) {
                u32 node = 0U;
                visits = 0U;
                const u32 form = slope(n(first.node).b, states[i].scope, states[i].symbol, node);
                if (form == 1U && !bad()) {
                    c.slope = routine(node, states[i].scope, Mode::plain, nullptr, "a slope");
                } else if (form == 0U) {
                    Node zero{};
                    zero.kind = Kind::num;
                    c.slope = routine(s.nodes.push(zero), states[i].scope, Mode::plain, nullptr, "a slope");
                }
            }
            p.clusters.push(c);
        }
    }

    // The common case: no element's continuous values depend on those of
    // another, and no condition watches them. Then every cluster instance is an
    // island, and all tables can be written in order. False if it is not so.
    [[nodiscard]] bool apart() noexcept
    {
        if (p.guard_count != 0U) {
            return false;
        }
        Vec<u32> shape_at{};
        u32 shape = 0U;
        for (const auto& block : p.blocks) {
            shape_at.push(shape);
            shape += block.stride;
        }
        Vec<u32> holder{};  // place in a layout -> cluster that has it as a state
        holder.resize(shape, none);
        u64 total = 0U;
        u64 walked = 0U;
        for (u32 c = 0U; c < p.clusters.len; ++c) {
            const Cluster& cluster = p.clusters[c];
            total += p.blocks[cluster.block].count;
            walked += u64{3U} * p.routines[cluster.routine].deps * p.blocks[cluster.block].count;
            for (u32 k = 0U; k < cluster.count; ++k) {
                holder[shape_at[cluster.block] + p.state_off[cluster.first + k]] = c;
            }
        }
        if (edges + walked > s.limits.edges) {
            return false;  // the long way finds out where it stops
        }
        // Which clusters read a place, each once and in order.
        Vec<u32> reads_at{};
        Vec<u32> readers{};
        reads_at.resize(shape + 1U, 0U);
        Vec<u32> latest{};
        Vec<u32> next{};
        for (u32 pass = 0U; pass < 2U; ++pass) {
            latest.clear();
            latest.resize(shape, none);
            for (u32 c = 0U; c < p.clusters.len; ++c) {
                const Cluster& cluster = p.clusters[c];
                const Routine& r = p.routines[cluster.routine];
                for (u32 i = 0U; i < r.deps; ++i) {
                    const Dep& dep = p.deps[r.dep + i];
                    if (dep.need == Need::time) {
                        continue;
                    }
                    const bool own = dep.need == Need::item && dep.block == cluster.block;
                    const bool top = dep.need == Need::slot && dep.off < p.blocks[0].stride;
                    if (!own && !top) {
                        return false;
                    }
                    const u32 place = (own ? shape_at[cluster.block] : 0U) + dep.off;
                    if (holder[place] != none) {
                        if (holder[place] != c) {
                            return false;
                        }
                        continue;
                    }
                    if (latest[place] == c) {
                        continue;
                    }
                    latest[place] = c;
                    if (pass == 0U) {
                        ++reads_at[place + 1U];
                    } else {
                        readers[next[place]++] = c;
                    }
                }
            }
            if (pass == 0U) {
                for (u32 i = 0U; i < shape; ++i) {
                    reads_at[i + 1U] += reads_at[i];
                }
                next.assign(reads_at);
                readers.resize(reads_at.back());
            }
        }
        edges += walked;
        const u32 count = static_cast<u32>(total);
        p.members.reserve(count);
        p.member_at.reserve(count + 1U);
        for (u32 c = 0U; c < p.clusters.len; ++c) {
            Cluster& cluster = p.clusters[c];
            cluster.base = p.members.len;
            p.widest = most(p.widest, cluster.count);
            for (u32 item = 0U; item < p.blocks[cluster.block].count; ++item) {
                p.member_at.push(p.members.len);
                const u32 at = p.members.push(Member{.cluster = c, .item = item});
                for (u32 k = 0U; k < cluster.count; ++k) {
                    p.home[slot_of(cluster.block, item, p.state_off[cluster.first + k])] = at;
                }
            }
        }
        p.member_at.push(count);
        p.island_guard_at.resize(count + 1U, 0U);
        p.watch_at.reserve(p.slots + 1U);
        p.watch_at.push(0U);
        for (u32 b = 0U; b < p.blocks.len; ++b) {
            const Block& block = p.blocks[b];
            for (u32 item = 0U; item < block.count; ++item) {
                for (u32 off = 0U; off < block.stride; ++off) {
                    for (u32 i = reads_at[shape_at[b] + off]; i < reads_at[shape_at[b] + off + 1U]; ++i) {
                        const Cluster& cluster = p.clusters[readers[i]];
                        if (cluster.block == b) {
                            p.watchers.push(cluster.base + item);
                            continue;
                        }
                        for (u32 k = 0U; k < p.blocks[cluster.block].count; ++k) {
                            p.watchers.push(cluster.base + k);
                        }
                    }
                    p.watch_at.push(p.watchers.len);
                }
            }
        }
        return true;
    }

    void islands() noexcept
    {
        u64 total = 0U;
        for (auto& block : p.blocks) {
            block.base = static_cast<u32>(total);
            total += u64{block.count} * block.stride;
            if (total > s.limits.slots) {
                s.fail(0U, "the scenario needs more stored values than its limit allows");
                return;
            }
        }
        p.slots = static_cast<u32>(total);
        for (auto& link : p.links) {
            link.first = p.link_count;
            p.link_count += p.blocks[link.block].count;
        }
        if (p.clusters.empty() && p.guard_count == 0U && !s.limits.plain) {
            p.member_at.push(0U);
            p.island_guard_at.push(0U);
            p.shortcut = true;
            return;
        }
        p.home.resize(p.slots, none);
        if (!s.limits.plain && apart()) {
            p.shortcut = true;
            return;
        }
        Vec<u32> up{};
        Vec<Member> owner{};
        for (u32 c = 0U; c < p.clusters.len; ++c) {
            Cluster& cluster = p.clusters[c];
            cluster.base = up.len;
            for (u32 item = 0U; item < p.blocks[cluster.block].count; ++item) {
                const u32 at = up.len;
                up.push(at);
                owner.push(Member{.cluster = c, .item = item});
                for (u32 k = 0U; k < cluster.count; ++k) {
                    p.home[slot_of(cluster.block, item, p.state_off[cluster.first + k])] = at;
                }
            }
        }
        const u32 real_count = up.len;
        for (u32 at = 0U; at < real_count && !bad(); ++at) {
            reads(p.clusters[owner[at].cluster].routine, owner[at].item, [&](const u32 slot_) {
                if (slot_ != none && p.home[slot_] != none) {
                    unite(up, at, p.home[slot_]);
                }
            });
        }
        // A condition over continuous values joins the islands it watches.
        p.guard_home.resize(p.guard_count, none);
        for (const auto& t : p.tasks) {
            for (u32 item = 0U; t.job == Job::when && item < p.blocks[t.block].count && !bad(); ++item) {
                u32 seat = none;
                bool clock = false;
                reads(t.timer, item, [&](const u32 slot_) {
                    if (slot_ == none) {
                        clock = true;
                    } else if (p.home[slot_] != none) {
                        if (seat == none) {
                            seat = p.home[slot_];
                        } else {
                            unite(up, seat, p.home[slot_]);
                        }
                    }
                });
                if (seat == none && clock) {
                    seat = up.len;
                    up.push(seat);
                }
                p.guard_home[t.guard + item] = seat;
            }
        }
        if (bad()) {
            return;
        }
        // Number islands by their first member and list members in order.
        Vec<u32> number{};
        number.resize(up.len, none);
        u32 count = 0U;
        for (u32 at = 0U; at < up.len; ++at) {
            const u32 top = root(up, at);
            if (number[top] == none) {
                number[top] = count++;
            }
            number[at] = number[top];
        }
        p.member_at.resize(count + 1U, 0U);
        for (u32 at = 0U; at < real_count; ++at) {
            ++p.member_at[number[at] + 1U];
        }
        for (u32 i = 0U; i < count; ++i) {
            p.member_at[i + 1U] += p.member_at[i];
        }
        Vec<u32> fill{};
        fill.assign(p.member_at);
        p.members.resize(real_count);
        Vec<u32> width{};
        width.resize(count, 0U);
        for (u32 at = 0U; at < real_count; ++at) {
            p.members[fill[number[at]]++] = owner[at];
            width[number[at]] += p.clusters[owner[at].cluster].count;
            p.widest = most(p.widest, width[number[at]]);
        }
        for (auto& home : p.home) {
            home = home == none ? none : number[home];
        }
        for (auto& home : p.guard_home) {
            home = home == none ? none : number[home];
        }
        p.island_guard_at.resize(count + 1U, 0U);
        for (const u32 home : p.guard_home) {
            if (home != none) {
                ++p.island_guard_at[home + 1U];
            }
        }
        for (u32 i = 0U; i < count; ++i) {
            p.island_guard_at[i + 1U] += p.island_guard_at[i];
        }
        fill.assign(p.island_guard_at);
        p.island_guards.resize(p.island_guard_at.back());
        for (u32 g = 0U; g < p.guard_home.len; ++g) {
            if (p.guard_home[g] != none) {
                p.island_guards[fill[p.guard_home[g]]++] = g;
            }
        }
        // Who must be told when a stored value changes?
        p.watch_at.resize(p.slots + 1U, 0U);
        Vec<u32> latest{};
        for (u32 pass = 0U; pass < 2U && !bad(); ++pass) {
            latest.clear();
            latest.resize(p.slots, none);
            const auto visit = [&](const u32 slot_, const u32 reader) {
                if (slot_ == none || p.home[slot_] != none || latest[slot_] == reader) {
                    return;
                }
                latest[slot_] = reader;
                if (pass == 0U) {
                    ++p.watch_at[slot_ + 1U];
                } else {
                    p.watchers[fill[slot_]++] = reader;
                }
            };
            for (u32 at = 0U; at < real_count; ++at) {
                reads(p.clusters[owner[at].cluster].routine, owner[at].item, [&](const u32 slot_) { visit(slot_, number[at]); });
            }
            for (const auto& t : p.tasks) {
                for (u32 item = 0U; t.job == Job::when && item < p.blocks[t.block].count; ++item) {
                    const u32 g = t.guard + item;
                    const u32 reader = p.guard_home[g] == none ? g | guard_bit : p.guard_home[g];
                    reads(t.timer, item, [&](const u32 slot_) { visit(slot_, reader); });
                }
            }
            if (pass == 0U) {
                for (u32 i = 0U; i < p.slots; ++i) {
                    p.watch_at[i + 1U] += p.watch_at[i];
                }
                fill.assign(p.watch_at);
                p.watchers.resize(p.watch_at.back());
            }
        }
    }

    void run() noexcept
    {
        p.scopes.push(Scope{});
        p.blocks.push(Block{});
        expand(s.decls, 0U, 0U, 0U);
        if (!bad()) {
            begin_values();
        }
        if (!bad()) {
            handlers();
        }
        if (!bad()) {
            clusters();
        }
        if (!bad()) {
            observers();
        }
        if (!bad()) {
            columns();
        }
        if (!bad()) {
            p.tasks.push(Task{.job = Job::record, .cohort = true});
            islands();
        }
        for (auto& t : p.tasks) {
            t.draw = p.draws;
            p.draws += t.body != none || t.timer != none || t.phase != none ? p.blocks[t.block].count : 0U;
        }
        for (u32 i = 0U; i < p.symbols.len && !bad(); ++i) {
            const Node& e = n(p.symbols[i].node);
            double low = 0.0;
            double high = 0.0;
            if (p.symbols[i].kind == Kind::param && e.b != 0U && known(e.b, p.symbols[i].scope, 0U, low) && known(e.c, p.symbols[i].scope, 0U, high)) {
                // Forgives the rounding of a unit conversion, nothing more.
                const double slack = 1e-12 * (math::abs(low) + math::abs(high));
                p.symbols[i].low = low - slack;
                p.symbols[i].high = high + slack;
            }
        }
        u64 hash = random::hash(s.src);
        for (const auto& o : p.overrides) {
            settable(o);
            hash = random::fold(hash, random::hash(Str{p.override_names.buf.ptr + o.name, o.size}));
            hash = random::fold(hash, bits(o.value));
        }
        p.hash = hash;
    }

    // A misspelled name or a forgotten unit must not pass silently.
    void settable(const Override& o) noexcept
    {
        const Str name{p.override_names.buf.ptr + o.name, o.size};
        const auto accepts = [](const Symbol& sym) { return sym.kind == Kind::param || sym.kind == Kind::var || sym.kind == Kind::state; };
        u32 symbol = none;
        for (u32 i = 0U; i < p.symbols.len && symbol == none; ++i) {
            Text full{};
            p.put_symbol(full, i, none);
            symbol = accepts(p.symbols[i]) && full.view() == name ? i : none;
        }
        u32 element = 0U;
        if (symbol == none && (!p.resolve(name, symbol, element) || !accepts(p.symbols[symbol]))) {
            s.fail(0U, "nothing named `", name, "` can be set");
            return;
        }
        const Symbol& sym = p.symbols[symbol];
        if (!o.exact && !(o.dim == sym.dim)) {
            s.fail(0U, "the value for `", name, sym.dim.plain() ? Str{"` must not have a unit"} : Str{"` needs the right unit, as in the scenario"});
        }
    }
};

// Parses `30 degC` or `0.5` for command lines and controls.
[[nodiscard]] inline bool parse_value(const Str text, double& out, Dim& dim) noexcept
{
    u32 at = 0U;
    while (at < text.len && text.ptr[at] == ' ') {
        ++at;
    }
    const bool minus = at < text.len && text.ptr[at] == '-';
    at += minus ? 1U : 0U;
    if (!parse_number(text, at, out)) {
        return false;
    }
    out = minus ? -out : out;
    while (at < text.len && text.ptr[at] == ' ') {
        ++at;
    }
    dim = Dim{};
    if (at == text.len) {
        return true;
    }
    Unit unit{};
    if (!parse_unit(Str{text.ptr + at, text.len - at}, unit)) {
        return false;
    }
    out = out * unit.scale + unit.shift;
    dim = unit.dim;
    return finite(out);
}

// Sets a value already in SI units.
inline void override_with(Program& p, const Str name, const double value) noexcept
{
    const u32 at = p.override_names.buf.len;
    p.override_names.put(name);
    p.overrides.push(Override{.name = at, .size = name.len, .value = value, .exact = true});
}

// Sets a value the user wrote; its dimension must match.
inline void override_with(Program& p, const Str name, const double value, const Dim& dim) noexcept
{
    override_with(p, name, value);
    p.overrides[p.overrides.len - 1U].dim = dim;
    p.overrides[p.overrides.len - 1U].exact = false;
}

// Compiles `text` into `program`. On failure program.syntax.fault says why.
inline bool compile(Program& program, const Str text) noexcept
{
    for (u32 i = 0U; i < text.len; ++i) {
        program.source.push(text.ptr[i]);
    }
    program.syntax.parse(Str{program.source.ptr, program.source.len});
    if (!program.syntax.fault.set) {
        Compiler compiler{program};
        compiler.run();
    }
    return !program.syntax.fault.set;
}

}  // namespace arc::engine
