// Random pools: a view with two goods changed reads the same as copies changed the way the game does it,
// and the original stays as it was.
#include "../src/goods_view.hpp"
#include "../src/goods_amount.hpp"
#include <array>
#include <cstdio>
#include <random>
#include <vector>

using namespace v3mac;

namespace {

std::mt19937 rng(5);
int pick(int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); }

struct Pool {
    const void* vtable;
    const std::int64_t* amounts;
    std::int32_t capacity, size;
    const void* allocator;
    std::uint64_t bits[2];
    const void* prestige;
    std::int32_t prestige_capacity, prestige_count;
    const void* prestige_allocator;
    std::int32_t keep_zeros, pad;
};
static_assert(sizeof(Pool) == goods_view::kPool);

long checks, failures;
void expect(bool ok, const char* what) {
    ++checks;
    if (!ok && ++failures < 10) std::printf("FAILED: %s\n", what);
}

struct Model {  // CGoodsPool::Change<std::plus>
    std::vector<std::int64_t> amounts;
    std::array<std::uint64_t, 2> bits;
    void add(int index, std::int64_t amount, bool keep, int goods) {
        if (!amount) return;
        auto& word = bits[static_cast<std::size_t>(index) / 64];
        const auto bit = std::uint64_t{1} << (index % 64);
        const auto i = static_cast<std::size_t>(index);
        const auto sum = (word & bit ? amounts[i] : 0) + amount;
        if (amounts.empty()) amounts.resize(static_cast<std::size_t>(goods));
        amounts[i] = sum;
        word = !sum && !keep ? word & ~bit : word | bit;
    }
};

void round() {
    const int goods = 1 + pick(128);
    std::array<Pool, 8> pools{};
    std::array<std::vector<std::int64_t>, 8> store;
    std::array<Model, 8> model;
    int dummy = 0;
    for (std::size_t p = 0; p < 8; ++p) {
        if (pick(4)) {
            store[p].resize(static_cast<std::size_t>(goods));
            for (int i = 0; i < goods; ++i)
                if (pick(2)) {
                    store[p][static_cast<std::size_t>(i)] = pick(5) - 2;
                    pools[p].bits[i / 64] |= std::uint64_t{1} << (i % 64);
                }
            pools[p].amounts = store[p].data();
            pools[p].size = pools[p].capacity = goods;
        }
        pools[p].vtable = &dummy;
        pools[p].allocator = &dummy;
        pools[p].keep_zeros = pick(4) == 0;
        pools[p].prestige_count = pick(4) == 0;
        model[p] = {store[p], {pools[p].bits[0], pools[p].bits[1]}};
    }
    const auto original = pools;
    const auto stored = store;
    goods_view::View<8, 2> view(pools.data());
    const int index = pick(goods);
    const std::int64_t amount = pick(5) - 2;
    for (const std::size_t p : {static_cast<std::size_t>(pick(4)), static_cast<std::size_t>(4 + pick(4))}) {
        model[p].add(index, amount, pools[p].keep_zeros, goods);
        const bool done = view.add(p * sizeof(Pool), static_cast<std::uint32_t>(index), amount, goods);
        const bool gone = !(model[p].bits[static_cast<std::size_t>(index) / 64] >> (index % 64) & 1);
        expect(done || (gone && pools[p].prestige_count), "declined without need");
        if (!done) return;
    }
    std::array<Pool, 8> seen;
    std::memcpy(static_cast<void*>(seen.data()), view.data(), sizeof(seen));
    for (std::size_t p = 0; p < 8; ++p) {
        expect(seen[p].bits[0] == model[p].bits[0] && seen[p].bits[1] == model[p].bits[1], "bits");
        expect(static_cast<std::size_t>(seen[p].size) == model[p].amounts.size(), "size");
        for (int i = 0; i < goods; ++i)
            if (seen[p].bits[i / 64] >> (i % 64) & 1) expect(seen[p].amounts[i] == model[p].amounts[static_cast<std::size_t>(i)], "amount");
        expect(seen[p].prestige_count == original[p].prestige_count && seen[p].keep_zeros == original[p].keep_zeros, "other fields");
    }
    expect(!std::memcmp(pools.data(), original.data(), sizeof(pools)) && store == stored, "original changed");
}

} // namespace

int main() {
    Pool test{};
    std::int64_t data[128]{}, value;
    expect(goods::amount(&test, 0, value) && !value, "empty");
    expect(!goods::amount(&test, 128, value) && !goods::amount(&test, UINT32_MAX, value), "invalid index");
    test.bits[1] = 1ULL << 63;
    test.size = 128;
    expect(!goods::amount(&test, 127, value), "missing data");
    test.amounts = data;
    test.size = 127;
    expect(!goods::amount(&test, 127, value), "short data");
    test.size = 128;
    data[127] = -55;
    expect(goods::amount(&test, 127, value) && value == -55, "highest bit");
    for (int i = 0; i < 20000; ++i) round();
    goods_view::View<1, 1> view(std::array<Pool, 1>{}.data());
    expect(!view.add(0, 128, 1, 128) && !view.add(0, 5, 1, 5) && !view.add(0, 0xffffffff, 1, 60), "index out of range");
    expect(view.add(0, 4, 1, 5) && !view.add(0, 4, 1, 5), "one change only");
    std::printf("goods view: %ld checks, %ld failures\n", checks, failures);
    return failures != 0;
}
