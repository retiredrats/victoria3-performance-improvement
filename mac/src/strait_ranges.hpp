#pragma once
#include <cstdint>

namespace v3mac::decisions {
// A run of consecutive province IDs. span is the last ID minus the first.
struct Range {
    std::uint16_t first, span;
    unsigned last() const { return unsigned(first) + span; }
    bool operator==(const Range&) const = default;
};
static_assert(sizeof(Range) == 4);
struct Union {
    static constexpr int limit = 256;
    Range ranges[limit];
    int count, added;

    // Both sets must be sorted and canonical. Build in scratch first so that
    // declining never changes the caller's storage or the source set.
    bool merge(const Range* a, int n, const Range* b, int m) {
        if (n < 0 || m <= 0 || n > limit || m > limit - n || (!a && n) || !b) return false;
        count = 0;
        added = 0;
        int i = 0, j = 0;
        while (i < n || j < m) {
            const bool left = j == m || (i < n && a[i].first <= b[j].first);
            const auto* input = left ? a : b;
            const int at = left ? i++ : j++;
            const Range x = input[at];
            if (x.last() >= 65535 || (at && input[at - 1].last() + 1 >= x.first)) return false;
            if (left) added -= x.span + 1;
            if (!count || ranges[count - 1].last() + 1 < x.first) {
                ranges[count++] = x;
                added += x.span + 1;
            } else {
                auto& prev = ranges[count - 1];
                if (x.last() > prev.last()) {
                    added += static_cast<int>(x.last() - prev.last());
                    prev.span = static_cast<std::uint16_t>(x.last() - prev.first);
                }
            }
        }
        return true;
    }
};
} // namespace v3mac::decisions
