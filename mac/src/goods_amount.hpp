#pragma once
#include "read.hpp"
#include <cstdint>

namespace v3mac::goods {

// A clear bit means zero even in a pool with no allocated amounts. A set
// bit must point at a live array element. Decline inconsistent layouts.
inline bool amount(const void* pool, std::uint32_t index, std::int64_t& out) {
    if (index >= 128) return false;
    const auto bits = read<std::uint64_t>(pool, 0x20 + index / 64 * 8);
    out = 0;
    if (!(bits >> (index & 63) & 1)) return true;
    const auto* data = read<const std::int64_t*>(pool, 8);
    if (!data || read<std::int32_t>(pool, 0x14) <= static_cast<std::int32_t>(index)) return false;
    out = data[index];
    return true;
}

} // namespace v3mac::goods
