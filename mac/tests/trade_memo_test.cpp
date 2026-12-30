// Random rounds of changes: whatever the memo still knows equals a fresh calculation from the same
// numbers the game would use, and everything that did not change is still known.
#include "../src/trade_memo.hpp"
#include <cstdio>
#include <random>
#include <vector>

using namespace v3mac;
using namespace v3mac::state_trades;

namespace {

std::mt19937 rng(11);
int pick(int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); }
long checks, failures, hits;
void expect(bool ok, const char* what) {
    ++checks;
    if (!ok && ++failures < 10) std::printf("FAILED: %s\n", what);
}

struct Pool {
    const void* vtable;
    const std::int64_t* amounts;
    std::int32_t capacity, size;
    const void* allocator;
    std::uint64_t bits[2];
    std::uint8_t rest[0x20];
};
static_assert(sizeof(Pool) == 0x50);

struct Changes {
    Pool pool[kPools]{};
    std::vector<std::int64_t> store[kPools];
    std::int64_t get(int p, int g) const { return pool[p].bits[g / 64] >> (g % 64) & 1 ? store[p][static_cast<std::size_t>(g)] : 0; }
    void set(int p, int g, std::int64_t value, int goods, bool keep) {
        if (store[p].empty()) store[p].resize(static_cast<std::size_t>(goods));
        store[p][static_cast<std::size_t>(g)] = value;
        pool[p].amounts = store[p].data();
        pool[p].size = pool[p].capacity = goods;
        const auto bit = std::uint64_t{1} << (g % 64);
        if (value || keep) pool[p].bits[g / 64] |= bit;
        else pool[p].bits[g / 64] &= ~bit, store[p][static_cast<std::size_t>(g)] = pick(2) ? 77 : 0;  // a leftover nobody may read
    }
};

// Depends on exactly what the game's calculation depends on.
Values calculate(const Changes& c, int kind, int g, const std::vector<GoodsSet>& shared) {
    std::int64_t sum = kind * 1000003 + g;
    for (int p = 0; p < kPools; ++p) sum = sum * 31 + c.get(p, g);
    shared[static_cast<std::size_t>(g)].all([&](std::uint32_t other) { sum = sum * 37 + c.get(0, static_cast<int>(other)); return true; });
    return {{sum, sum + 1, sum + 2, sum + 3, sum + 4, sum + 5}};
}

void game(bool sparse, int goods) {
    std::vector<GoodsSet> shared(static_cast<std::size_t>(goods));
    for (int g = 0; g < goods; ++g) shared[static_cast<std::size_t>(g)].add(static_cast<std::uint32_t>(g));
    for (int n = pick(10); n--;) {  // needs
        std::vector<std::uint32_t> members;
        for (int i = 1 + pick(6); i--;) members.push_back(static_cast<std::uint32_t>(pick(goods)));
        for (auto a : members) for (auto b : members) shared[a].add(b);
    }
    TradeMemo memo;
    memo.start(pick(kMaxGoods) + 1);
    memo.start(goods, sparse);
    Changes c;
    for (int round = 0; round < 60; ++round) {
        std::vector<char> touched(static_cast<std::size_t>(goods));
        const auto before = c;
        if (round == 10)
            for (int g = 0; g < goods; ++g) c.set(0, g, g + 1, goods, false);
        if (round == 11) c.pool[0] = {}, c.store[0].clear();
        for (int n = pick(round ? 4 : 40); n--;) {
            const int p = pick(kPools), g = pick(goods);
            c.set(p, g, pick(5) - 2, goods, pick(4) == 0);
        }
        for (int g = 0; g < goods; ++g) {
            for (int p = 0; p < kPools; ++p) touched[static_cast<std::size_t>(g)] |= c.get(p, g) != before.get(p, g);
            shared[static_cast<std::size_t>(g)].all([&](std::uint32_t o) { touched[static_cast<std::size_t>(g)] |= c.get(0, static_cast<int>(o)) != before.get(0, static_cast<int>(o)); return true; });
        }
        for (int n = 0; n < 5; ++n) {
            const int g = pick(goods);
            expect(!round || memo.holds(&c, static_cast<std::uint32_t>(g), shared.data()) == !touched[static_cast<std::size_t>(g)], "holds");
        }
        expect(memo.refresh(&c, shared.data()), "refresh");
        for (int g = 0; g < goods; ++g)
            for (int kind = 0; kind < kKinds; ++kind) {
                const auto now = calculate(c, kind, g, shared);
                if (const auto* values = memo.find(kind, static_cast<std::uint32_t>(g))) {
                    ++hits;
                    expect(!std::memcmp(values, &now, sizeof(now)), "a known value is out of date");
                } else {
                    expect(!round || touched[static_cast<std::size_t>(g)], "forgotten without need");
                    memo.put(kind, static_cast<std::uint32_t>(g), now);
                }
            }
    }
    if (goods > 1) {
        Changes other;
        other.set(3, 0, 5, goods - 1, false);
        expect(!memo.refresh(&other, shared.data()), "a table of another size");
    }
}

} // namespace

int main() {
    for (const bool sparse : {false, true}) {
        rng.seed(11);
        for (const int goods : {1, 59, 63, 64, 65, 83, 127, 128}) game(sparse, goods);
        for (int i = 0; i < 400; ++i) game(sparse, 1 + pick(kMaxGoods));
    }
    std::printf("trade_memo_test: %ld checks, %ld known, %ld failures\n", checks, hits, failures);
    return failures != 0;
}
