#include "prestige_cost.hpp"
#include "db_access.hpp"
#include "features.hpp"
#include "runtime.hpp"
#include "split.hpp"
#include <atomic>
#include <cstdlib>

// The standard of living of every pop, the strength of every unit and the values of every ship ask
// for this share.
namespace v3mac::prestige_cost {
namespace {

using Fraction = std::int64_t (*)(const void* pool, std::uint8_t category);
void* target;
Fraction native;
std::uint64_t shadow = 0;
thread_local std::uint64_t turn = 0;
std::atomic<std::uint64_t> calls, with_prestige, checked, mismatched;
Split split;

std::int64_t ours(const void* pool, std::uint8_t category) {
    const auto entries = read<std::int32_t>(pool, 0x3c);
    if (multiplayer() || entries < 0) return native(pool, category);
    if (!entries) return 0;
    const auto goods = db_access::goods();
    return goods.usable() ? fraction(pool, category, goods) : native(pool, category);
}

std::int64_t on_fraction(const void* pool, std::uint8_t category) {
    if (!counting()) [[likely]] return ours(pool, category);
    calls.fetch_add(1, std::memory_order_relaxed);
    if (read<std::int32_t>(pool, 0x3c) > 0) with_prestige.fetch_add(1, std::memory_order_relaxed);
    std::int64_t result;
    if (Split::on()) {
        split.run(1, [&] { result = native(pool, category); }, [&] { result = ours(pool, category); });
        return result;
    }
    result = ours(pool, category);
    if (shadow && ++turn % shadow == 0) {
        checked.fetch_add(1, std::memory_order_relaxed);
        if (const auto expected = native(pool, category); expected != result && mismatched.fetch_add(1, std::memory_order_relaxed) < 20)
            log("prestige_cost MISMATCH native=%lld ours=%lld", expected, result);
    }
    return result;
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    if (const char* text = std::getenv("V3PERF_SHADOW")) shadow = std::strtoull(text, nullptr, 10);
    db_access::want_goods(symbols);
    symbols.push_back({"__ZNK10CGoodsPool33CalcTotalPrestigeGoodCostFractionEN13GoodsCategory5ValueE", &target});
    hooks.push_back({&target, reinterpret_cast<void*>(on_fraction), reinterpret_cast<void**>(&native)});
}

void report() {
    log("prestige_cost calls=%llu with_prestige=%llu checked=%llu mismatched=%llu", calls.load(), with_prestige.load(), checked.load(), mismatched.load());
    split.report("prestige_cost");
}

} // namespace v3mac::prestige_cost
