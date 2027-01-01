#include "arc/greenhouse.hpp"
using namespace arc::lab;

namespace {
char input[input_limit];
constinit Frame frames[max_hours * 60 + 1]{};
constinit Record records[event_limit]{};
constinit Greenhouse checkpoints[max_hours + 1]{};
unsigned minutes;
constinit Frame restored{};
static_assert(sizeof(Frame) == 40 && sizeof(Record) == 20);
}  // namespace

// One sandboxed instance per worker. Only addresses within linear memory.
extern "C" {
char* source()
{
    return input;
}
Frame* history()
{
    return frames;
}
Record* trace()
{
    return records;
}

int run(unsigned size)
{
    minutes = 0;
    Scenario s;
    if (auto line = parse(input, size, s))
        return -static_cast<int>(line);
    Greenhouse world;
    if (world.start(s) != Status::ok)
        return 0;
    unsigned n = 0;
    for (unsigned i = 0; i <= s.hours * 60; ++i) {
        if (i % 60 == 0)
            checkpoints[i / 60] = world;
        if (world.next(frames[i], [&](Record r) { records[n++] = r; }) != Status::ok)
            return 0;
    }
    minutes = s.hours * 60 + 1;
    return static_cast<int>(minutes);
}

Frame* seek(unsigned minute)
{
    if (minute >= minutes)
        return nullptr;
    auto world = checkpoints[minute / 60];
    for (unsigned i = minute - minute % 60; i <= minute; ++i) {
        if (world.next(restored) != Status::ok || restored != frames[i])
            return nullptr;
    }
    return &restored;
}
}
