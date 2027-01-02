// arc-sim: run, sweep, verify and replay scenarios from a terminal or CI.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "arc/engine/describe.hpp"
#include "crew.hpp"

using namespace arc::engine;

namespace {

// A value from the command line. `exact` means raw SI bits from a manifest.
struct Value {
    double value{};
    Dim dim{};
    bool exact{};
};

struct Set : Value {
    std::string name;
};

struct Poke : Set {
    i64 at{};
};

struct Axis {
    std::string name;
    std::vector<Value> values;
};

struct Args {
    std::string command;
    std::string file;
    std::string csv;
    std::string manifest;
    std::vector<Set> sets;
    std::vector<Poke> pokes;
    std::vector<Axis> axes;
    double until{-1.0};
    double max_work{};
    i64 seed{-1};
    u32 seeds{1U};
    u32 jobs{};
    bool json{};
    bool notes{};
    bool quiet{};
};

[[noreturn]] void quit(const std::string& why)
{
    std::cerr << "arc-sim: " << why << '\n';
    std::exit(2);
}

std::string text(const Str s)
{
    return {s.ptr == nullptr ? "" : s.ptr, s.len};
}

std::string text(const Text& t)
{
    return text(t.view());
}

Str view(const std::string& s)
{
    return Str{s.data(), static_cast<u32>(s.size())};
}

std::string hex(const u64 word)
{
    Text t{};
    put_hash(t, word);
    return text(t);
}

std::string number(const double value)
{
    Text t{};
    t.put(value);
    return text(t);
}

std::string slurp(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        quit("cannot open " + path);
    }
    std::ostringstream out;
    out << file.rdbuf();
    return out.str();
}

void spill(const std::string& path, const std::string& body)
{
    std::ofstream file(path, std::ios::binary);
    file << body;
    if (!file.flush()) {
        quit("cannot write " + path);
    }
}

Value quantity(const std::string& raw)
{
    if (raw.size() == 17U && raw[0] == '#') {
        return {real(std::strtoull(raw.c_str() + 1, nullptr, 16)), {}, true};
    }
    Value out{};
    if (!parse_value(view(raw), out.value, out.dim)) {
        quit("cannot read the value `" + raw + "`");
    }
    return out;
}

double duration(const std::string& raw)
{
    const auto [value, dim, exact] = quantity(raw);
    static_cast<void>(exact);
    if (!(dim == dim_time) || !(value >= 0.0 && value <= 9e9)) {
        quit("expected a time such as `6 h`, not `" + raw + "`");
    }
    return value;
}

Set assignment(const std::string& raw)
{
    const auto split = raw.find('=');
    if (split == std::string::npos || split == 0U) {
        quit("expected name=value, not `" + raw + "`");
    }
    return Set{quantity(raw.substr(split + 1U)), raw.substr(0, split)};
}

// name=a,b,c or name=low..high/points
Axis axis(const std::string& raw)
{
    const auto split = raw.find('=');
    if (split == std::string::npos) {
        quit("expected name=low..high/points or name=a,b,c, not `" + raw + "`");
    }
    Axis out{raw.substr(0, split), {}};
    const std::string body = raw.substr(split + 1U);
    if (const auto dots = body.find(".."); dots != std::string::npos) {
        const auto slash = body.rfind('/');
        const long points = slash == std::string::npos ? 0 : std::strtol(body.c_str() + slash + 1U, nullptr, 10);
        if (points < 2 || points > 100000) {
            quit("a range needs 2 to 100000 points, as in target=20 degC..30 degC/5");
        }
        const Value low = quantity(body.substr(0, dots));
        const Value high = quantity(body.substr(dots + 2U, slash - dots - 2U));
        if (!(low.dim == high.dim)) {
            quit("both ends of a range need the same kind of unit: `" + body + "`");
        }
        for (long i = 0; i < points; ++i) {
            const double x = low.value + (high.value - low.value) * static_cast<double>(i) / static_cast<double>(points - 1);
            out.values.push_back({i == points - 1 ? high.value : x, low.dim, low.exact});
        }
    } else {
        std::istringstream parts(body);
        for (std::string part; std::getline(parts, part, ',');) {
            out.values.push_back(quantity(part));
        }
    }
    return out;
}

constexpr const char* help = R"(arc-sim - deterministic engineering simulation, no hardware needed

  arc-sim run SCENARIO       run and report
  arc-sim check SCENARIO     compile only; report errors
  arc-sim sweep SCENARIO     run many variants in parallel; CSV on stdout
  arc-sim verify SCENARIO    prove this run is reproducible, several ways
  arc-sim replay FILE        rerun an exported .arcrun and compare digests
  arc-sim describe SCENARIO  print the compiled structure as JSON

  --set NAME=VALUE           override a parameter, e.g. --set "target=28 degC"
  --poke TIME:NAME=VALUE     change a value mid-run, e.g. --poke "6 h:fan.jammed=1"
  --seed N                   random seed (default: the scenario's)
  --until TIME               stop early or run longer
  --csv FILE                 write the recorded trace
  --manifest FILE            write a self-contained .arcrun
  --json                     print the report as JSON
  --notes                    print the event log
  --vary NAME=LOW..HIGH/N    sweep axis (repeat for a grid); also NAME=a,b,c
  --seeds N                  repeat each variant with N seeds
  --jobs N                   worker threads (default: all cores)
  --max-work N               stop a run after about N instructions

Exit status: 0 all expectations held, 1 one failed or the run failed, 2 usage.
)";

Args parse(const int argc, char** argv)
{
    Args a{};
    std::vector<std::string> raw(argv + 1, argv + argc);
    if (raw.empty() || raw[0] == "--help" || raw[0] == "-h" || raw[0] == "help") {
        std::cout << help;
        std::exit(raw.empty() ? 2 : 0);
    }
    a.command = raw[0];
    const auto count = [](const std::string& s, const long long low, const long long high) {
        char* end = nullptr;
        const long long value = std::strtoll(s.c_str(), &end, 10);
        if (s.empty() || *end != '\0' || value < low || value > high) {
            quit("expected a whole number from " + std::to_string(low) + " to " + std::to_string(high) + ", not `" + s + "`");
        }
        return value;
    };
    for (size_t i = 1U; i < raw.size(); ++i) {
        const std::string& word = raw[i];
        const auto next = [&]() -> const std::string& {
            if (++i >= raw.size()) {
                quit(word + " needs a value");
            }
            return raw[i];
        };
        if (word == "--set") {
            a.sets.push_back(assignment(next()));
        } else if (word == "--poke") {
            const std::string& body = next();
            const auto split = body.find(':');
            if (split == std::string::npos) {
                quit("expected TIME:NAME=VALUE, not `" + body + "`");
            }
            const Set set = assignment(body.substr(split + 1U));
            a.pokes.push_back(Poke{set, nanos(duration(body.substr(0, split)))});
        } else if (word == "--vary") {
            a.axes.push_back(axis(next()));
        } else if (word == "--seed") {
            a.seed = count(next(), 0, 1LL << 53);
        } else if (word == "--seeds") {
            a.seeds = static_cast<u32>(count(next(), 1, 1000000));
        } else if (word == "--jobs") {
            a.jobs = static_cast<u32>(count(next(), 1, 1024));
        } else if (word == "--max-work") {
            a.max_work = static_cast<double>(count(next(), 1, 1LL << 53));
        } else if (word == "--until") {
            a.until = duration(next());
        } else if (word == "--csv") {
            a.csv = next();
        } else if (word == "--manifest") {
            a.manifest = next();
        } else if (word == "--json") {
            a.json = true;
        } else if (word == "--notes") {
            a.notes = true;
        } else if (word.starts_with("-")) {
            quit("unknown option " + word + "; see arc-sim --help");
        } else if (a.file.empty()) {
            a.file = word;
        } else {
            quit("unexpected argument `" + word + "`");
        }
    }
    if (a.file.empty()) {
        quit("which scenario? see arc-sim --help");
    }
    return a;
}

std::string fault(const Program& p, const std::string& file)
{
    const u32 at = std::min(p.syntax.fault.at, p.source.len);
    u32 line = 1U;
    u32 from = 0U;
    for (u32 i = 0U; i < at; ++i) {
        if (p.source[i] == '\n') {
            ++line;
            from = i + 1U;
        }
    }
    u32 to = from;
    while (to < p.source.len && p.source[to] != '\n') {
        ++to;
    }
    std::ostringstream out;
    out << file << ':' << line << ':' << at - from + 1U << ": error: " << text(p.syntax.fault.text) << '\n'
        << "  " << text(Str{p.source.ptr + from, to - from}) << '\n'
        << "  " << std::string(at - from, ' ') << "^\n";
    return out.str();
}

std::unique_ptr<Program> build(const std::string& source, const std::vector<Set>& sets, std::string& why, const std::string& file)
{
    auto p = std::make_unique<Program>();
    for (const auto& set : sets) {
        if (set.exact) {
            override_with(*p, view(set.name), set.value);
        } else {
            override_with(*p, view(set.name), set.value, set.dim);
        }
    }
    if (!compile(*p, view(source))) {
        why = fault(*p, file);
        return nullptr;
    }
    return p;
}

bool book(World& w, const std::vector<Poke>& pokes, std::string& why)
{
    for (const auto& poke : pokes) {
        u32 symbol = 0U;
        u32 element = 0U;
        if (w.resolve(view(poke.name), symbol, element) && !poke.exact && !(poke.dim == w.p.symbols[symbol].dim)) {
            why = "arc-sim: the value for `" + poke.name + "` has the wrong unit\n";
            return false;
        }
        if (!w.resolve(view(poke.name), symbol, element) || !w.poke(symbol, element, poke.value, poke.at)) {
            why = "arc-sim: `" + poke.name + "` cannot be changed during a run, or the value is out of range\n";
            return false;
        }
    }
    return true;
}

Status drive(World& w, const double until, std::ostream* csv)
{
    const u32 width = w.p.columns.len + 1U;
    Status status{};
    do {
        status = w.run(nanos(until));
        if (csv != nullptr) {
            char cell[40];
            for (u32 r = 0U; r < w.rows.len; r += width) {
                std::snprintf(cell, sizeof(cell), "%.17g", w.rows[r]);
                *csv << cell;
                for (u32 c = 1U; c < width; ++c) {
                    const Column& column = w.p.columns[c - 1U];
                    std::snprintf(cell, sizeof(cell), ",%.17g", (w.rows[r + c] - column.shift) / column.scale);
                    *csv << cell;
                }
                *csv << '\n';
            }
        }
        w.rows.clear();
    } while (status == Status::drain);
    return status;
}

std::string shown(const Program& p, const u32 symbol, const double value)
{
    const Symbol& sym = p.symbols[symbol];
    Unit unit{};
    std::string name;
    if (sym.unit.len != 0U && parse_unit(sym.unit, unit) && unit.dim == sym.dim) {
        name = text(sym.unit);
    } else {
        unit = Unit{};
        Text t{};
        put_dim(t, sym.dim);
        name = text(t);
    }
    return number((value - unit.shift) / unit.scale) + (name.empty() ? "" : " " + name);
}

void print_notes(const Program& p, World& w)
{
    for (const auto& note : w.notes) {
        Text who{};
        if (note.unit != none) {
            w.put_task(who, note.unit, note.item);
        }
        constexpr const char* marks[] = {"log", "fault on", "fault off", "lost", "dropped", "arrived", "run", "changed", "failed"};
        std::printf("%14.6f  %-9s %-24s ", seconds(note.time), marks[static_cast<u32>(note.mark)], text(who).c_str());
        if (note.mark == Mark::note) {
            std::printf("%s", text(p.node(note.ref).text).c_str());
            if (p.node(note.ref).a != 0U) {
                std::printf(" %s", number(note.value).c_str());
            }
        } else if (note.mark == Mark::raise || note.mark == Mark::clear) {
            std::printf("%s", text(p.node(note.ref).name).c_str());
        }
        std::printf("\n");
    }
    if (w.notes_lost != 0U) {
        std::printf("(%" PRIu64 " later notes were not kept)\n", w.notes_lost);
    }
}

std::string manifest(const std::string& source, const Args& a, const u64 seed, const double until, const u64 digest)
{
    std::ostringstream out;
    out << "arcrun 1\nengine " << text(engine_version) << "\nseed " << seed << "\nuntil " << hex(bits(until)) << '\n';
    for (const auto& set : a.sets) {
        out << "set " << set.name << '=' << '#' << hex(bits(set.value)) << '\n';
    }
    for (const auto& poke : a.pokes) {
        out << "poke " << poke.at << ' ' << poke.name << '=' << '#' << hex(bits(poke.value)) << '\n';
    }
    out << "digest " << hex(digest) << "\n---\n"
        << source;
    return out.str();
}

int run(const Args& a, const std::string& source, const std::string* want = nullptr)
{
    std::string why;
    const auto begin = std::chrono::steady_clock::now();
    const auto p = build(source, a.sets, why, a.file);
    if (!p) {
        std::cerr << why;
        return 1;
    }
    const u64 seed = a.seed < 0 ? p->syntax.seed : static_cast<u64>(a.seed);
    Limits limits{};
    limits.notes = 1U << 20U;
    if (a.max_work > 0.0) {
        limits.work = static_cast<u64>(a.max_work);
    }
    const u32 width = a.jobs != 0U ? a.jobs : std::max(1U, std::thread::hardware_concurrency());
    // Large worlds start on all threads; small ones may turn out not to need any.
    const bool large = p->slots >= 1U << 17U;
    std::unique_ptr<Pool> pool = large ? std::make_unique<Pool>(width) : nullptr;
    World w{*p, seed, limits, {}, large ? pool->crew() : Crew{}};
    w.recording = !a.csv.empty();
    if (w.side_count != 0U && !large) {
        pool = std::make_unique<Pool>(width);
        w.crew = pool->crew();
    }
    w.noting = a.notes;
    if (!book(w, a.pokes, why)) {
        std::cerr << why;
        return 2;
    }
    const double until = a.until < 0.0 ? p->syntax.span : a.until;
    std::ofstream csv;
    if (!a.csv.empty()) {
        csv.open(a.csv, std::ios::binary);
        if (!csv) {
            quit("cannot write " + a.csv);
        }
        csv << "time [s]";
        for (const auto& c : p->columns) {
            csv << ',' << text(Str{p->names.buf.ptr + c.name, c.size});
            if (c.unit_size != 0U) {
                csv << " [" << text(Str{p->names.buf.ptr + c.unit, c.unit_size}) << ']';
            }
        }
        csv << '\n';
    }
    const auto built = std::chrono::steady_clock::now();
    const Status status = drive(w, until, a.csv.empty() ? nullptr : &csv);
    const std::chrono::duration<double> took = std::chrono::steady_clock::now() - built;
    const std::chrono::duration<double> setup = built - begin;
    if (a.notes && !a.json) {
        print_notes(*p, w);
    }
    bool good = status != Status::failed;
    for (u32 i = 0U; i < p->expects.len; ++i) {
        good = w.expect(i) && good;
    }
    if (!a.manifest.empty()) {
        spill(a.manifest, manifest(source, a, seed, until, w.hash()));
    }
    if (a.json) {
        Text t{};
        describe_report(*p, w, t);
        std::cout << text(t) << '\n';
    } else {
        std::printf("%s\n", text(p->syntax.title).c_str());
        if (status == Status::failed) {
            std::printf("  FAILED: %s\n", text(w.why).c_str());
        }
        for (const auto& m : p->measures) {
            Text name{};
            p->put_symbol(name, m.symbol, none);
            std::printf("  %-20s %s\n", text(name).c_str(), shown(*p, m.symbol, w.v[w.slot_of(m.symbol, 0U)]).c_str());
        }
        for (u32 i = 0U; i < p->expects.len; ++i) {
            std::printf("  [%s] %s\n", w.expect(i) ? "held" : "MISS", text(p->node(p->expect_nodes[i]).text).c_str());
        }
        std::printf("  seed %" PRIu64 "  digest %s\n", seed, hex(w.hash()).c_str());
        std::printf("  simulated %s s in %.1f ms (setup %.1f ms), %" PRIu64 " handler runs\n", number(seconds(w.core.now)).c_str(), took.count() * 1e3, setup.count() * 1e3, w.core.events);
    }
    if (want != nullptr) {
        const bool same = hex(w.hash()) == *want;
        std::printf("  replay digest %s\n", same ? "matches" : ("DIFFERS, expected " + *want).c_str());
        return same ? 0 : 1;
    }
    return good ? 0 : 1;
}

int replay(Args a)
{
    const std::string body = slurp(a.file);
    const auto split = body.find("\n---\n");
    std::istringstream lines(body.substr(0, split));
    std::string line;
    if (split == std::string::npos || !std::getline(lines, line) || line != "arcrun 1") {
        quit(a.file + " is not an .arcrun file");
    }
    std::string digest;
    while (std::getline(lines, line)) {
        const auto gap = line.find(' ');
        const std::string key = line.substr(0, gap);
        const std::string rest = gap == std::string::npos ? "" : line.substr(gap + 1U);
        if (key == "seed") {
            a.seed = std::strtoll(rest.c_str(), nullptr, 10);
        } else if (key == "until") {
            a.until = real(std::strtoull(rest.c_str(), nullptr, 16));
        } else if (key == "set") {
            a.sets.push_back(assignment(rest));
        } else if (key == "poke") {
            const auto blank = rest.find(' ');
            if (blank == std::string::npos) {
                quit("bad poke line in " + a.file);
            }
            const Set set = assignment(rest.substr(blank + 1U));
            a.pokes.push_back(Poke{set, std::strtoll(rest.c_str(), nullptr, 10)});
        } else if (key == "digest") {
            digest = rest;
        } else if (key == "engine") {
            if (rest != text(engine_version)) {
                std::cerr << "arc-sim: note: made by engine " << rest << ", this is " << text(engine_version) << '\n';
            }
        } else {
            quit("unknown line `" + line + "` in " + a.file);
        }
    }
    if (!(a.until >= 0.0 && a.until <= 9e9)) {
        quit("bad duration in " + a.file);
    }
    return run(a, body.substr(split + 5U), &digest);
}

int verify(const Args& a, const std::string& source)
{
    std::string why;
    const auto p = build(source, a.sets, why, a.file);
    if (!p) {
        std::cerr << why;
        return 1;
    }
    const u64 seed = a.seed < 0 ? p->syntax.seed : static_cast<u64>(a.seed);
    const double until = a.until < 0.0 ? p->syntax.span : a.until;
    bool all = true;
    u64 base = 0U;
    std::vector<double> reference;
    const auto measures = [&](World& w) {
        std::vector<double> out;
        for (const auto& m : p->measures) {
            out.push_back(w.v[w.slot_of(m.symbol, 0U)]);
        }
        return out;
    };
    const auto report = [&](const char* what, const u64 got) {
        const bool same = got == base;
        all = all && same;
        std::printf("  [%s] %-58s %s\n", same ? "same" : "DIFF", what, hex(got).c_str());
    };
    const auto whole = [&](const Oracle& oracle, const bool record) {
        World w{*p, seed, {}, oracle};
        w.recording = record;
        w.noting = false;
        if (!book(w, a.pokes, why)) {
            quit(why);
        }
        if (drive(w, until, nullptr) == Status::failed) {
            std::printf("  run failed: %s\n", text(w.why).c_str());
            all = false;
        }
        return std::pair{w.hash(), measures(w)};
    };
    std::tie(base, reference) = whole({}, false);
    std::printf("%s\n  reference digest %s\n", text(p->syntax.title).c_str(), hex(base).c_str());
    report("run again", whole({}, false).first);
    report("with the trace recorded", whole({}, true).first);
    {
        World w{*p, seed};
        w.noting = false;
        static_cast<void>(book(w, a.pokes, why));
        for (u32 i = 1U; i <= 97U; ++i) {
            static_cast<void>(drive(w, i == 97U ? until : until * random::unit(9U, 9U, i) * i / 97.0, nullptr));
            if (w.core.now > nanos(until)) {
                break;
            }
            for (u32 s = 0U; s < std::min<u32>(p->symbols.len, 50U); ++s) {
                if (w.stored(s)) {
                    static_cast<void>(w.peek(s, 0U));
                }
            }
        }
        report("paused at 97 random instants and inspected", w.hash());
    }
    {
        Vec<u8> image{};
        World first{*p, seed};
        first.noting = false;
        static_cast<void>(book(first, a.pokes, why));
        static_cast<void>(drive(first, until * 0.37, nullptr));
        first.save(image);
        static_cast<void>(drive(first, until * 0.61, nullptr));  // wander off, then return
        bool good = first.restore(image.ptr, image.len);
        static_cast<void>(drive(first, until, nullptr));
        report("snapshot, run on, rewind, run again", good ? first.hash() : 0U);
        World second{*p, seed + 1U};
        good = second.restore(image.ptr, image.len);
        static_cast<void>(drive(second, until, nullptr));
        report("snapshot restored into a fresh world", good ? second.hash() : 0U);
    }
    report("reference queue (linear search)", whole({.scan = true}, false).first);
    report("every element in one lane", whole({.lanes = 1U}, false).first);
    {
        World w{*p, seed, {}, {.lanes = lane_most}};
        Pool pool(4U);
        w.crew = pool.crew();
        w.noting = false;
        static_cast<void>(book(w, a.pokes, why));
        static_cast<void>(drive(w, until, nullptr));
        report(w.side_count == 0U ? "as many lanes as possible (it takes one)" : "as many lanes as possible, on four threads", w.hash());
    }
    report("one queue entry per element instead of cohorts", whole({.split = true}, false).first);
    const auto compare = [&](const char* what, const Oracle& oracle) {
        const auto other = whole(oracle, false).second;
        double worst = 0.0;
        u32 at = 0U;
        for (size_t i = 0U; i < other.size(); ++i) {
            const double scale = std::max(std::fabs(reference[i]), 1e-12);
            if (std::fabs(other[i] - reference[i]) / scale > worst) {
                worst = std::fabs(other[i] - reference[i]) / scale;
                at = static_cast<u32>(i);
            }
        }
        Text name{};
        if (!p->measures.empty()) {
            p->put_symbol(name, p->measures[at].symbol, none);
        }
        std::printf("  [info] %-58s %.2g (%s)\n", what, worst, text(name).c_str());
    };
    if (!p->clusters.empty()) {
        compare("adaptive solver everywhere: largest change in a measure", {.solver = 1U});
        compare("every island advanced at every event: largest change", {.eager = true});
    }
    std::printf("%s\n", all ? "reproducible" : "NOT REPRODUCIBLE");
    return all ? 0 : 1;
}

int sweep(const Args& a, const std::string& source)
{
    size_t points = 1U;
    for (const auto& ax : a.axes) {
        points *= ax.values.size();
        if (points > 10000000U) {
            quit("this sweep has too many points");
        }
    }
    const size_t cases = points * a.seeds;
    struct Result {
        std::vector<double> sets;
        std::vector<double> measures;
        u64 seed{};
        u64 digest{};
        u64 events{};
        bool held{};
        std::string why;
    };
    std::vector<Result> results(cases);
    std::atomic<size_t> next{0U};
    std::atomic<bool> broken{false};
    const auto worker = [&] {
        std::unique_ptr<Program> p;
        size_t built = SIZE_MAX;
        for (size_t at = next++; at < cases && !broken; at = next++) {
            const size_t point = at / a.seeds;
            Result& out = results[at];
            size_t rest = point;
            auto sets = a.sets;
            for (const auto& ax : a.axes) {
                sets.push_back(Set{ax.values[rest % ax.values.size()], ax.name});
                out.sets.push_back(sets.back().value);
                rest /= ax.values.size();
            }
            if (built != point) {
                p = build(source, sets, out.why, a.file);
                built = point;
            }
            if (!p) {
                broken = true;
                return;
            }
            out.seed = (a.seed < 0 ? p->syntax.seed : static_cast<u64>(a.seed)) + at % a.seeds;
            Limits limits{};
            if (a.max_work > 0.0) {
                limits.work = static_cast<u64>(a.max_work);
            }
            World w{*p, out.seed, limits};
            w.recording = false;
            w.noting = false;
            if (!book(w, a.pokes, out.why)) {
                broken = true;
                return;
            }
            out.held = drive(w, a.until < 0.0 ? p->syntax.span : a.until, nullptr) != Status::failed;
            for (const auto& m : p->measures) {
                out.measures.push_back(w.v[w.slot_of(m.symbol, 0U)]);
            }
            for (u32 i = 0U; i < p->expects.len; ++i) {
                out.held = w.expect(i) && out.held;
            }
            out.digest = w.hash();
            out.events = w.core.events;
        }
    };
    const auto begin = std::chrono::steady_clock::now();
    const u32 jobs = std::max(1U, static_cast<u32>(std::min<size_t>(cases, a.jobs != 0U ? a.jobs : std::max(1U, std::thread::hardware_concurrency()))));
    std::vector<std::thread> crew;
    for (u32 i = 1U; i < jobs; ++i) {
        crew.emplace_back(worker);
    }
    worker();
    for (auto& t : crew) {
        t.join();
    }
    const std::chrono::duration<double> took = std::chrono::steady_clock::now() - begin;
    if (broken) {
        for (const auto& r : results) {
            if (!r.why.empty()) {
                std::cerr << r.why;
                break;
            }
        }
        return 1;
    }
    std::string why;
    const auto p = build(source, a.sets, why, a.file);
    if (!p) {
        std::cerr << why;
        return 1;
    }
    struct Shown {
        std::string title;
        Unit unit{};
    };
    const auto head = [&](const std::string& name) {
        Shown out{name, {}};
        for (u32 i = 0U; i < p->symbols.len; ++i) {
            Text t{};
            p->put_symbol(t, i, none);
            const Symbol& sym = p->symbols[i];
            Unit u{};
            if (text(t) == name && sym.unit.len != 0U && parse_unit(sym.unit, u) && u.dim == sym.dim) {
                out.title += " [" + text(sym.unit) + "]";
                out.unit = u;
            }
        }
        return out;
    };
    std::vector<Shown> columns;
    for (const auto& ax : a.axes) {
        columns.push_back(head(ax.name));
    }
    for (const auto& m : p->measures) {
        Text t{};
        p->put_symbol(t, m.symbol, none);
        columns.push_back(head(text(t)));
    }
    std::ostringstream out;
    for (const auto& c : columns) {
        out << c.title << ',';
    }
    out << "seed,held,digest\n";
    u64 events = 0U;
    size_t held = 0U;
    for (const auto& r : results) {
        for (size_t i = 0U; i < columns.size(); ++i) {
            const double raw = i < r.sets.size() ? r.sets[i] : r.measures[i - r.sets.size()];
            char cell[40];
            std::snprintf(cell, sizeof(cell), "%.12g,", (raw - columns[i].unit.shift) / columns[i].unit.scale);
            out << cell;
        }
        out << r.seed << ',' << (r.held ? 1 : 0) << ',' << hex(r.digest) << '\n';
        events += r.events;
        held += r.held ? 1U : 0U;
    }
    a.csv.empty() ? static_cast<void>(std::cout << out.str()) : spill(a.csv, out.str());
    std::fprintf(stderr, "%zu runs (%zu held every expectation) in %.2f s on %u threads, %.3g handler runs/s\n", cases, held, took.count(), jobs, static_cast<double>(events) / took.count());
    return 0;
}

}  // namespace

int main(const int argc, char** argv)
{
    const Args a = parse(argc, argv);
    if (a.command == "replay") {
        return replay(a);
    }
    const std::string source = slurp(a.file);
    if (a.command == "run") {
        return run(a, source);
    }
    if (a.command == "verify") {
        return verify(a, source);
    }
    if (a.command == "sweep") {
        return sweep(a, source);
    }
    if (a.command == "check" || a.command == "describe") {
        std::string why;
        const auto p = build(source, a.sets, why, a.file);
        if (!p) {
            std::cerr << why;
            return 1;
        }
        if (a.command == "describe") {
            World w{*p, p->syntax.seed};
            Text t{};
            describe(*p, w, t);
            std::cout << text(t) << '\n';
        } else {
            std::printf("%s: ok, %u values, %u islands, %u handlers\n", a.file.c_str(), p->slots, p->islands(), p->tasks.len - 1U);
        }
        return 0;
    }
    quit("unknown command `" + a.command + "`; see arc-sim --help");
}
