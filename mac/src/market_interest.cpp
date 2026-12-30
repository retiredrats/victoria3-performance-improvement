#include "features.hpp"
#include "market_interest.hpp"
#include <atomic>
#include <cstdlib>

namespace v3mac::market_interest {
namespace {

using Price = void (*)(void*);
using Interested = bool (*)(Ptr, Ptr);
using Tier = Ptr (*)(Ptr, Ptr, Ptr);
Price exports_target, potentials_target, exports, potentials;
Interested interest_target, interest;
Tier tier_target, tier;
thread_local Queries queries;
std::atomic<bool> disabled;
std::uint64_t shadow;
struct Stats {
    std::atomic<std::uint64_t> hits, checked;
};
Stats routes, tiers;

void price(void* state, Price native) {
    if (multiplayer() || disabled.load(std::memory_order_relaxed)) return native(state);
    Queries::Pass scope(queries);
    native(state);
}
void on_exports(void* state) { price(state, exports); }
void on_potentials(void* state) { price(state, potentials); }

template<class Result, class Native>
Result verify(Stats& stats, Result result, Native native) {
    if (!shadow || (stats.hits.fetch_add(1, std::memory_order_relaxed) + 1) % shadow) return result;
    const auto expected = native();
    const auto count = stats.checked.fetch_add(1, std::memory_order_relaxed) + 1;
    if (result != expected && !disabled.exchange(true))
        log("market_interest MISMATCH, disabling reuse");
    if (!(count & (count - 1))) report();
    return expected;
}

bool on_interest(Ptr country, Ptr market) {
    const auto get = [&] { return interest(country, market); };
    if (!queries.active() || disabled.load(std::memory_order_relaxed) || multiplayer()) return get();
    bool hit;
    const auto value = queries.interested(country, market, hit, get);
    return hit && shadow ? verify(routes, value, get) : value;
}

Ptr on_tier(Ptr manager, Ptr country, Ptr market) {
    const auto get = [&] { return tier(manager, country, market); };
    if (!queries.active() || disabled.load(std::memory_order_relaxed) || multiplayer()) return get();
    bool hit;
    const auto value = queries.tier(manager, country, market, hit, get);
    return hit && shadow ? verify(tiers, value, get) : value;
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    if (const char* text = std::getenv("V3PERF_SHADOW")) shadow = std::strtoull(text, nullptr, 10);
    const auto hook = [&](const char* name, auto& target, auto* replacement, auto& original) {
        symbols.push_back({name, reinterpret_cast<void**>(&target)});
        hooks.push_back({&target, reinterpret_cast<void*>(replacement), reinterpret_cast<void**>(&original)});
    };
    hook("__ZN17CStatePricingData29PrepareStateToStateExportDataEv", exports_target, on_exports, exports);
    hook("__ZN17CStatePricingData21UpdateTradePotentialsEv", potentials_target, on_potentials, potentials);
    hook("__ZNK8CCountry40HasOwnOrMarketControllerInterestInMarketERK7CMarket", interest_target, on_interest, interest);
    hook("__ZNK16CInterestManager23GetInterestTierInMarketERK8CCountryRK7CMarket", tier_target, on_tier, tier);
}

void report() {
    if (shadow) log("market_interest routes=%llu checked=%llu tiers=%llu checked=%llu mismatched=%d",
                    routes.hits.load(), routes.checked.load(), tiers.hits.load(), tiers.checked.load(), int(disabled.load()));
}

} // namespace v3mac::market_interest
