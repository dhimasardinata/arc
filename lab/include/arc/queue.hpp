#pragma once

namespace arc::lab {

// Value queues for flat, non-throwing records. Include a unique sequence
// number in the ordering key when ties must be stable. Check size() before
// top() and pop(). References to top() do not survive queue mutation.
template <class T, unsigned Capacity>
class Sorted {
    static_assert(Capacity > 0);
    T items[Capacity]{};
    unsigned used{};

public:
    [[nodiscard]] unsigned size() const noexcept
    {
        return used;
    }

    [[nodiscard]] const T& top() const noexcept
    {
        if (!used || used > Capacity) {
            __builtin_trap();
        }
        return items[used - 1];
    }

    [[nodiscard]] bool push(T value) noexcept
    {
        if (used >= Capacity) {
            return false;
        }
        // Descending order leaves the next event at the end.
        unsigned index = used;
        while (index && items[index - 1] < value) {
            items[index] = items[index - 1];
            --index;
        }
        items[index] = value;
        ++used;
        return true;
    }

    [[nodiscard]] T pop() noexcept
    {
        T first = top();
        --used;
        return first;
    }
};

template <class T, unsigned Capacity>
class Heap {
    static_assert(Capacity > 0);
    T items[Capacity]{};
    unsigned used{};

public:
    [[nodiscard]] unsigned size() const noexcept
    {
        return used;
    }

    [[nodiscard]] const T& top() const noexcept
    {
        if (!used || used > Capacity) {
            __builtin_trap();
        }
        return items[0];
    }

    [[nodiscard]] bool push(T value) noexcept
    {
        if (used >= Capacity) {
            return false;
        }
        unsigned index = used;
        while (index) {
            const unsigned parent = (index - 1) / 2;
            if (!(value < items[parent])) {
                break;
            }
            items[index] = items[parent];
            index = parent;
        }
        items[index] = value;
        ++used;
        return true;
    }

    [[nodiscard]] T pop() noexcept
    {
        T first = top();
        if (--used == 0) {
            return first;
        }
        const T last = items[used];
        unsigned index = 0;
        // Check for leaves before multiplying to keep both children in range
        // of unsigned even for maximum capacity.
        while (index < used / 2) {
            unsigned child = index * 2 + 1;
            if (child + 1 < used && items[child + 1] < items[child]) {
                ++child;
            }
            if (!(items[child] < last)) {
                break;
            }
            items[index] = items[child];
            index = child;
        }
        items[index] = last;
        return first;
    }
};

}  // namespace arc::lab
