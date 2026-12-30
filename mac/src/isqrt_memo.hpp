#pragma once
#include <cstdint>

namespace v3mac::isqrt_memo {

// The Mac function iterates in fixed point with a tolerance. An integer square
// root can round differently. Cache the native answer using the entire input.
class Cache {
    struct Entry { std::int64_t input, result; };
    Entry slots[1024]{};
public:
    template<class Native>
    std::int64_t get(std::int64_t input, Native compute, bool& hit) {
        auto& entry = slots[(std::uint64_t(input) * 0x9e3779b97f4a7c15ULL) >> 54];
        hit = input != 0 && input == entry.input;
        if (!hit) entry = {input, compute()};
        return entry.result;
    }
};

} // namespace v3mac::isqrt_memo
