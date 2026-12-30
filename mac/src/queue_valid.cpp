#include "features.hpp"
#include "queue_valid.hpp"
#include "read.hpp"
#include "runtime.hpp"
#include "split.hpp"
#include <atomic>
#include <cstdlib>
#include <cstring>

// After every order the game checks both construction queues of the country again. For each order it
// counts the valid ones of the same state and type, and for farms it walks through all queues twice.
// The check changes one flag at a time, so the counts can follow it.
namespace v3mac::queue_valid {
namespace {

using Pass = void (*)(void* country);
using Validate = std::uint32_t (*)(const void* order, int valid_levels, int limit, void* errors);
using CountValid = int (*)(const void* queue, const void* type, const void* state);
struct PerType { const void* type; std::int32_t* count; };
using Walk = int (*)(const void* state, const PerType* wanted);
Pass pass_target, native_pass;
Validate validate_target, native_validate;
CountValid count_target, native_count;
Walk walk_target, native_walk;
const void* (*lookup_country)(const std::uint32_t* ref);

constexpr std::int32_t kWorthwhile = 12;  // orders; below that the native loops are short

std::uint64_t shadow = 0;  // compare every Nth answer with the native result; 0 = never
std::atomic<std::uint64_t> passes, orders, refused, counted, walked, checked, mismatched;
std::atomic<std::int32_t> longest;
Split split;
bool indexed;

Queue first(const void* country) { return {static_cast<const char*>(country) + 0xb00}; }
Queue second(const void* country) { return {static_cast<const char*>(country) + 0xb68}; }

struct Check {  // the queues of one country being checked on this thread
    const void* country = nullptr;
    Queue queues[2]{};
    Counts own[2], all;
    bool all_ready = false, all_refused = false;
    std::vector<bool> seen;
    std::uint64_t turn = 0;

    bool begin(const void* c) {
        queues[0] = first(c), queues[1] = second(c);
        for (int i = 0; i < 2; ++i) {
            if (queues[i].size() < 0 || !queues[i].index_matches(seen)) return false;
            own[i].begin(static_cast<std::size_t>(queues[i].size()));
            own[i].add(queues[i]);
        }
        country = c;
        all_ready = all_refused = false;
        return true;
    }
    // Orders of this country and of those that build in it, as CBuildingManager::ForEachQueuedElement visits them.
    bool prepare_all() {
        if (all_ready || all_refused) return all_ready;
        const auto* ids = read<const std::uint32_t*>(country, 0x2d0);
        const std::int32_t count = read<std::int32_t>(country, 0x2dc);
        std::size_t total = static_cast<std::size_t>(queues[0].size() + queues[1].size());
        others.clear();
        for (std::int32_t i = 0; i < count; ++i) {
            const void* other = lookup_country(ids + i);
            bool twice = other == country;
            for (const void* known : others) twice |= known == other;
            if (twice) return all_refused = true, false;
            others.push_back(other);
            total += static_cast<std::size_t>(first(other).size() + second(other).size());
        }
        all.begin(total);
        for (const Queue& queue : queues) all.add(queue);
        for (const void* other : others) all.add(first(other)), all.add(second(other));
        return all_ready = true;
    }
    void changed(const Order& order, bool valid) {
        const std::int32_t delta = int{valid} - int{order.valid()};
        if (!delta) return;
        for (int i = 0; i < 2; ++i)
            if (queues[i].contains(order.at)) own[i].add(order.state(), order.type(), delta);
        if (all_ready) all.add(order.state(), order.type(), delta);
    }
    bool sampled() { return shadow && ++turn % shadow == 0; }

private:
    std::vector<const void*> others;
};
thread_local Check check;

void compare(const char* what, std::int32_t expected, std::int32_t ours) {
    checked.fetch_add(1, std::memory_order_relaxed);
    if (expected != ours && mismatched.fetch_add(1, std::memory_order_relaxed) < 20)
        log("queue_valid MISMATCH %s native=%d ours=%d", what, expected, ours);
}

void on_pass(void* country) {
    const std::int32_t size = first(country).size() + second(country).size();
    check.country = nullptr;  // a pass inside another one: the outer one goes on without the counts
    if (size < kWorthwhile || multiplayer()) return native_pass(country);
    const auto ours = [&] {
        if (!check.begin(country) && counting()) refused.fetch_add(1, std::memory_order_relaxed);
        native_pass(country);
        check.country = nullptr;
    };
    if (!counting()) return ours();
    passes.fetch_add(1, std::memory_order_relaxed);
    orders.fetch_add(static_cast<std::uint64_t>(size), std::memory_order_relaxed);
    if (size > longest.load(std::memory_order_relaxed)) longest.store(size, std::memory_order_relaxed);
    if (Split::on()) split.run(static_cast<std::uint64_t>(size), [&] { native_pass(country); }, ours);
    else ours();
}

std::uint32_t on_validate(const void* order, int valid_levels, int limit, void* errors) {
    const void* from = __builtin_return_address(0);
    const std::uint32_t result = native_validate(order, valid_levels, limit, errors);
    // Both loops of the pass store bit 0 as the new flag right after the call.
    if (check.country && (from == at(0x10047bd50) || from == at(0x10047b74c)))
        check.changed({static_cast<const char*>(order)}, result & 1);
    return result;
}

bool usable(const void* object, std::size_t slot) {  // validity, a virtual function
    return read<bool (*)(const void*)>(read<const void*>(object, 0), slot)(object);
}

int on_count(const void* queue, const void* type, const void* state) {
    if (!check.country || (queue != check.queues[0].at && queue != check.queues[1].at)) return native_count(queue, type, state);
    const auto id = read<std::uint32_t>(state, 8);
    const int count = usable(type, 0x38) && usable(state, 0x10) ? check.own[queue == check.queues[1].at].of(id, type) : 0;
    if (counting()) {
        counted.fetch_add(1, std::memory_order_relaxed);
        if (check.sampled()) compare("count", native_count(queue, type, state), count);
    }
    return count;
}

int on_walk(const void* state, const PerType* wanted) {
    if (!check.country || read<std::uint32_t>(state, 0xe68) != read<std::uint32_t>(check.country, 0x18) || !check.prepare_all())
        return native_walk(state, wanted);
    const std::int32_t count = check.all.of(read<std::uint32_t>(state, 8), wanted->type);
    if (counting()) {
        walked.fetch_add(1, std::memory_order_relaxed);
        if (check.sampled()) {
            std::int32_t expected = 0;
            const PerType copy{wanted->type, &expected};
            native_walk(state, &copy);
            compare("walk", expected, count);
        }
    }
    *wanted->count += count;
    return 0;  // not used by the only caller
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    // Both implementations wrap the same validation pass. Register exactly one.
    const auto* mode = std::getenv("V3PERF_QUEUE_INDEX");
    indexed = mode && !std::strcmp(mode, "1");
    if (indexed) return queue_index::collect(symbols, hooks);
    const char* every = std::getenv("V3PERF_SHADOW");
    shadow = every ? std::strtoull(every, nullptr, 10) : 0;
    const auto hook = [&](const char* name, auto& target, auto* replacement, auto& native) {
        symbols.push_back({name, reinterpret_cast<void**>(&target)});
        hooks.push_back({&target, reinterpret_cast<void*>(replacement), reinterpret_cast<void**>(&native)});
    };
    symbols.push_back({"__ZNK7TPdxRefI8CCountryE6LookupEv", reinterpret_cast<void**>(&lookup_country)});
    hook("__ZN8CCountry24FirstQueueValidationPassEv", pass_target, on_pass, native_pass);
    hook("__ZN12_GLOBAL__N_115ValidateElementERKN18CConstructionQueue8SElementEiiP11CErrorTable", validate_target, on_validate, native_validate);
    hook("__ZNK18CConstructionQueue16CountValidLevelsEPK13CBuildingTypeRK6CState", count_target, on_count, native_count);
    hook("__ZNK16CBuildingManager25ForEachQueuedElementConstIZNK6CState30CalcMaxPotentialOfBuildingTypeERK13CBuildingTypeNSt3__1"
         "8optionalIiEEP7CStringE3$_2EE14EForEachResultRKS1_OT_", walk_target, on_walk, native_walk);
}

void report() {
    if (indexed) return queue_index::report();
    log("queue_valid passes=%llu orders=%llu longest=%d refused=%llu counted=%llu walked=%llu checked=%llu mismatched=%llu", passes.load(),
        orders.load(), longest.load(), refused.load(), counted.load(), walked.load(), checked.load(), mismatched.load());
    split.report("queue_valid");
}

} // namespace v3mac::queue_valid
