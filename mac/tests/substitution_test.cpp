// Compares weigh() with the way the game does it: add the change to a copy of all supplies, then
// value every good of the need twice.
#include "../src/substitution.hpp"
#include <cstdio>
#include <cstring>
#include <random>

using namespace v3mac;

namespace {
constexpr int kGoods = 128;
struct alignas(8) Good { std::uint8_t bytes[0x40]; } goods[kGoods];
struct Pool {
    std::int64_t numbers[kGoods]{};
    alignas(8) std::uint8_t bytes[0x50]{};
    Pool() { const auto* p = numbers; std::memcpy(bytes + 8, &p, 8); }
    void set(int i, std::int64_t value) {
        const auto word = 0x20 + 8 * (i / 64);
        auto bits = read<std::uint64_t>(bytes, word);
        numbers[i] = value;
        bits = value ? bits | 1ull << (i % 64) : bits & ~(1ull << (i % 64));
        std::memcpy(bytes + word, &bits, 8);
    }
    std::int64_t get(int i) const { return read<std::uint64_t>(bytes, 0x20 + 8 * (i / 64)) >> (i % 64) & 1 ? numbers[i] : 0; }
};
std::int64_t cost(const void* good) { return read<std::int16_t>(good, 0x34) * fixed::kOne; }
}

int main() {
    std::mt19937_64 random(7);
    const auto pick = [&](std::int64_t n) { return static_cast<std::int64_t>(random() % static_cast<std::uint64_t>(n)); };
    for (int i = 0; i < kGoods; ++i) {
        const std::uint32_t index = i;
        const auto price = static_cast<std::int16_t>(10 + i);
        std::memcpy(goods[i].bytes + 8, &index, 4);
        std::memcpy(goods[i].bytes + 0x34, &price, 2);
    }
    std::uint64_t checks = 0, empty = 0, failures = 0;
    for (int round = 0; round < 300000; ++round) {
        Pool supply, demand, change;
        const auto scale = std::int64_t{1} << (10 + pick(30));  // beyond the range of the short multiplication too
        for (int i = 0; i < kGoods; ++i) {
            if (pick(5)) supply.set(i, pick(scale));
            if (pick(5)) demand.set(i, pick(scale));
        }
        for (int i = 0; i < 3; ++i) change.set(static_cast<int>(pick(kGoods)), pick(scale) - scale / 2);
        const int count = round % 10 ? static_cast<int>(pick(9)) : 33 + static_cast<int>(pick(96));
        alignas(8) std::uint8_t entries[128 * substitution::kEntry]{}, need[0x40]{};
        int which[128];
        for (int i = 0; i < count; ++i) {
            which[i] = static_cast<int>(pick(kGoods));
            const std::int64_t most = 50000 + pick(100000), least = pick(50000), weight = 10000 + pick(300000);
            const void* good = &goods[which[i]];
            std::memcpy(entries + i * substitution::kEntry + 8, &most, 8);
            std::memcpy(entries + i * substitution::kEntry + 0x10, &least, 8);
            std::memcpy(entries + i * substitution::kEntry + 0x18, &weight, 8);
            std::memcpy(entries + i * substitution::kEntry + 0x20, &good, 8);
        }
        const auto* list = entries;
        std::memcpy(need + 0x30, &list, 8);
        std::memcpy(need + 0x3c, &count, 4);
        const void* own = &goods[count && pick(4) ? which[pick(count)] : pick(kGoods)];
        const std::int64_t reserve = 100000 + pick(300000);

        Pool changed;
        for (int i = 0; i < kGoods; ++i) changed.set(i, supply.get(i) + change.get(i));
        std::int64_t expected[6]{}, value[2][128], total[2]{};
        for (int side = 0; side < 2; ++side)
            for (int i = 0; i < count; ++i) {
                const auto offered = (side ? changed : supply).get(which[i]);
                value[side][i] = std::max<std::int64_t>(0, fixed::mul(offered - fixed::div(demand.get(which[i]), reserve), cost(&goods[which[i]])));
                total[side] += value[side][i];
            }
        expected[4] = total[0];
        expected[5] = total[1];
        for (int side = 0; side < 2 && total[0] > 0 && total[1] > 0; ++side)
            for (int i = 0; i < count; ++i) {
                const auto* e = entries + i * substitution::kEntry;
                const auto weight = read<std::int64_t>(e, 0x18);
                auto share = std::min(fixed::mul(fixed::div(value[side][i], total[side]), weight), fixed::mul(read<std::int64_t>(e, 8), weight));
                share = std::max(share, fixed::mul(read<std::int64_t>(e, 0x10), weight));
                expected[2 + side] += share;
                if (&goods[which[i]] == own) expected[side] += share;
            }
        substitution::Weights result;
        ++checks;
        empty += total[0] <= 0 || total[1] <= 0;
        const bool basic = substitution::weigh(result, own, need, change.bytes, supply.bytes, demand.bytes, reserve, cost);
        if (basic != (count <= 32) || (basic && std::memcmp(&result, expected, sizeof(expected)))) ++failures;
        if (!substitution::weigh<true>(result, own, need, change.bytes, supply.bytes, demand.bytes, reserve, cost) ||
            std::memcmp(&result, expected, sizeof(expected))) ++failures;
        const int too_many = 129;
        std::memcpy(need + 0x3c, &too_many, 4);
        if (substitution::weigh<true>(result, own, need, change.bytes, supply.bytes, demand.bytes, reserve, cost)) ++failures;
    }
    std::printf("substitution_test: %llu checks, %llu without supply, %llu failures\n", static_cast<unsigned long long>(checks),
                static_cast<unsigned long long>(empty), static_cast<unsigned long long>(failures));
    return failures || empty == checks || !empty;
}
