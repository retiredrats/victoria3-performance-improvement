#include "substitution.hpp"
#include "features.hpp"
#include "runtime.hpp"
#include "split.hpp"
#include <atomic>
#include <cstdlib>
#include <cstring>

// To predict a price the game asks how much of the demand would move to other goods of the same need.
// Every state asks that for every good in both directions when it chooses its trades, so the copy of
// the table of supplies that each answer starts with costs more than the answer.
namespace v3mac::substitution {
namespace {

using Construct = void* (*)(void* weights, const void* good, const void* need, const void* change, const void* supply, const void* demand);
void* target;
Construct native;
std::uint64_t shadow = 0;
thread_local std::uint64_t turn = 0;
std::atomic<std::uint64_t> calls, declined, checked, mismatched;
Split split;
bool wide_needs;

std::int64_t cost(const void* good) {  // CGoods::GetCost
    const auto value = read<std::int16_t>(good, 0x34);
    return value < 1 ? fixed::kOne : value * fixed::kOne;
}

void* ours(void* weights, const void* good, const void* need, const void* change, const void* supply, const void* demand) {
    const auto reserve = *at<const std::int64_t*>(0x106dd6540);
    Weights result;
    const bool ok = wide_needs ? weigh<true>(result, good, need, change, supply, demand, reserve, cost)
                               : weigh(result, good, need, change, supply, demand, reserve, cost);
    if (!ok) {
        if (counting()) declined.fetch_add(1, std::memory_order_relaxed);
        return native(weights, good, need, change, supply, demand);
    }
    std::memcpy(weights, &result, sizeof(result));
    return weights;
}

void* on_construct(void* weights, const void* good, const void* need, const void* change, const void* supply, const void* demand) {
    if (multiplayer() || (shadow && mismatched.load(std::memory_order_relaxed))) return native(weights, good, need, change, supply, demand);
    if (!counting()) return ours(weights, good, need, change, supply, demand);
    calls.fetch_add(1, std::memory_order_relaxed);
    if (shadow && ++turn % shadow == 0) {
        ours(weights, good, need, change, supply, demand);
        alignas(Weights) std::uint8_t expected[sizeof(Weights)];
        native(expected, good, need, change, supply, demand);
        const auto samples = checked.fetch_add(1, std::memory_order_relaxed) + 1;
        if (std::memcmp(weights, expected, sizeof(expected))) {
            mismatched.fetch_add(1, std::memory_order_relaxed);
            std::memcpy(weights, expected, sizeof(expected));
            log("substitution MISMATCH good %u, %d goods in the need", read<std::uint32_t>(good, 8), read<std::int32_t>(need, 0x3c));
        } else if (wide_needs && !(samples & (samples - 1))) {
            // A short replay can finish before the next periodic report.
            log("substitution wide samples=%llu declined=%llu mismatched=%llu", samples, declined.load(), mismatched.load());
        }
        return weights;
    }
    if (!Split::on()) return ours(weights, good, need, change, supply, demand);
    split.run(static_cast<std::uint64_t>(read<std::int32_t>(need, 0x3c)), [&] { native(weights, good, need, change, supply, demand); },
              [&] { ours(weights, good, need, change, supply, demand); });
    return weights;
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    const char* mode = std::getenv("V3PERF_WIDE_NEEDS");
    wide_needs = mode && !std::strcmp(mode, "1");
    if (wide_needs) log("substitution wide needs enabled");
    if (const char* text = std::getenv("V3PERF_SHADOW")) shadow = std::strtoull(text, nullptr, 10);
    symbols.push_back({"__ZN35SGoodsSubstitutionPredictionWeightsC2ERK6CGoodsRK8CPopNeedRK10CGoodsPoolS8_S8_", &target});
    hooks.push_back({&target, reinterpret_cast<void*>(on_construct), reinterpret_cast<void**>(&native)});
}

void report() {
    log("substitution calls=%llu declined=%llu checked=%llu mismatched=%llu", calls.load(), declined.load(), checked.load(), mismatched.load());
    split.report("substitution");
}

} // namespace v3mac::substitution
