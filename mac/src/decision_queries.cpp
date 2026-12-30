#include "decision_queries.hpp"
#include "features.hpp"
#include "strait_ranges.hpp"
#include <cstring>
#include <atomic>
#include <cstdlib>

namespace v3mac::decisions {
namespace {

using Goal = void (*)(Ptr, Ptr, void*, void*);
using Approval = std::int32_t (*)(Ptr, Ptr, void*, bool);
using Formation = std::uint64_t (*)(Ptr);
using Check = std::uint64_t (*)(Ptr, void*);
using Wrapper = Ptr (*)(Ptr);
using Usage = bool (*)(Ptr, std::uint32_t);
Goal goal;
Approval approval;
Formation total;
Check validate;
Wrapper building, state;
Usage uses_land;

thread_local Window scoring, checking;
thread_local Table<std::int32_t, 9> laws;
thread_local Table<std::uint64_t, 6> formations;
thread_local Table<bool, 7> groups;
std::uint64_t shadow;
std::atomic<bool> disabled;
std::atomic<std::uint64_t> omitted;
struct Stats { std::atomic<std::uint64_t> hits, verified; };
Stats law_stats, formation_stats, land_stats, command_stats;

template<class Value, class Get>
Value verify(Stats& stats, Value actual, Get native) {
    if (!shadow || (stats.hits.fetch_add(1, std::memory_order_relaxed) + 1) % shadow) return actual;
    const Value expected = native();
    const auto n = stats.verified.fetch_add(1, std::memory_order_relaxed) + 1;
    if (expected != actual && !disabled.exchange(true)) log("decisions MISMATCH: restoring native queries");
    if (!(n & (n - 1))) report();
    return expected;
}

bool allowed() { return !disabled.load(std::memory_order_relaxed) && !multiplayer(); }

void on_goal(Ptr self, Ptr budget, void* commands, void* rng) {
    Window::Scope scope(scoring, allowed());
    goal(self, budget, commands, rng);
}

std::int32_t on_approval(Ptr group, Ptr law, void* text, bool mode) {
    const auto native = [&] { return approval(group, law, text, mode); };
    if (text || !law || !scoring.epoch() || !allowed()) return native();
    bool hit;
    const auto result = laws.get(scoring.epoch(), group, law, mode, hit, native);
    return hit && shadow ? verify(law_stats, result, native) : result;
}

std::uint64_t on_total(Ptr formation) {
    const auto native = [&] { return total(formation); };
    if (!scoring.epoch() || !allowed()) return native();
    bool hit;
    const auto result = formations.get(scoring.epoch(), formation, nullptr, 0, hit, native);
    return hit && shadow ? verify(formation_stats, result, native) : result;
}

// Always run the game's full command validation. On 1.15.3 these two
// particular wrapper lookups only populate the deferred CString callbacks of
// SetValidationAndErrorMessage, which are never invoked without an error table.
// Calls from any other site (including actual user feedback) pass through.
Ptr on_building(Ptr ref) {
    if (__builtin_return_address(0) != at(0x1004237bc) || !checking.epoch() || !allowed()) return building(ref);
    if (shadow) omitted.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
}
Ptr on_state(Ptr ref) {
    if (__builtin_return_address(0) != at(0x1004238a8) || !checking.epoch() || !allowed()) return state(ref);
    if (shadow) omitted.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
}

bool on_usage(Ptr group, std::uint32_t mode) {
    if (!checking.epoch() || !allowed()) return uses_land(group, mode);
    const auto native = [&] { return uses_land(group, mode); };
    bool hit;
    const auto value = groups.get(checking.epoch(), group, nullptr, mode, hit, native);
    return hit && shadow ? verify(land_stats, value, native) : value;
}

std::uint64_t on_check(Ptr command, void* errors) {
    const bool fast = !errors && allowed();
    Window::Scope scope(checking, fast);
    const auto answer = validate(command, errors);
    if (!shadow || !checking.epoch()) return answer;
    return verify(command_stats, answer, [&] {
        Window::Scope original(checking, false);
        Window::Scope unscored(scoring, false);
        return validate(command, errors);
    });
}

// Strait access commands trigger global hub route reconstruction. At this
// call site the game adds each route's runs one by one to a local set.
struct Set {
    Range* data;
    std::int32_t capacity, count;
    void* allocator;
};
static_assert(sizeof(Set) == 0x18);
using Combine = int (*)(Set&, const Set&);
using Insert = void (*)(Set&, int, const Range*, int);
Combine combine;
Insert insert;
Stats straits;

int on_combine(Set& to, const Set& from) {
    if (__builtin_return_address(0) != at(0x10098a0b4) || !allowed() ||
        &to == &from || from.data == to.data || from.count < 4 ||
        from.capacity < from.count || to.capacity < to.count)
        return combine(to, from);
    Union united;
    if (!united.merge(to.data, to.count, from.data, from.count)) return combine(to, from);
    if (shadow && !( (straits.hits.fetch_add(1, std::memory_order_relaxed) + 1) % shadow)) {
        const int expected = combine(to, from);
        const auto n = straits.verified.fetch_add(1, std::memory_order_relaxed) + 1;
        if ((expected != united.added || to.count != united.count ||
             std::memcmp(to.data, united.ranges, std::size_t(to.count) * sizeof(Range))) &&
            !disabled.exchange(true))
            log("decisions MISMATCH: strait ranges");
        if (!(n & (n - 1))) report();
        return expected;
    }
    // Let the game manage all allocation and growth.
    if (united.count > to.count)
        insert(to, to.count, united.ranges + to.count, united.count - to.count);
    std::memcpy(to.data, united.ranges, static_cast<std::size_t>(united.count) * sizeof(Range));
    to.count = united.count;
    return united.added;
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    static void* targets[8];
    std::size_t next = 0;
    if (const auto* text = std::getenv("V3PERF_SHADOW")) shadow = std::strtoull(text, nullptr, 10);
    const auto hook = [&](const char* name, auto replacement, auto& original) {
        auto& target = targets[next++];
        symbols.push_back({name, &target});
        hooks.push_back({&target, reinterpret_cast<void*>(replacement), reinterpret_cast<void**>(&original)});
    };
    symbols.push_back({"__ZN9CPdxArrayI14SProvinceRangeiE8InsertAtEiPKS0_i", reinterpret_cast<void**>(&insert)});
    hook("__ZN12CProvinceSet3AddERKS_", on_combine, combine);
    hook("__ZNK7CAIGoal22CheckForWantedCommandsERK20SAISpendingVariablesR9CPdxArrayI17CPdxScopedPtrImplI18CJominiCommandBaseLb0EEiER12CCrudeRandom", on_goal, goal);
    hook("__ZNK14CInterestGroup30CalcApprovalValueFromActiveLawEPK8CLawTypeP7CStringb", on_approval, approval);
    hook("__ZNK17CCountryFormation18CalcTotalNumStatesEv", on_total, total);
    hook("__ZNK25CQueueConstructionCommand10CheckValidEP11CErrorTable", on_check, validate);
    hook("__ZN19TDataWrapperManagerI17CDataBuildingTypePK13CBuildingTypeE6AccessERKS3_", on_building, building);
    hook("__ZN19TDataWrapperManagerI10CDataStateK7TPdxRefI6CStateEE6AccessERS4_", on_state, state);
    hook("__ZNK14CBuildingGroup18CheckLandUsageImplE14ELandUsageType", on_usage, uses_land);
}

void report() {
    if (!shadow) return;
    log("decisions law=%llu/%llu formation=%llu/%llu land=%llu/%llu commands=%llu/%llu omitted=%llu straits=%llu/%llu mismatched=%d",
        law_stats.hits.load(), law_stats.verified.load(), formation_stats.hits.load(), formation_stats.verified.load(),
        land_stats.hits.load(), land_stats.verified.load(), command_stats.hits.load(), command_stats.verified.load(),
        omitted.load(), straits.hits.load(), straits.verified.load(), int(disabled.load()));
}
} // namespace v3mac::decisions
