#pragma once
#include "fixed.hpp"
#include "read.hpp"
#include <bit>
#include <cmath>
#include <cstdint>

// The game's map from a modifier type to its value: open addressing, where every slot stores its
// distance from the slot the key hashes to, plus one; zero means empty.
namespace v3mac {

struct ModifierKey {
    std::uint16_t type;
    std::uint32_t hash;  // FNV-1a over the two bytes, once for all tables
    explicit ModifierKey(std::uint16_t t)
        : type(t), hash((((0x811c9dc5u ^ (t & 0xff)) * 0x1000193u) ^ (t >> 8)) * 0x1000193u) {}
};

struct ModifierTable {
    const std::uint8_t* slots;
    std::int32_t mask;

    static constexpr std::size_t kSlot = 0x18;  // +4 distance, +8 type, +0x10 value

    static ModifierTable at(const void* map) { return {read<const std::uint8_t*>(map, 0), read<std::int32_t>(map, 0xc)}; }
    // Of NJominiModifier::CObjectModifier and of CDatabaseModifier behind a name.
    static ModifierTable of_object(const void* modifier) { return at(static_cast<const std::uint8_t*>(modifier) + 0x10); }

    std::int64_t operator[](const ModifierKey& key) const {
        const auto* slot = slots + static_cast<std::ptrdiff_t>(static_cast<std::int32_t>(key.hash) & mask) * static_cast<std::ptrdiff_t>(kSlot);
        for (std::uint8_t distance = 1; slot[4] >= distance && distance; ++distance, slot += kSlot)
            if (read<std::uint16_t>(slot, 8) == key.type) return read<std::int64_t>(slot, 0x10);
        return 0;
    }
};

// The same map, to be changed. Slots end up exactly where the game would put them.
struct ModifierSlot {
    std::uint32_t hash;
    std::uint8_t distance;
    alignas(8) std::uint16_t type;
    std::int64_t value;
};
static_assert(sizeof(ModifierSlot) == ModifierTable::kSlot);

struct ModifierMap {
    ModifierSlot* slots;
    std::int32_t count, mask;
    std::uint8_t longest;  // distance; so many more slots follow the last one a key can hash to
    float load;
    void* allocator;

    // Slots are used at random, so asking about each one costs a wrong guess of the processor every
    // other time.
    void clear() {
        for (auto* slot = slots; count > 0; ++slot) {
            count -= slot->distance != 0;
            slot->distance = 0;
        }
    }

    // Count and zero eight distance bytes independently. The count includes
    // occupied slots only, so the sentinel is never touched.
    void clear_groups() {
        auto* p = slots;
        while (count >= 8) {
            int used = 0;
            for (int i = 0; i < 8; ++i) {
                used += p[i].distance != 0;
                p[i].distance = 0;
            }
            count -= used;
            p += 8;
        }
        for (; count > 0; ++p) {
            count -= p->distance != 0;
            p->distance = 0;
        }
    }

    void erase(ModifierSlot* slot) {
        for (; slot[1].distance > 1; ++slot) {
            slot[0] = slot[1];
            --slot[0].distance;
        }
        slot->distance = 0;
        --count;
    }

    // Puts a new entry at `slot`, where the search for it ended after `distance` steps. False, and
    // nothing done, if the table has to grow for it.
    bool insert(ModifierSlot* slot, std::uint32_t hash, std::uint8_t distance, std::uint16_t type, std::int64_t value) {
        if (longest < distance || static_cast<float>(count + 1) / static_cast<float>(mask) > load) return false;
        if (slot->distance) {
            auto moved = static_cast<std::uint8_t>(slot->distance + 1);
            for (auto* next = slot + 1; next->distance; ++next) {
                if (next->distance < moved) moved = static_cast<std::uint8_t>(next->distance + 1);
                else if (++moved > longest) return false;
            }
            ModifierSlot carried = *slot;
            ++carried.distance;
            for (auto* next = slot + 1;; ++next, ++carried.distance) {
                if (next->distance >= carried.distance) continue;
                const ModifierSlot other = *next;
                *next = carried;
                if (!other.distance) break;
                carried = other;
            }
        }
        *slot = {hash, distance, type, value};
        ++count;
        return true;
    }
};
static_assert(sizeof(ModifierMap) == 0x20);

// Adds factor times every entry of `from` whose type has one of the wanted categories, and returns
// how many there were. The game grows the table: grow(to, power of two) and
// emplace(to, key, value, factor, applied), which returns the slot of the new entry.
// Walk occupied slots in table order, keeping an eight-slot mask in a
// register instead of compacting indices through one dependent store chain.
template<class Visit>
inline void visit_masked(const ModifierMap& from, Visit visit) {
    const int size = from.mask + 1 + from.longest;
    int left = from.count, start = 0;
    for (; left > 0 && start + 8 <= size; start += 8) {
        unsigned bits = 0;
        for (int j = 0; j < 8; ++j)
            bits |= unsigned(from.slots[start + j].distance != 0) << j;
        while (bits) {
            visit(from.slots[start + std::countr_zero(bits)]);
            bits &= bits - 1;
            --left;
        }
    }
    for (; left > 0 && start < size; ++start)
        if (from.slots[start].distance) {
            visit(from.slots[start]);
            --left;
        }
}

template<bool masked = false, class Grow, class Emplace>
std::int32_t add_modifiers(ModifierMap& to, const ModifierMap& from, std::int64_t factor, std::uint64_t wanted, const std::uint64_t* categories,
                           std::int32_t types, Grow&& grow, Emplace&& emplace) {
    std::int32_t applied = 0;
    if (from.count < 1) return 0;
    const auto room = static_cast<std::int32_t>(std::fma(static_cast<float>(static_cast<std::uint32_t>(from.count)), std::fmax(1.0f / to.load, 1.9f), 1.0f));
    const int power = room < 2 ? 3 : std::max(32 - __builtin_clz(static_cast<std::uint32_t>(room - 1)), 3);
    if (1 << power > to.mask + 1) grow(to, power);

    const auto apply = [&](const ModifierSlot& entry) {
        if (entry.type >= types || !(categories[entry.type] & wanted)) return;
        const auto by = factor == fixed::kOne ? entry.value : fixed::mul(factor, entry.value);
        const ModifierKey key(entry.type);
        auto* slot = to.slots + (static_cast<std::int32_t>(key.hash) & to.mask);
        std::uint8_t distance = 1;
        bool known = false;
        if (slot->distance) {
            do {
                if ((known = slot->type == key.type)) break;
                ++distance;
                ++slot;
            } while (slot->distance >= distance);
        }
        if (known) {
            slot->value = fixed::wrap_add(slot->value, by);
            ++applied;
        } else if (to.insert(slot, key.hash, distance, key.type, by)) {
            ++applied;
        } else {
            slot = emplace(to, key, entry.value, factor, applied);
        }
        if (!slot->value) to.erase(slot);
    };
    if constexpr (masked) {
        visit_masked(from, apply);
    } else {
        constexpr int kBatch = 32;
        int used[kBatch];
        const int size = from.mask + 1 + from.longest;
        std::int32_t left = from.count;
        for (int begin = 0; begin < size && left > 0; begin += kBatch) {
            int n = 0;
            for (int i = begin, end = std::min(begin + kBatch, size); i < end; ++i) {
                used[n] = i;
                n += from.slots[i].distance != 0;
            }
            left -= n;
            for (int i = 0; i < n; ++i) apply(from.slots[used[i]]);
        }
    }
    return applied;
}

} // namespace v3mac
