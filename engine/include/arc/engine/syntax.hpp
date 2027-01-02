#pragma once

// Scenario text to syntax tree. See docs/engine/language.md for the grammar.

#include "arc/engine/unit.hpp"

namespace arc::engine {

struct Limits {
    u32 source{1U << 20U};  // bytes of scenario text
    u32 nodes{1U << 20U};   // syntax nodes
    u32 depth{192U};        // nesting of expressions, blocks and lets
    u32 slots{1U << 27U};   // stored values
    u32 edges{1U << 27U};   // dependency edges
    u32 code{1U << 22U};    // instructions
    u32 queue{1U << 25U};   // pending events
    u32 deltas{1000U};      // causal steps inside one instant
    u32 rows{1U << 16U};    // undrained trace rows
    u32 notes{1U << 14U};   // undrained event notes
    u64 events{~u64{0U}};   // handler runs in a world's lifetime
    u64 work{~u64{0U}};     // instructions in a world's lifetime
    bool plain{};           // no shortcuts while compiling; for tests
};

struct Fault {
    bool set{};
    u32 at{};  // byte offset in the source
    Text text{};
};

enum class Kind : u8 {
    nil,
    // expressions
    num,
    ref,
    call,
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
    pick,
    // statements
    set,
    test,
    send,
    note,
    need,
    stop,
    // declarations
    param,
    input,
    let,
    state,
    var,
    fault,
    link,
    use,
    every,
    at,
    when,
    on,
    measure,
    expect,
    part,
    arg,
};

// Children are indices; `next` chains lists. Node 0 is the null node.
struct Node {
    Kind kind{};
    u8 flag{};
    u32 at{};
    u32 end{};
    u32 a{};
    u32 b{};
    u32 c{};
    u32 d{};
    u32 next{};
    double num{};
    Dim dim{};
    Str name{};
    Str text{};  // unit annotation or string literal
    Str help{};
};

enum class Tok : u8 { end,
                      line,
                      num,
                      name,
                      text,
                      mark };

struct Syntax {
    Str src{};
    Limits limits{};
    Fault fault{};
    Vec<Node> nodes{};

    // Header fields.
    Str title{"untitled"};
    Str about{};
    u64 seed{1U};
    double span{3600.0};
    double sample{};
    u32 solver{0U};  // 0 auto, 1 rk45, 2 rk4
    double tol{1e-6};
    double step{60.0};
    u32 decls{};
    u32 parts{};
    Vec<u32> trace{};

    // Lexer state.
    u32 at{};
    u32 open{};
    Tok tok{};
    u32 from{};
    u32 to{};
    u32 last{};  // end of the previous token
    Str word{};
    double num{};
    double raw{};  // the number as written, before its unit
    Unit unit{};
    u32 seen{};  // header lines met so far
    Str unit_text{};
    u32 depth{};

    Syntax() noexcept
    {
        nodes.push(Node{});
    }

    void fail(const u32 where, const Str text, const Str more = {}, const Str tail = {}) noexcept
    {
        if (fault.set) {
            return;
        }
        fault.set = true;
        fault.at = where;
        fault.text.put(text).put(more).put(tail);
        tok = Tok::end;
    }

    [[nodiscard]] char peek(const u32 ahead = 0U) const noexcept
    {
        return at + ahead < src.len ? src.ptr[at + ahead] : '\0';
    }

    void advance() noexcept
    {
        last = to;
        if (fault.set) {
            tok = Tok::end;
            return;
        }
        for (;;) {
            const char c = peek();
            if (c == ' ' || c == '\t' || c == '\r' || (c == '\n' && open != 0U)) {
                ++at;
            } else if (c == '#') {
                while (at < src.len && peek() != '\n') {
                    ++at;
                }
            } else {
                break;
            }
        }
        from = at;
        if (at >= src.len) {
            tok = Tok::end;
            to = at;
            return;
        }
        const char c = peek();
        if (c == '\n' || c == ';') {
            tok = Tok::line;
            ++at;
        } else if (digit(c) || (c == '.' && digit(peek(1U)))) {
            tok = Tok::num;
            if (!parse_number(src, at, num)) {
                to = at;
                fail(from, "this number is out of range");
                return;
            }
            read_unit();
        } else if (letter(c)) {
            tok = Tok::name;
            while (letter(peek()) || digit(peek())) {
                ++at;
            }
        } else if (c == '"') {
            tok = Tok::text;
            ++at;
            while (at < src.len && peek() != '"' && peek() != '\n') {
                ++at;
            }
            if (peek() != '"') {
                fail(from, "this text has no closing quote");
                return;
            }
            word = Str{src.ptr + from + 1U, at - from - 1U};
            to = ++at;
            return;
        } else {
            tok = Tok::mark;
            ++at;
            const char d = peek();
            if (((c == '<' || c == '>' || c == '=' || c == '!' || c == '+' || c == '-' || c == '*' || c == '/') && d == '=') || (c == '.' && d == '.')) {
                ++at;
            }
            if (c == '(' || c == '[') {
                ++open;
            }
            if ((c == ')' || c == ']') && open != 0U) {
                --open;
            }
        }
        to = at;
        word = Str{src.ptr + from, to - from};
    }

    // A name or % directly after a number (one blank allowed) is its unit.
    void read_unit() noexcept
    {
        raw = num;
        unit = Unit{};
        unit_text = Str{};
        u32 begin = at;
        while (begin < src.len && src.ptr[begin] == ' ') {
            ++begin;
        }
        if (begin >= src.len || !(letter(src.ptr[begin]) || src.ptr[begin] == '%')) {
            return;
        }
        u32 stop = begin;
        while (stop < src.len && letter(src.ptr[stop])) {
            ++stop;
        }
        const Str first{src.ptr + begin, stop - begin};
        constexpr Str words[] = {"and", "or", "rate", "phase", "for", "in", "tol", "step", "at"};
        for (const Str word_ : words) {
            if (first == word_) {
                return;
            }
        }
        UnitReader reader{.text = src, .at = begin};
        if (!reader.product(unit)) {
            fail(begin, "unknown unit `", Str{src.ptr + begin, most(reader.at, stop) - begin}, "`; put blanks around * and / to multiply or divide by a name");
            return;
        }
        unit_text = Str{src.ptr + begin, reader.at - begin};
        at = reader.at;
        num = num * unit.scale + unit.shift;
    }

    [[nodiscard]] bool is(const Str mark) const noexcept
    {
        return (tok == Tok::mark || tok == Tok::name) && word == mark;
    }

    bool take_if(const Str mark) noexcept
    {
        if (!is(mark)) {
            return false;
        }
        advance();
        return true;
    }

    void want(const Str mark) noexcept
    {
        if (!take_if(mark)) {
            fail(from, "expected `", mark, "` here");
        }
    }

    Str want_name(const Str what) noexcept
    {
        if (tok != Tok::name) {
            fail(from, "expected ", what);
            return {};
        }
        const Str name = word;
        advance();
        return name;
    }

    void blank() noexcept
    {
        while (tok == Tok::line) {
            advance();
        }
    }

    u32 make(const Kind kind, const u32 where, const u32 a = 0U, const u32 b = 0U, const u32 c = 0U) noexcept
    {
        if (nodes.len >= limits.nodes) {
            fail(where, "the scenario is too large");
            return 0U;
        }
        Node node{};
        node.kind = kind;
        node.at = where;
        node.end = last;
        node.a = a;
        node.b = b;
        node.c = c;
        return nodes.push(node);
    }

    struct Nest {
        Syntax& host;
        explicit Nest(Syntax& syntax) noexcept
            : host(syntax)
        {
            if (++host.depth > host.limits.depth) {
                host.fail(host.from, "this is nested too deeply");
            }
        }
        ~Nest()
        {
            --host.depth;
        }
        Nest(const Nest&) = delete;
        Nest& operator=(const Nest&) = delete;
    };

    // ref := name ['[' expr ']'] {'.' name ['[' expr ']']}
    u32 path() noexcept
    {
        u32 head = 0U;
        u32 tail = 0U;
        do {
            const u32 where = from;
            const Str name = want_name("a name");
            u32 index = 0U;
            if (is("[")) {
                advance();
                index = expr();
                want("]");
            }
            const u32 node = make(Kind::ref, where, index);
            nodes[node].name = name;
            if (head == 0U) {
                head = node;
            } else {
                nodes[tail].b = node;
            }
            tail = node;
        } while (!fault.set && take_if("."));
        nodes[head].end = last;
        return head;
    }

    u32 primary() noexcept
    {
        const u32 where = from;
        if (fault.set) {
            return 0U;
        }
        if (tok == Tok::num) {
            const double value = num;
            const Unit u = unit;
            const Str text = unit_text;
            advance();
            const u32 node = make(Kind::num, where);
            nodes[node].num = value;
            nodes[node].dim = u.dim;
            nodes[node].text = text;
            nodes[node].flag = u.shift != 0.0 ? 1U : 0U;
            return node;
        }
        if (take_if("(")) {
            const u32 node = expr();
            want(")");
            return node;
        }
        if (take_if("-")) {
            // `-5 degC` is five below zero, not the negative of 278.15 K.
            if (tok == Tok::num && unit.shift != 0.0) {
                num = -raw * unit.scale + unit.shift;
                return primary();
            }
            return make(Kind::neg, where, power());
        }
        if (take_if("not") || take_if("!")) {
            return make(Kind::inv, where, power());
        }
        if (tok == Tok::name) {
            if (peek() == '(') {
                const Str name = word;
                advance();
                want("(");
                u32 first = 0U;
                u32 prior = 0U;
                u32 count = 0U;
                while (!fault.set && !is(")")) {
                    const u32 value = expr();
                    const u32 node = make(Kind::arg, nodes[value].at, value);
                    if (first == 0U) {
                        first = node;
                    } else {
                        nodes[prior].next = node;
                    }
                    prior = node;
                    ++count;
                    if (!take_if(",")) {
                        break;
                    }
                }
                want(")");
                const u32 node = make(Kind::call, where, first, count);
                nodes[node].name = name;
                return node;
            }
            return path();
        }
        fail(from, "expected a value here");
        return 0U;
    }

    u32 power() noexcept
    {
        const Nest nest{*this};
        const u32 where = from;
        const u32 left = primary();
        if (take_if("^")) {
            return make(Kind::pow, where, left, power());
        }
        return left;
    }

    [[nodiscard]] static u32 level(const Str mark, Kind& kind) noexcept
    {
        struct Entry {
            Str mark;
            u32 level;
            Kind kind;
        };
        constexpr Entry table[] = {
            {"or", 1U, Kind::any},
            {"and", 2U, Kind::both},
            {"<", 3U, Kind::lt},
            {"<=", 3U, Kind::le},
            {">", 3U, Kind::gt},
            {">=", 3U, Kind::ge},
            {"==", 3U, Kind::eq},
            {"!=", 3U, Kind::ne},
            {"+", 4U, Kind::add},
            {"-", 4U, Kind::sub},
            {"*", 5U, Kind::mul},
            {"/", 5U, Kind::div},
        };
        for (const auto& entry : table) {
            if (entry.mark == mark) {
                kind = entry.kind;
                return entry.level;
            }
        }
        return 0U;
    }

    u32 binary(const u32 floor) noexcept
    {
        const u32 where = from;
        u32 left = power();
        while (!fault.set && (tok == Tok::mark || tok == Tok::name)) {
            Kind kind{};
            const u32 rung = level(word, kind);
            if (rung == 0U || rung < floor) {
                break;
            }
            advance();
            blank();
            const u32 right = binary(rung + 1U);
            left = make(kind, where, left, right);
        }
        return left;
    }

    u32 expr() noexcept
    {
        const Nest nest{*this};
        const u32 where = from;
        const u32 test = binary(1U);
        if (!take_if("?")) {
            return test;
        }
        blank();
        const u32 yes = expr();
        blank();
        want(":");
        blank();
        const u32 no = expr();
        return make(Kind::pick, where, test, yes, no);
    }

    void append(u32& first, u32& prior, const u32 node) noexcept
    {
        if (node == 0U) {
            return;
        }
        if (first == 0U) {
            first = node;
        } else {
            nodes[prior].next = node;
        }
        prior = node;
    }

    void finish() noexcept
    {
        if (tok != Tok::line && tok != Tok::end && !is("}")) {
            fail(from, "expected the end of the line, found `", word, "`");
        }
    }

    u32 block() noexcept
    {
        const Nest nest{*this};
        u32 first = 0U;
        u32 prior = 0U;
        want("{");
        blank();
        while (!fault.set && !is("}")) {
            if (tok == Tok::end) {
                fail(from, "this block has no closing brace");
                break;
            }
            append(first, prior, statement());
            finish();
            blank();
        }
        want("}");
        return first;
    }

    struct Pair {
        Str mark;
        Kind kind;
    };

    // Looks past line ends for a word; stays put when it is not there.
    bool follows(const Str mark) noexcept
    {
        const u32 keep[5] = {at, from, to, last, static_cast<u32>(tok)};
        const Str held = word;
        blank();
        if (is(mark)) {
            return true;
        }
        at = keep[0];
        from = keep[1];
        to = keep[2];
        last = keep[3];
        tok = static_cast<Tok>(keep[4]);
        word = held;
        return false;
    }

    u32 statement() noexcept
    {
        const Nest nest{*this};
        const u32 where = from;
        if (take_if("if")) {
            const u32 test = expr();
            const u32 yes = block();
            u32 no = 0U;
            if (follows("else")) {
                advance();
                no = is("if") ? statement() : block();
            }
            return make(Kind::test, where, test, yes, no);
        }
        if (take_if("send")) {
            const u32 link = path();
            const u32 size = tok == Tok::num || is("(") ? primary() : 0U;
            want("{");
            blank();
            u32 first = 0U;
            u32 prior = 0U;
            u32 count = 0U;
            while (!fault.set && !is("}")) {
                const u32 spot = from;
                const u32 target = path();
                want("=");
                append(first, prior, make(Kind::set, spot, target, expr()));
                ++count;
                if (!take_if(",")) {
                    finish();
                }
                blank();
            }
            want("}");
            if (count == 0U || count > 4U) {
                fail(where, "a message carries between one and four assignments");
            }
            return make(Kind::send, where, link, size, first);
        }
        if (take_if("log")) {
            const Str text = want_text();
            const u32 value = take_if(",") ? expr() : 0U;
            const u32 node = make(Kind::note, where, value);
            nodes[node].text = text;
            return node;
        }
        if (take_if("require")) {
            const u32 test = expr();
            const u32 node = make(Kind::need, where, test);
            nodes[node].text = tok == Tok::text ? want_text() : Str{src.ptr + nodes[test].at, last - nodes[test].at};
            return node;
        }
        if (take_if("stop")) {
            return make(Kind::stop, where);
        }
        const u32 target = path();
        constexpr Pair forms[] = {{"=", Kind::nil}, {"+=", Kind::add}, {"-=", Kind::sub}, {"*=", Kind::mul}, {"/=", Kind::div}};
        for (const auto& [mark, kind] : forms) {
            if (take_if(mark)) {
                u32 value = expr();
                if (kind != Kind::nil) {
                    value = make(kind, where, target, value);
                }
                return make(Kind::set, where, target, value);
            }
        }
        fail(from, "expected an assignment here");
        return 0U;
    }

    Str want_text() noexcept
    {
        if (tok != Tok::text) {
            fail(from, "expected quoted text here");
            return {};
        }
        const Str text = word;
        advance();
        return text;
    }

    // `[degC]` after a declared name. Read raw: unit text is not an expression.
    void annotate(const u32 node) noexcept
    {
        if (!is("[")) {
            return;
        }
        const u32 begin = at;
        while (at < src.len && peek() != ']' && peek() != '\n') {
            ++at;
        }
        const Str text{src.ptr + begin, at - begin};
        Unit u{};
        if (peek() != ']' || !parse_unit(text, u)) {
            fail(begin, "unknown unit `", text, "`");
            return;
        }
        ++at;
        to = at;
        --open;
        nodes[node].text = text;
        nodes[node].dim = u.dim;
        nodes[node].flag |= 2U;
        advance();
    }

    u32 declare(const Kind kind) noexcept
    {
        const u32 where = from;
        advance();
        const u32 node = make(kind, where);
        nodes[node].name = want_name("a name");
        if (kind != Kind::use) {
            annotate(node);
        }
        return node;
    }

    u32 declaration(const bool inner) noexcept
    {
        const Nest nest{*this};
        u32 node = 0U;
        if (is("param")) {
            node = declare(Kind::param);
            want("=");
            const u32 value = expr();
            nodes[node].a = value;
            if (take_if("in")) {
                const u32 low = expr();
                want("..");
                const u32 high = expr();
                nodes[node].b = low;
                nodes[node].c = high;
            }
            help(node);
        } else if (inner && is("in")) {
            node = declare(Kind::input);
            if (take_if("=")) {
                const u32 value = expr();
                nodes[node].a = value;
            }
            help(node);
        } else if (is("let")) {
            node = declare(Kind::let);
            want("=");
            const u32 value = expr();
            nodes[node].a = value;
        } else if (is("state")) {
            node = declare(Kind::state);
            want("=");
            const u32 value = expr();
            nodes[node].a = value;
            want("rate");
            const u32 rate = expr();
            nodes[node].b = rate;
        } else if (is("var")) {
            node = declare(Kind::var);
            want("=");
            const u32 value = expr();
            nodes[node].a = value;
        } else if (is("fault")) {
            node = declare(Kind::fault);
            if (take_if("at")) {
                const u32 start = expr();
                nodes[node].a = start;
                if (take_if("for")) {
                    const u32 span_ = expr();
                    nodes[node].b = span_;
                }
            }
            help(node);
        } else if (is("link")) {
            node = declare(Kind::link);
            want("{");
            blank();
            u32 first = 0U;
            u32 prior = 0U;
            while (!fault.set && !is("}")) {
                const u32 where = from;
                const Str name = want_name("a link setting");
                const u32 value = expr();
                const u32 field = make(Kind::arg, where, value);
                nodes[field].name = name;
                append(first, prior, field);
                finish();
                blank();
            }
            want("}");
            nodes[node].a = first;
        } else if (is("use")) {
            node = declare(Kind::use);
            if (take_if("[")) {
                const u32 count = expr();
                nodes[node].b = count;
                want("]");
            }
            want("=");
            const u32 where = from;
            const Str part = want_name("a part name");
            nodes[node].text = part;
            nodes[node].d = where;
            u32 first = 0U;
            u32 prior = 0U;
            want("(");
            while (!fault.set && !is(")")) {
                const u32 spot = from;
                const Str name = want_name("an input name");
                want("=");
                const u32 value = expr();
                const u32 arg = make(Kind::arg, spot, value);
                nodes[arg].name = name;
                append(first, prior, arg);
                if (!take_if(",")) {
                    break;
                }
            }
            want(")");
            nodes[node].a = first;
        } else if (is("every")) {
            const u32 where = from;
            advance();
            node = make(Kind::every, where);
            const u32 period = expr();
            const u32 phase = take_if("phase") ? expr() : 0U;
            const u32 body = block();
            nodes[node].a = period;
            nodes[node].b = phase;
            nodes[node].c = body;
        } else if (is("at") || is("when")) {
            const u32 where = from;
            const Kind kind = is("at") ? Kind::at : Kind::when;
            advance();
            node = make(kind, where);
            const u32 test = expr();
            const u32 body = block();
            nodes[node].a = test;
            nodes[node].c = body;
        } else if (is("on")) {
            const u32 where = from;
            advance();
            node = make(Kind::on, where);
            const u32 target = path();
            const u32 body = block();
            nodes[node].a = target;
            nodes[node].c = body;
        } else if (!inner && is("measure")) {
            node = declare(Kind::measure);
            want("=");
            const Str kind = want_name("max, min, mean or final");
            u32 code = 0U;
            constexpr Str kinds[] = {"max", "min", "mean", "final"};
            for (const Str name : kinds) {
                ++code;
                if (name == kind) {
                    nodes[node].b = code;
                }
            }
            if (nodes[node].b == 0U) {
                fail(last, "a measure is max(...), min(...), mean(...) or final(...)");
            }
            want("(");
            const u32 value = expr();
            nodes[node].a = value;
            want(")");
        } else if (!inner && is("expect")) {
            const u32 where = from;
            advance();
            node = make(Kind::expect, where);
            const u32 begin = from;
            const u32 test = expr();
            nodes[node].a = test;
            nodes[node].text = tok == Tok::text ? want_text() : Str{src.ptr + begin, last - begin};
        } else {
            fail(from, "expected a declaration, found `", word, "`");
            return 0U;
        }
        nodes[node].end = last;
        finish();
        return node;
    }

    void help(const u32 node) noexcept
    {
        if (tok == Tok::text) {
            nodes[node].help = word;
            advance();
        }
    }

    double want_num(const Dim& dim, const Str what) noexcept
    {
        const double value = num;
        if (tok != Tok::num || !(unit.dim == dim)) {
            fail(from, "expected ", what);
            return 1.0;
        }
        advance();
        return value;
    }

    bool header() noexcept
    {
        constexpr Dim second{{0, 0, 2, 0, 0, 0, 0}};
        constexpr Str once[] = {"scenario", "about", "seed", "run", "record", "solver"};
        for (u32 i = 0U; i < 6U; ++i) {
            if (is(once[i])) {
                if ((seen & (1U << i)) != 0U) {
                    fail(from, "there is already a `", word, "` line");
                    return true;
                }
                seen |= 1U << i;
            }
        }
        if (take_if("scenario")) {
            title = want_text();
        } else if (take_if("about")) {
            about = want_text();
        } else if (take_if("seed")) {
            const double value = want_num(Dim{}, "a whole number");
            if (!(value >= 0.0 && value <= 9007199254740992.0) || value != math::floor(value)) {
                fail(last, "the seed must be a whole number between 0 and 2^53");
                return true;
            }
            seed = static_cast<u64>(value);
        } else if (take_if("run")) {
            span = want_num(second, "a duration such as `24 h`");
        } else if (take_if("record")) {
            want("every");
            sample = want_num(second, "a duration such as `60 s`");
            if (!(sample >= 1e-9)) {
                fail(last, "the record interval must be at least 1 ns");
            }
        } else if (take_if("trace")) {
            do {
                trace.push(path());
            } while (!fault.set && take_if(","));
        } else if (take_if("solver")) {
            const Str name = want_name("auto, rk45 or rk4");
            solver = name == Str{"auto"} ? 0U : name == Str{"rk45"} ? 1U
                : name == Str{"rk4"}                                ? 2U
                                                                    : 9U;
            if (solver == 9U) {
                fail(last, "the solver is auto, rk45 or rk4");
            }
            if (take_if("tol")) {
                tol = want_num(Dim{}, "a relative tolerance such as `1e-6`");
                if (!(tol >= 1e-13 && tol <= 0.1)) {
                    fail(last, "the tolerance must lie between 1e-13 and 0.1");
                }
            }
            if (take_if("step")) {
                step = want_num(second, "a duration such as `10 s`");
                if (!(step >= 1e-9 && step <= 9e9)) {
                    fail(last, "the step must lie between 1 ns and 9e9 s");
                }
            }
        } else {
            return false;
        }
        finish();
        return true;
    }

    void parse(const Str source) noexcept
    {
        src = source;
        if (src.len > limits.source) {
            src.len = 0U;
            fail(0U, "the scenario text is too long");
            return;
        }
        u32 prior = 0U;
        u32 last_part = 0U;
        advance();
        blank();
        while (!fault.set && tok != Tok::end) {
            if (is("part")) {
                const u32 where = from;
                advance();
                const u32 node = make(Kind::part, where);
                nodes[node].name = want_name("a part name");
                want("{");
                blank();
                u32 first = 0U;
                u32 tail = 0U;
                while (!fault.set && !is("}")) {
                    if (tok == Tok::end) {
                        fail(where, "this part has no closing brace");
                        break;
                    }
                    append(first, tail, declaration(true));
                    blank();
                }
                want("}");
                nodes[node].a = first;
                nodes[node].end = last;
                append(parts, last_part, node);
                finish();
            } else if (!header()) {
                append(decls, prior, declaration(false));
            }
            blank();
        }
        if (sample == 0.0) {
            sample = most(span / 500.0, 1e-9);
        }
        if (!fault.set && !(span >= 1e-9 && span <= 9e9)) {
            fail(0U, "the run length must lie between 1 ns and 9e9 s");
        }
    }
};

}  // namespace arc::engine
