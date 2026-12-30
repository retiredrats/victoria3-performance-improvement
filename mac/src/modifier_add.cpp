#include "db_access.hpp"
#include "features.hpp"
#include "modifier_table.hpp"
#include "runtime.hpp"
#include "split.hpp"
#include <atomic>
#include <cstdlib>
#include <cstring>

// Whenever something that gives modifiers changes, everything that has them, from characters to
// countries, clears its table and adds up its sources again.
namespace v3mac::modifier_add {
namespace {

using Add = std::int32_t (*)(ModifierMap& to, std::uint64_t wanted, const ModifierMap& from, std::int64_t factor);
using Clear = void (*)(void* modifier);
void *add_at, *clear_at;
Add native_add;
Clear native_clear;
void (*rehash)(ModifierMap& map, int power);

struct Applied { std::int64_t factor; std::int32_t* count; };
struct Entry { const Applied* applied; const std::int64_t* value; };
struct Emplaced { ModifierSlot* slot; std::uint64_t is_new; };
Emplaced (*emplace)(ModifierMap& map, std::uint32_t hash, const std::uint16_t* type, const Entry* const* entry);

std::uint64_t shadow = 0;
thread_local std::uint64_t turn = 0;
std::atomic<std::uint64_t> calls, declined, clears, checked, mismatched;
Split split, split_clear;
bool modern;

bool ours(ModifierMap& to, std::uint64_t wanted, const ModifierMap& from, std::int64_t factor, std::int32_t& applied) {
    if (!factor || (modern && !from.count && !multiplayer())) return applied = 0, true;
    const void* types = db_access::database(at<void*>(0x106c6c280));  // CModifierTypeDefinitionDatabase
    if (!types || read<std::uint32_t>(types, 0xf30) || &to == &from) return false;
    const auto count = read<std::int32_t>(types, 0xfdc);
    if (count != read<std::int32_t>(types, 0xbc)) return false;
    const auto insert = [](ModifierMap& map, const ModifierKey& key, const std::int64_t& value,
                           std::int64_t by, std::int32_t& done) {
        const Applied with{by, &done};
        const Entry entry{&with, &value};
        const Entry* const lazy = &entry;
        return emplace(map, key.hash, &key.type, &lazy).slot;
    };
    const auto* categories = read<const std::uint64_t*>(types, 0xfd0);
    applied = modern ? add_modifiers<true>(to, from, factor, wanted, categories, count, rehash, insert)
                     : add_modifiers(to, from, factor, wanted, categories, count, rehash, insert);
    return true;
}

struct Allocator {
    virtual ~Allocator();
    virtual void* allocate(std::size_t bytes, std::size_t alignment) = 0;
    virtual void release(void* pointer) = 0;
};

std::size_t size_of(const ModifierMap& map) { return static_cast<std::size_t>(map.mask) + 2 + map.longest; }
bool same(const ModifierMap& a, const ModifierMap& b) {
    if (a.count != b.count || a.mask != b.mask || a.longest != b.longest) return false;
    for (std::size_t i = 0; i < size_of(a); ++i) {
        const auto &x = a.slots[i], &y = b.slots[i];
        if (x.distance != y.distance || (x.distance && i + 1 < size_of(a) && (x.hash != y.hash || x.type != y.type || x.value != y.value))) return false;
    }
    return true;
}

std::int32_t on_add(ModifierMap& to, std::uint64_t wanted, const ModifierMap& from, std::int64_t factor) {
    std::int32_t applied;
    if (!counting()) [[likely]] return ours(to, wanted, from, factor, applied) ? applied : native_add(to, wanted, from, factor);
    calls.fetch_add(1, std::memory_order_relaxed);
    const auto replacement = [&] {
        if (ours(to, wanted, from, factor, applied)) return;
        declined.fetch_add(1, std::memory_order_relaxed);
        applied = native_add(to, wanted, from, factor);
    };
    if (Split::on()) {
        split.run(static_cast<std::uint64_t>(std::max(from.count, 0)), [&] { applied = native_add(to, wanted, from, factor); }, replacement);
        return applied;
    }
    if (!shadow || ++turn % shadow || &to == &from) return replacement(), applied;
    ModifierMap copy = to;
    auto* const allocator = static_cast<Allocator*>(to.allocator);
    const auto* const shared = at<const void*>(0x106c5c918);  // the slots of every empty table
    if (to.slots != shared) {
        copy.slots = static_cast<ModifierSlot*>(allocator->allocate(size_of(to) * sizeof(ModifierSlot), 8));
        std::memcpy(static_cast<void*>(copy.slots), to.slots, size_of(to) * sizeof(ModifierSlot));
    }
    const auto expected = native_add(copy, wanted, from, factor);
    replacement();
    checked.fetch_add(1, std::memory_order_relaxed);
    if ((expected != applied || !same(copy, to)) && mismatched.fetch_add(1, std::memory_order_relaxed) < 20)
        log("modifier_add MISMATCH native=%d ours=%d count %d/%d mask %d/%d", expected, applied, copy.count, to.count, copy.mask, to.mask);
    if (copy.slots != shared) allocator->release(copy.slots);
    return applied;
}

void on_clear(void* modifier) {
    auto& map = *reinterpret_cast<ModifierMap*>(static_cast<std::uint8_t*>(modifier) + 0x10);
    const auto replacement = [&] {
        if (modern && !multiplayer()) map.clear_groups();
        else map.clear();
        native_clear(modifier);  // the rest of it
    };
    if (counting()) [[unlikely]] {
        clears.fetch_add(1, std::memory_order_relaxed);
        if (Split::on()) return split_clear.run(static_cast<std::uint64_t>(map.mask) + 1, [&] { native_clear(modifier); }, replacement);
    }
    replacement();
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    const auto* mode = std::getenv("V3PERF_MODERN");
    modern = mode && !std::strcmp(mode, "1");
    if (modern) log("modern: grouped modifier updates");
    if (const char* text = std::getenv("V3PERF_SHADOW")) shadow = std::strtoull(text, nullptr, 10);
    db_access::want_goods(symbols);
#define V3_TABLE "__ZN22CPdxRobinHoodTableBaseI18CPdxRobinHoodTableIN12NPdxMapEntry9SMapEntryIN15NJominiModifier13EModifierTypeE11CFixedPointEENS1_12SEntryHasherI8SPdxHashIS4_vES6_EENS1_12SEntryEqualsINSt3__18equal_toIS4_EES6_EEEN18NPdxRobinHoodTable6SEntryES6_SA_SF_E"
    symbols.push_back({V3_TABLE "6RehashEi", reinterpret_cast<void**>(&rehash)});
    symbols.push_back({V3_TABLE "15EmplaceWithHashIRKS4_JNS1_19SMapLazyEntryCreateIZN37CJominiAssociativeArithmeticContainerIS4_S5_L49EJominiAssociativeArithmeticContainerZeroHandling0EE5ApplyI16CPdxUnorderedMapIS4_S5_S9_SE_EZNS3_13CModifierData29AddAllEntriesWithCustomFilterIZNSU_21AddAllEntriesWithMaskE25CSimpleBitMaskWithDefaultINS3_17EModifierCategoryELSX_18446744073709551615EERKSU_S5_E3$_0EEiS10_S5_OT_EUlS5_S5_E_S11_EEvRKS12_OT0_OT1_EUlvE_EEEEENSH_14SEmplaceResultINSH_9CIteratorINSI_IS6_EEEEEEiS13_DpOT0_", reinterpret_cast<void**>(&emplace)});
#undef V3_TABLE
    symbols.push_back({"__ZN15NJominiModifier13CModifierData21AddAllEntriesWithMaskE25CSimpleBitMaskWithDefaultINS_17EModifierCategoryELS2_18446744073709551615EERKS0_11CFixedPoint", &add_at});
    symbols.push_back({"__ZN15NJominiModifier15CObjectModifier5ClearEv", &clear_at});
    hooks.push_back({&add_at, reinterpret_cast<void*>(on_add), reinterpret_cast<void**>(&native_add)});
    hooks.push_back({&clear_at, reinterpret_cast<void*>(on_clear), reinterpret_cast<void**>(&native_clear)});
}

void report() {
    log("modifier_add calls=%llu declined=%llu clears=%llu checked=%llu mismatched=%llu", calls.load(), declined.load(), clears.load(), checked.load(),
        mismatched.load());
    split.report("modifier_add");
    split_clear.report("modifier_add.clear");
}

} // namespace v3mac::modifier_add
