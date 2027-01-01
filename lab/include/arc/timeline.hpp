#pragma once
#include "queue.hpp"

namespace arc::lab {

static_assert(sizeof(unsigned) == 4);

enum class Status {
    ok,
    past,
    full,
    limit,
    empty,
    invalid,
    done
};

// Seconds in the greenhouse. Other models can select their own tick unit.
// IDs start at 1. Zero denotes an external cause.
template <class Action>
struct Event {
    unsigned tick{}, id{}, parent{};
    Action action{};
    bool operator<(const Event& other) const noexcept
    {
        return tick < other.tick || (tick == other.tick && id < other.id);
    }
    bool operator==(const Event&) const = default;
};

template <class Action, unsigned Capacity, template <class, unsigned> class Queue = Sorted>
class Timeline {
    Queue<Event<Action>, Capacity> pending{};
    unsigned clock{}, issued{}, budget;

public:
    constexpr explicit Timeline(unsigned quota) noexcept
        : budget(quota)
    {}
    unsigned now() const noexcept
    {
        return clock;
    }
    unsigned size() const noexcept
    {
        return pending.size();
    }
    bool due(unsigned through) const noexcept
    {
        return size() && pending.top().tick <= through;
    }
    [[nodiscard]] Status schedule(unsigned tick, Action action, unsigned parent = 0) noexcept
    {
        if (tick < clock)
            return Status::past;
        // Issued IDs are dense, but unprocessed events can have smaller IDs.
        // Only accept an explicit parent from the most recent dispatch.
        if (parent && parent != last)
            return Status::invalid;
        if (issued == budget)
            return Status::limit;
        if (!pending.push({tick, issued + 1, parent, action}))
            return Status::full;
        ++issued;
        return Status::ok;
    }
    [[nodiscard]] Status step(Event<Action>& event) noexcept
    {
        if (!size())
            return Status::empty;
        event = pending.pop();
        clock = event.tick;
        last = event.id;
        return Status::ok;
    }

private:
    unsigned last{};
};

}  // namespace arc::lab
