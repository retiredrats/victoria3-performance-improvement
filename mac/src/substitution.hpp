#pragma once
#include "fixed.hpp"
#include "read.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>

// How the shares of the goods that satisfy one pop need shift when supply changes, as
// SGoodsSubstitutionPredictionWeights calculates it. The game copies the whole table of supplies
// first; only the few goods of the need matter.
namespace v3mac::substitution {

struct Weights {
    std::int64_t own_before, own_after;  // of the good in question
    std::int64_t all_before, all_after;
    std::int64_t supply_before, supply_after;
};

constexpr std::size_t kEntry = 0x28;     // of CPopNeed: +8 largest, +0x10 smallest share, +0x18 weight, +0x20 good
constexpr std::int32_t kEntries = 32;

// CGoodsPool::Get. False if the good has no valid number.
inline bool amount(const void* pool, std::uint32_t good, std::int64_t& out) {
    if (good >= 128) return false;
    out = read<std::uint64_t>(pool, 0x20 + good / 64 * 8) >> (good & 63) & 1 ? read<const std::int64_t*>(pool, 8)[good] : 0;
    return true;
}

// `reserve` is the divisor the game applies to demand. False if only the game can do it.
// Wider modded needs use a separate instantiation. No allocation on a normal call.
template<bool wide = false, class Cost>
bool weigh(Weights& out, const void* good, const void* need, const void* change, const void* supply, const void* demand, std::int64_t reserve, Cost&& cost) {
    const auto count = read<std::int32_t>(need, 0x3c);
    const auto* entries = read<const std::uint8_t*>(need, 0x30);
    constexpr int capacity = wide ? 128 : kEntries;
    if (count < 0 || count > capacity || (count && !entries) || reserve <= 0) return false;
    Weights w{};
    std::int64_t before[capacity], after[capacity];
    for (std::int32_t i = 0; i < count; ++i) {
        const auto* wanted = read<const void*>(entries + i * kEntry, 0x20);
        if (!wanted) return false;
        const auto index = read<std::uint32_t>(wanted, 8);
        std::int64_t have, more, used;
        if (!amount(supply, index, have) || !amount(change, index, more) || !amount(demand, index, used)) return false;
        const auto price = cost(wanted);
        const auto kept = fixed::div(used, reserve);
        const auto worth = [&](std::int64_t offered) { return std::max<std::int64_t>(fixed::mul(offered - kept, price), 0); };
        before[i] = worth(have);
        after[i] = more ? worth(fixed::wrap_add(have, more)) : before[i];
        w.supply_before += before[i];
        w.supply_after += after[i];
    }
    if (w.supply_before > 0 && w.supply_after > 0) {
        for (std::int32_t i = 0; i < count; ++i) {
            const auto* entry = entries + i * kEntry;
            const auto weight = read<std::int64_t>(entry, 0x18);
            const auto least = fixed::mul(read<std::int64_t>(entry, 0x10), weight), most = fixed::mul(read<std::int64_t>(entry, 8), weight);
            const auto share = [&](std::int64_t part, std::int64_t whole) {
                // With no available supply the minimum share still applies.
                const auto value = wide && !part ? 0 : fixed::mul(fixed::div(part, whole), weight);
                return value < least ? least : std::min(value, most);
            };
            const auto old = share(before[i], w.supply_before);
            // Same numerator alone is insufficient: another good can change the denominator.
            const auto now = wide && before[i] == after[i] && w.supply_before == w.supply_after
                ? old : share(after[i], w.supply_after);
            w.all_before += old;
            w.all_after += now;
            if (read<const void*>(entry, 0x20) == good) {
                w.own_before += old;
                w.own_after += now;
            }
        }
    }
    out = w;
    return true;
}

} // namespace v3mac::substitution
