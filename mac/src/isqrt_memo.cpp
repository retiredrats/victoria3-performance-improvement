#include "features.hpp"
#include "isqrt_memo.hpp"
#include "read.hpp"
#include <atomic>
#include <cstdlib>

namespace v3mac::isqrt_memo {
namespace {

using Root = std::int64_t (*)(const void*);
Root target, native;
thread_local Cache cache;
thread_local std::uint64_t turn;
std::uint64_t shadow;
std::atomic<std::uint64_t> calls, hits, checked, mismatched;

std::int64_t on_root(const void* value) {
    if (multiplayer() || mismatched.load(std::memory_order_relaxed)) return native(value);
    const auto input = read<std::int64_t>(value, 0);
    bool hit;
    const auto result = cache.get(input, [&] { return native(value); }, hit);
    if (!counting()) return result;
    calls.fetch_add(1, std::memory_order_relaxed);
    if (!hit) return result;
    hits.fetch_add(1, std::memory_order_relaxed);
    if (!shadow || ++turn % shadow) return result;
    checked.fetch_add(1, std::memory_order_relaxed);
    const auto expected = native(value);
    if (expected != result && !mismatched.fetch_add(1, std::memory_order_relaxed))
        log("isqrt_memo MISMATCH: reverting to native");
    return expected;
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    if (const auto* every = std::getenv("V3PERF_SHADOW")) shadow = std::strtoull(every, nullptr, 10);
    symbols.push_back({"__ZN38unity_241fa476bb6f86ed6dc59a5f3a0965646isqrtBERK11fixed_int64", reinterpret_cast<void**>(&target)});
    hooks.push_back({&target, reinterpret_cast<void*>(on_root), reinterpret_cast<void**>(&native)});
}

void report() {
    log("isqrt_memo calls=%llu hits=%llu checked=%llu mismatched=%llu",
        calls.load(), hits.load(), checked.load(), mismatched.load());
}
} // namespace v3mac::isqrt_memo
