#pragma once

// JSON views of programs, notes and results, shared by every front end.

#include "arc/engine/world.hpp"

namespace arc::engine {

inline constexpr Str engine_version = "0.1.0";

struct Json {
    Text& out;
    bool comma{};

    void sep() noexcept
    {
        if (comma) {
            out.put(',');
        }
        comma = true;
    }
    void text(const Str s) noexcept
    {
        constexpr char hex[] = "0123456789abcdef";
        out.put('"');
        for (u32 i = 0U; i < s.len; ++i) {
            const char c = s.ptr[i];
            if (c == '"' || c == '\\') {
                out.put('\\').put(c);
            } else if (static_cast<u8>(c) < 0x20U) {
                out.put(Str{"\\u00"}).put(hex[static_cast<u8>(c) >> 4U]).put(hex[static_cast<u8>(c) & 15U]);
            } else {
                out.put(c);
            }
        }
        out.put('"');
    }
    Json& key(const Str name) noexcept
    {
        sep();
        text(name);
        out.put(':');
        comma = false;
        return *this;
    }
    Json& open(const char c) noexcept
    {
        sep();
        out.put(c);
        comma = false;
        return *this;
    }
    Json& close(const char c) noexcept
    {
        out.put(c);
        comma = true;
        return *this;
    }
    Json& put(const Str s) noexcept
    {
        sep();
        text(s);
        return *this;
    }
    Json& put(const double x) noexcept
    {
        sep();
        out.put(x);
        return *this;
    }
    Json& put(const u32 x) noexcept
    {
        sep();
        out.put(u64{x});
        return *this;
    }
    Json& flag(const bool x) noexcept
    {
        sep();
        out.put(x ? Str{"true"} : Str{"false"});
        return *this;
    }
};

inline void put_hash(Text& out, const u64 hash) noexcept
{
    constexpr char hex[] = "0123456789abcdef";
    for (u32 i = 0U; i < 16U; ++i) {
        out.put(hex[(hash >> (60U - 4U * i)) & 15U]);
    }
}

// Writes {"message":..,"line":..,"column":..,"at":..} for a compile error.
inline void describe_fault(const Program& p, Text& out) noexcept
{
    Json j{out};
    const u32 at = least(p.syntax.fault.at, p.source.len);
    u32 line = 1U;
    u32 column = 1U;
    for (u32 i = 0U; i < at; ++i) {
        ++column;
        if (p.source[i] == '\n') {
            ++line;
            column = 1U;
        }
    }
    j.open('{').key("message").put(p.syntax.fault.text.view());
    j.key("line").put(line).key("column").put(column).key("at").put(at).close('}');
}

struct Describer {
    const Program& p;
    World& w;
    Json j;

    Unit unit(const Dim& dim, const Str noted) noexcept
    {
        Unit u{};
        if (noted.len != 0U && parse_unit(noted, u) && u.dim == dim) {
            j.key("unit").put(noted);
        } else {
            u = Unit{};
            Text text{};
            put_dim(text, dim);
            j.key("unit").put(text.view());
        }
        j.key("scale").put(u.scale).key("shift").put(u.shift);
        return u;
    }

    void name(const u32 symbol, const u32 item) noexcept
    {
        Text text{};
        p.put_symbol(text, symbol, item);
        j.key("name").put(text.view());
    }

    // Every path an expression mentions, as written.
    void paths(const u32 node, const u32 depth = 0U) noexcept
    {
        if (node == 0U || depth > 200U) {
            return;
        }
        const Node& e = p.node(node);
        if (e.kind == Kind::num) {
            return;
        }
        if (e.kind == Kind::ref) {
            if (!Compiler::builtin(e.name)) {
                j.put(Str{p.source.ptr + e.at, e.end - e.at});
            }
            paths(e.a, depth + 1U);
            return;
        }
        if (e.kind == Kind::call) {
            for (u32 arg = e.a; arg != 0U; arg = p.node(arg).next) {
                paths(p.node(arg).a, depth + 1U);
            }
            return;
        }
        paths(e.a, depth + 1U);
        paths(e.b, depth + 1U);
        paths(e.c, depth + 1U);
    }

    void span(const Node& node) noexcept
    {
        j.key("at").put(node.at).key("end").put(node.end);
    }

    void run() noexcept
    {
        const Syntax& s = p.syntax;
        j.open('{').key("title").put(s.title).key("about").put(s.about);
        j.key("seed").put(static_cast<double>(s.seed)).key("span").put(s.span).key("sample").put(s.sample);
        j.key("slots").put(p.slots).key("islands").put(p.islands()).key("handlers").put(p.tasks.len - 1U);
        j.key("columns").open('[');
        for (const auto& c : p.columns) {
            j.open('{').key("name").put(Str{p.names.buf.ptr + c.name, c.size}).key("unit").put(Str{p.names.buf.ptr + c.unit, c.unit_size});
            j.key("scale").put(c.scale).key("shift").put(c.shift);
            const Kind kind = p.symbols[c.symbol].kind;
            j.key("kind").put(kind == Kind::state ? Str{"state"} : kind == Kind::var ? Str{"var"}
                                  : kind == Kind::fault                              ? Str{"fault"}
                                                                                     : Str{"let"});
            j.key("line").put(w.line_of(p.node(p.symbols[c.symbol].node).at)).close('}');
        }
        j.close(']').key("params").open('[');
        for (u32 i = 0U; i < p.symbols.len; ++i) {
            const Symbol& sym = p.symbols[i];
            if (sym.kind != Kind::param || sym.block != 0U) {
                continue;
            }
            const Node& node = p.node(sym.node);
            j.open('{');
            name(i, none);
            unit(sym.dim, sym.unit);
            j.key("value").put(w.v[w.slot_of(i, 0U)]);
            if (node.b != 0U) {
                Compiler probe{const_cast<Program&>(p)};
                double low = 0.0;
                double high = 0.0;
                if (probe.known(node.b, sym.scope, 0U, low) && probe.known(node.c, sym.scope, 0U, high)) {
                    j.key("low").put(low).key("high").put(high);
                }
            }
            j.key("help").put(node.help).key("fixed").flag(sym.fixed);
            const Node& init = p.node(sym.init);
            j.key("literal").flag(init.kind == Kind::num);
            span(init);
            j.key("line").put(w.line_of(node.at)).close('}');
        }
        j.close(']').key("faults").open('[');
        for (u32 i = 0U; i < p.symbols.len; ++i) {
            const Symbol& sym = p.symbols[i];
            if (sym.kind == Kind::fault) {
                j.open('{');
                name(i, sym.block == 0U ? none : 0U);
                j.key("count").put(p.blocks[sym.block].count).key("help").put(p.node(sym.node).help);
                j.key("line").put(w.line_of(p.node(sym.node).at)).close('}');
            }
        }
        j.close(']').key("parts").open('[');
        for (u32 part = s.parts; part != 0U; part = p.node(part).next) {
            const Node& node = p.node(part);
            j.open('{').key("name").put(node.name);
            span(node);
            j.key("inputs").open('[');
            for (u32 d = node.a; d != 0U; d = p.node(d).next) {
                if (p.node(d).kind == Kind::input) {
                    j.open('{').key("name").put(p.node(d).name).key("optional").flag(p.node(d).a != 0U).close('}');
                }
            }
            j.close(']').key("outputs").open('[');
            for (u32 d = node.a; d != 0U; d = p.node(d).next) {
                const Kind kind = p.node(d).kind;
                if (kind == Kind::let || kind == Kind::state || kind == Kind::var || kind == Kind::fault) {
                    j.put(p.node(d).name);
                }
            }
            j.close(']').close('}');
        }
        j.close(']').key("items").open('[');
        for (u32 d = s.decls; d != 0U; d = p.node(d).next) {
            const Node& node = p.node(d);
            constexpr Str kinds[] = {"param", "input", "let", "state", "var", "fault", "link", "use"};
            if (node.kind < Kind::param || node.kind > Kind::use || node.kind == Kind::param) {
                continue;
            }
            j.open('{').key("kind").put(kinds[static_cast<u32>(node.kind) - static_cast<u32>(Kind::param)]).key("name").put(node.name);
            span(node);
            j.key("line").put(w.line_of(node.at));
            if (node.kind == Kind::use) {
                u32 symbol = p.scopes[0U].first;
                while (symbol != none && !(p.symbols[symbol].name == node.name)) {
                    symbol = p.symbols[symbol].next;
                }
                j.key("part").put(node.text).key("count").put(p.symbols[symbol].array == none ? 1U : p.blocks[p.symbols[symbol].array].count);
                j.key("array").flag(node.b != 0U).key("args").open('[');
                for (u32 arg = node.a; arg != 0U; arg = p.node(arg).next) {
                    j.open('{').key("name").put(p.node(arg).name);
                    span(p.node(arg));
                    j.key("from").open('[');
                    paths(p.node(arg).a);
                    j.close(']').close('}');
                }
                j.close(']');
            } else if (node.kind == Kind::let || node.kind == Kind::state) {
                j.key("from").open('[');
                paths(node.kind == Kind::let ? node.a : node.b);
                j.close(']');
            }
            j.close('}');
        }
        j.close(']').key("links").open('[');
        for (u32 i = 0U; i < p.symbols.len; ++i) {
            if (p.symbols[i].kind == Kind::link) {
                j.open('{');
                name(i, p.symbols[i].block == 0U ? none : 0U);
                j.key("count").put(p.blocks[p.symbols[i].block].count).close('}');
            }
        }
        j.close(']').key("measures").open('[');
        for (const auto& m : p.measures) {
            j.open('{');
            name(m.symbol, none);
            unit(p.symbols[m.symbol].dim, p.symbols[m.symbol].unit);
            j.close('}');
        }
        j.close(']').close('}');
    }
};

inline void describe(const Program& p, World& w, Text& out) noexcept
{
    Describer{.p = p, .w = w, .j = Json{out}}.run();
}

// Drains notes as a JSON array.
inline void describe_notes(const Program& p, World& w, Text& out) noexcept
{
    constexpr Str marks[] = {"log", "fault on", "fault off", "lost", "dropped", "arrived", "run", "changed", "failed"};
    Json j{out};
    j.open('[');
    for (const auto& note : w.notes) {
        j.open('{').key("t").put(seconds(note.time)).key("id").put(note.id).key("cause").put(note.cause);
        j.key("kind").put(marks[static_cast<u32>(note.mark)]);
        Text who{};
        u32 line = 0U;
        if (note.unit != none) {
            w.put_task(who, note.unit, note.item);
            line = p.tasks[note.unit].node == 0U ? 0U : w.line_of(p.node(p.tasks[note.unit].node).at);
        }
        Text what{};
        switch (note.mark) {
            case Mark::note:
                what.put(p.node(note.ref).text);
                line = w.line_of(p.node(note.ref).at);
                if (p.node(note.ref).a != 0U) {
                    what.put(' ').put(note.value);
                }
                break;
            case Mark::raise:
            case Mark::clear:
                what.put(p.node(note.ref).name);
                break;
            case Mark::lost:
            case Mark::dropped:
            case Mark::arrived:
                for (u32 i = 0U; i < p.symbols.len; ++i) {
                    if (p.symbols[i].kind == Kind::link && p.symbols[i].plan == note.ref) {
                        p.put_symbol(what, i, none);
                    }
                }
                break;
            case Mark::poke:
                for (u32 i = 0U; i < p.symbols.len; ++i) {
                    const Symbol& sym = p.symbols[i];
                    const Block& block = p.blocks[sym.block];
                    if (w.stored(i) && note.ref >= block.base && note.ref < block.base + block.count * block.stride && (note.ref - block.base) % block.stride == sym.off) {
                        p.put_symbol(what, i, (note.ref - block.base) / block.stride);
                    }
                }
                what.put(Str{" = "}).put(note.value);
                break;
            case Mark::failed:
                what.put(w.why.view());
                break;
            case Mark::fire:
                break;
        }
        j.key("who").put(who.view()).key("what").put(what.view()).key("line").put(line).close('}');
    }
    j.close(']');
    w.notes.clear();
}

// Results so far: measures, expectations, counters and the state digest.
inline void describe_report(const Program& p, World& w, Text& out) noexcept
{
    Json j{out};
    Describer d{.p = p, .w = w, .j = Json{out}};
    j.open('{').key("engine").put(engine_version).key("title").put(p.syntax.title).key("seed").put(static_cast<double>(w.core.seed));
    j.key("time").put(seconds(w.core.now)).key("events").put(static_cast<double>(w.core.events));
    Text hash{};
    put_hash(hash, w.hash());
    j.key("digest").put(hash.view());
    j.key("status").put(w.core.failed != 0U ? Str{"failed"} : w.core.stopped != 0U ? Str{"stopped"}
                                                                                   : Str{"ok"});
    j.key("why").put(w.why.view()).key("measures").open('[');
    d.j.comma = false;
    for (const auto& m : p.measures) {
        d.j.open('{');
        d.name(m.symbol, none);
        const Unit u = d.unit(p.symbols[m.symbol].dim, p.symbols[m.symbol].unit);
        // `value` is SI; `shown` is the same number in `unit`.
        const double value = w.v[w.slot_of(m.symbol, 0U)];
        d.j.key("value").put(value);
        d.j.key("shown").put((value - u.shift) / u.scale).close('}');
    }
    j.close(']').key("expects").open('[');
    for (u32 i = 0U; i < p.expects.len; ++i) {
        const Node& node = p.node(p.expect_nodes[i]);
        j.open('{').key("text").put(node.text).key("line").put(w.line_of(node.at)).key("held").flag(w.expect(i)).close('}');
    }
    j.close(']').key("links").open('[');
    for (u32 i = 0U; i < p.symbols.len; ++i) {
        const Symbol& sym = p.symbols[i];
        if (sym.kind != Kind::link) {
            continue;
        }
        double total[stat_count]{};
        for (u32 item = 0U; item < p.blocks[sym.block].count; ++item) {
            for (u32 k = 0U; k < stat_count; ++k) {
                total[k] += w.v[w.slot_of(i, item) + k];
            }
        }
        Text name{};
        p.put_symbol(name, i, none);
        j.open('{').key("name").put(name.view()).key("sent").put(total[0]).key("arrived").put(total[1]);
        j.key("lost").put(total[2]).key("dropped").put(total[3]).key("airtime").put(total[4]).close('}');
    }
    j.close(']').key("notes_lost").put(static_cast<double>(w.notes_lost)).close('}');
}

}  // namespace arc::engine
