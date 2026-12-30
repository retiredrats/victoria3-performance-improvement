// The merge of two modifier tables against the steps of the game, written out one by one, and
// against a plain map. The tables must agree slot by slot.
#include "../src/modifier_table.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <vector>

using namespace v3mac;

namespace {
std::size_t slots_of(const ModifierMap& m) { return static_cast<std::size_t>(m.mask) + 2 + m.longest; }

ModifierMap make(int power) {
    ModifierMap m{};
    m.mask = (1 << power) - 1;
    m.longest = static_cast<std::uint8_t>(power + 2);
    m.load = 0.9f;
    m.slots = static_cast<ModifierSlot*>(std::calloc(slots_of(m), sizeof(ModifierSlot)));
    m.slots[slots_of(m) - 1].distance = 1;  // ends every search
    return m;
}
ModifierSlot* game_emplace(ModifierMap& m, std::uint32_t hash, std::uint16_t type, std::int64_t value, bool& is_new);
void game_grow(ModifierMap& m, int power) {
    auto bigger = make(power);
    for (std::size_t i = 0; i + 1 < slots_of(m); ++i)
        if (bool n; m.slots[i].distance) game_emplace(bigger, m.slots[i].hash, m.slots[i].type, m.slots[i].value, n);
    std::free(m.slots);
    m = bigger;
}
// CPdxRobinHoodTableBase::EmplaceWithHash
ModifierSlot* game_emplace(ModifierMap& m, std::uint32_t hash, std::uint16_t type, std::int64_t value, bool& is_new) {
    auto* s = m.slots + (hash & static_cast<std::uint32_t>(m.mask));
    std::uint8_t distance = 1;
    is_new = false;
    if (s->distance)
        do {
            if (s->type == type) return s;
            ++distance, ++s;
        } while (s->distance >= distance);
    if (m.longest < distance || static_cast<float>(m.count + 1) / static_cast<float>(m.mask) > m.load) {
        int power = 1;
        while (1 << power <= m.mask + 1) ++power;
        game_grow(m, power);
        return game_emplace(m, hash, type, value, is_new);
    }
    is_new = true;
    if (!s->distance) {
        *s = {hash, distance, type, value};
    } else {
        ModifierSlot carry = *s;
        ++carry.distance;
        const ModifierSlot before = *s;
        *s = {hash, distance, type, value};
        std::vector<std::pair<ModifierSlot*, ModifierSlot>> undo{{s, before}};
        for (auto* next = s + 1; next->distance; ++next) {
            if (next->distance < carry.distance) {
                undo.push_back({next, *next});
                std::swap(carry, *next);
                ++carry.distance;
            } else if (++carry.distance > m.longest) {
                // the game grows the table from a state in the middle; growing first keeps the same entries
                for (auto it = undo.rbegin(); it != undo.rend(); ++it) *it->first = it->second;
                int power = 1;
                while (1 << power <= m.mask + 1) ++power;
                game_grow(m, power);
                return game_emplace(m, hash, type, value, is_new);
            }
            if (!next[1].distance) { next[1] = carry; ++m.count; return s; }
        }
        s[1] = carry;
    }
    ++m.count;
    return s;
}
void game_erase(ModifierMap& m, ModifierSlot* s) {
    while (s[1].distance >= 2) s[0] = s[1], --s[0].distance, ++s;
    s->distance = 0;
    --m.count;
}
ModifierMap copy_of(const ModifierMap& m) {
    ModifierMap c = m;
    c.slots = static_cast<ModifierSlot*>(std::malloc(slots_of(m) * sizeof(ModifierSlot)));
    std::memcpy(static_cast<void*>(c.slots), m.slots, slots_of(m) * sizeof(ModifierSlot));
    return c;
}
bool same(const ModifierMap& a, const ModifierMap& b) {
    if (a.count != b.count || a.mask != b.mask) return false;
    for (std::size_t i = 0; i + 1 < slots_of(a); ++i) {
        const auto &x = a.slots[i], &y = b.slots[i];
        if (x.distance != y.distance || (x.distance && (x.hash != y.hash || x.type != y.type || x.value != y.value))) return false;
    }
    return true;
}
} // namespace

template<bool masked>
int exercise() {
    std::mt19937_64 random(3);
    const auto pick = [&](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
    std::uint64_t checks = 0, failures = 0, entries = 0, emplaced = 0, moved = 0;
    for (int round = 0; round < 60000; ++round) {
        const int types = 1 + pick(1200);
        std::vector<std::uint64_t> categories(static_cast<std::size_t>(types));
        for (auto& c : categories) c = pick(5) ? std::uint64_t{1} << pick(6) : 0;
        std::map<int, std::int64_t> expected, source;
        auto to = make(3 + pick(5)), from = make(3 + pick(3));
        const auto fill = [&](ModifierMap& m, std::map<int, std::int64_t>& map, int n) {
            for (; n > 0; --n) {
                const auto type = static_cast<std::uint16_t>(pick(types + 3));
                const std::int64_t value = (pick(9) - 4) * 25000;
                bool is_new;
                if (!value || map.count(type)) continue;
                game_emplace(m, ModifierKey(type).hash, type, value, is_new);
                map[type] = value;
            }
        };
        fill(to, expected, pick(120));
        fill(from, source, pick(60));
        for (int i = pick(20); i > 0 && !expected.empty(); --i) {  // tables with gaps
            const auto it = std::next(expected.begin(), pick(static_cast<int>(expected.size())));
            bool is_new;
            const auto type = static_cast<std::uint16_t>(it->first);
            game_erase(to, game_emplace(to, ModifierKey(type).hash, type, 0, is_new));
            expected.erase(it);
        }
        const std::uint64_t wanted = pick(3) ? ~std::uint64_t{0} : static_cast<std::uint64_t>(pick(64));
        const std::int64_t factor = pick(2) ? fixed::kOne : (pick(7) - 3) * 50000 + pick(2);

        auto reference = copy_of(to);
        std::int32_t applied = 0;
        if (from.count > 0) {
            const int room = static_cast<int>(std::fma(static_cast<float>(from.count), std::fmax(1.0f / reference.load, 1.9f), 1.0f));
            int power = 3;
            while (1 << power < room) ++power;
            if (1 << power > reference.mask + 1) game_grow(reference, power);
        }
        for (std::size_t i = 0; i + 1 < slots_of(from); ++i) {
            const auto& e = from.slots[i];
            if (!e.distance || e.type >= types || !(categories[e.type] & wanted)) continue;
            bool is_new;
            const auto by = fixed::mul(factor, e.value);
            auto* s = game_emplace(reference, ModifierKey(e.type).hash, e.type, by, is_new);
            if (!is_new) s->value += by;
            ++applied;
            if (!s->value) game_erase(reference, s);
            if (!(expected[e.type] += by)) expected.erase(e.type);
        }
        const auto result = add_modifiers<masked>(to, from, factor, wanted, categories.data(), types, game_grow,
                                          [&](ModifierMap& m, const ModifierKey& key, std::int64_t value, std::int64_t by, std::int32_t& done) {
                                              bool is_new;
                                              ++done, ++emplaced;
                                              return game_emplace(m, key.hash, key.type, fixed::mul(by, value), is_new);
                                          });
        ++checks;
        entries += static_cast<std::uint64_t>(applied);
        if (result != applied || !same(to, reference) || static_cast<std::size_t>(to.count) != expected.size()) ++failures;
        for (const auto& [type, value] : expected)
            if (ModifierTable::at(&to)[ModifierKey(static_cast<std::uint16_t>(type))] != value) ++failures;
        for (std::size_t i = 0; i + 1 < slots_of(to); ++i) moved += to.slots[i].distance > 1;
        if (masked) to.clear_groups();
        else to.clear();
        if (to.count) ++failures;
        for (std::size_t i = 0; i + 1 < slots_of(to); ++i) failures += to.slots[i].distance != 0;
        std::free(to.slots), std::free(from.slots), std::free(reference.slots);
    }
    std::printf("modifier_table_test: %llu checks, %llu entries, %llu away from home, %llu grown by the game, %llu failures\n",
                static_cast<unsigned long long>(checks), static_cast<unsigned long long>(entries), static_cast<unsigned long long>(moved),
                static_cast<unsigned long long>(emplaced), static_cast<unsigned long long>(failures));
    return failures || !emplaced || !moved;
}

int main() { return exercise<false>() || exercise<true>(); }
