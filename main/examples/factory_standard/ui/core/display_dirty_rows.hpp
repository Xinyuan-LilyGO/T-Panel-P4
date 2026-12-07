#pragma once

#include <algorithm>
#include <climits>

namespace factory::ui {
// DIRECT mode copies previous dirty regions between the two framebuffers.
// Flush both previous and current rows so those synchronization writes reach
// RAM too. The first submission after reset always flushes the entire buffer.
class DisplayDirtyRows {
public:
    struct Rows { int first, last; };
    void reset() { pending_ = {INT_MAX, -1}; previous_ = {0, INT_MAX}; }
    void add(int first, int last, int height)
    {
        if (first < 0 || last < first || last >= height) { pending_ = {0, INT_MAX}; return; }
        pending_.first = std::min(pending_.first, first);
        pending_.last = std::max(pending_.last, last);
    }
    Rows submit(int height)
    {
        if (pending_.last < 0) pending_ = {0, height - 1};
        Rows result{std::min(pending_.first, previous_.first),
                    std::min(height - 1, std::max(pending_.last, previous_.last))};
        previous_ = pending_;
        pending_ = {INT_MAX, -1};
        return result;
    }
private:
    Rows pending_{INT_MAX, -1}, previous_{0, INT_MAX};
};
} // namespace factory::ui
