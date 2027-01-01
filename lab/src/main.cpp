#include "arc/greenhouse.hpp"
#include <cstdio>
#include <cstring>
#include <charconv>

using namespace arc::lab;
namespace {
int usage()
{
    std::fprintf(stderr, "Usage: arc-lab [--trace | --batch | --trials N] FILE.arc ...\nUse one file for history or trace. Trials use consecutive seeds (1..1000 runs).\n");
    return 2;
}
bool read(const char* path, Scenario& config)
{
    FILE* file = std::fopen(path, "rb");
    if (!file) {
        std::perror(path);
        return false;
    }
    char data[input_limit + 1];
    unsigned n = std::fread(data, 1, sizeof(data), file);
    bool failed = std::ferror(file);
    std::fclose(file);
    if (failed) {
        std::fprintf(stderr, "Cannot read %s\n", path);
        return false;
    }
    if (auto line = parse(data, n, config)) {
        const char* detail = "version or extra data";
        if (n > input_limit)
            detail = "over 512 bytes";
        else if (line >= 2 && line <= 12)
            detail = fields[line - 2].key;
        std::fprintf(stderr, "%s:%u: invalid greenhouse scenario (%s)\n", path, line, detail);
        return false;
    }
    return true;
}
}  // namespace

int main(int argc, char** argv)
{
    if (argc < 2)
        return usage();
    bool trace = !std::strcmp(argv[1], "--trace");
    bool trials = !std::strcmp(argv[1], "--trials");
    bool batch = trials || !std::strcmp(argv[1], "--batch");
    int start = 1 + (batch || trace) + trials;
    if (argc <= start || ((!batch || trials) && argc != start + 1) || argc - start > 1000)
        return usage();
    unsigned runs = 1;
    if (trials) {
        auto end = argv[2] + std::strlen(argv[2]);
        auto result = std::from_chars(argv[2], end, runs);
        if (result.ec != std::errc{} || result.ptr != end || !runs || runs > 1000)
            return usage();
    }
    if (batch) {
        std::printf("run");
        for (auto f : fields)
            std::printf(",%s", f.key);
        std::puts(",max_mc,above_target_intervals,energy_j,events");
    }
    unsigned index = 0;
    for (int i = start; i < argc; ++i) {
        Scenario s;
        if (!read(argv[i], s))
            return 2;
        if (!batch)
            std::puts(trace ? "second,id,parent,action,fan" : "minute,air_mc,rh_milli,outside_mc,probe_mc,sun_milli,fan,failed,energy_j,events");
        for (unsigned j = 0; j < runs; ++j, ++s.seed) {
            Greenhouse world;
            if (world.start(s) != Status::ok)
                return 1;
            Frame f{};
            unsigned peak = 0, above = 0;
            for (unsigned m = 0; m <= s.hours * 60; ++m) {
                auto status = world.next(f, [&](Record r) {
                    if (trace)
                        std::printf("%u,%u,%u,%u,%u\n", r.event.tick, r.event.id, r.event.parent, static_cast<unsigned>(r.event.action), r.fan);
                });
                if (status != Status::ok) {
                    std::fprintf(stderr, "Simulation stopped at minute %u, status %u\n", m, static_cast<unsigned>(status));
                    return 1;
                }
                if (batch) {
                    if (f.air_mc > peak)
                        peak = f.air_mc;
                    if (m && f.air_mc > s.target_c * 1000)
                        ++above;
                } else if (!trace)
                    std::printf("%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n", f.minute, f.air_mc, f.rh_milli, f.outside_mc, f.probe_mc, f.sun_milli, f.fan, f.failed, f.energy_j, f.events);
            }
            if (batch) {
                std::printf("%u", ++index);
                for (auto field : fields)
                    std::printf(",%u", s.*field.member);
                std::printf(",%u,%u,%u,%u\n", peak, above, f.energy_j, f.events);
            }
        }
    }
    return std::fflush(stdout) || std::ferror(stdout) ? 1 : 0;
}
