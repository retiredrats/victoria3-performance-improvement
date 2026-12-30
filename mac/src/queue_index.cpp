// Victoria 3 macOS Steam 1.15.3 Apple Silicon, 95a042d0b2.
// One index lifetime per CCountry::FirstQueueValidationPass, including both
// domestic queues and investors. Native validation decides every entry's fate.
#include "queue_index.hpp"
#include "features.hpp"
#include <atomic>
#include <cstring>
#include <cstdlib>
#include <memory>
#include <new>
#include <time.h>

namespace v3mac::queue_index {
namespace {
using Bytes = const unsigned char *;
static std::atomic_bool enabled{false};
static std::uint64_t shadow;
static thread_local std::uint64_t turn;
static bool sample() { return shadow && ++turn % shadow == 0; }
static constexpr int minimum = 8;
struct Totals {
    std::atomic<uint64_t> passes{}, items{}, large{}, calls{}, reads{}, foreign{}, caps{},
        triggers{}, rebuilds{}, flips{}, verified{}, misses{}, elapsed{}, maxlen{};
} totals;
static inline uint64_t now() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static void fail(const char *operation) {
    if (enabled.exchange(false))
        log("queue_index MISMATCH %s; native fallback", operation);
}
static bool local() { return !multiplayer(); }
using Pass = void (*)(Bytes);
using Check = uint32_t (*)(Bytes, int, int, void *);
using Count = uint32_t (*)(Bytes, Bytes, Bytes);
using Lookup = Bytes (*)(const uint32_t *);
struct Query {
    Bytes type;
    uint32_t *counter;
};
using Accumulate = int (*)(Bytes, Query *);
using Maximum = Potential (*)(Bytes, Bytes, uint64_t, void *);
using Trigger = void (*)(Bytes, Bytes, Bytes, int, int, uint64_t *, void *);
static Pass originalPass;
static Check originalCheck;
static Count originalCount, originalInvestor;
static Accumulate originalAll;
static Maximum originalMax;
static Trigger originalTrigger;
static Lookup country;
struct Memo {
    Bytes type, state;
    uint64_t epoch, input, output, identity[3];
};
struct Context {
    MultiOwnerCountIndex owners;
    QueueCountIndex queues;
    ForeignBucketIndex investors;
    PotentialCache<2048> potentials;
    Memo validation[2048]{};
    uint64_t epoch = 1, validity = 1;
    uint32_t count = 0, all = 0, foreign = 0, caps = 0, triggers = 0, rebuilds = 0, flips = 0,
             verified = 0, misses = 0;
    void invalidate() {
        ++epoch;
        ++validity;
    }
};
static thread_local std::unique_ptr<Context> slot;
static thread_local Context *current;
static thread_local bool nested;
static inline Context *ctx() {
    return current && enabled.load(std::memory_order_relaxed) && local() ? current : nullptr;
}
// Validate the caller in addition to the UUID and target symbol.
#define SITE (reinterpret_cast<uintptr_t>(__builtin_return_address(0)) - uintptr_t(at(0x100000000)))
static void pass(Bytes owner) {
    if (!enabled.load(std::memory_order_relaxed) || !owner || !local())
        return originalPass(owner);
    if (nested) return originalPass(owner);
    if (current) {
        auto *old = current;
        current = nullptr;
        nested = true;
        originalPass(owner);
        nested = false;
        old->invalidate();
        current = old;
        return;
    }
    const int govt = load_pod<int>(owner + 0xb5c);
    const int priv = load_pod<int>(owner + 0xbc4);
    const int64_t n = int64_t(govt) + priv;
    const int f = load_pod<int>(owner + 0x2dc);
    if (govt < 0 || priv < 0 || f < 0 || (n == 0 && f == 0))
        return originalPass(owner);
    ++totals.passes;
    totals.items += n;
    auto m = totals.maxlen.load();
    while (uint64_t(n) > m && !totals.maxlen.compare_exchange_weak(m, n)) {
    }
    if (n < minimum && f <= 0)
        return originalPass(owner);
    if (!slot)
        slot.reset(new (std::nothrow) Context{});
    if (!slot)
        return originalPass(owner);
    auto &c = *slot;
    c.invalidate();
    c.count = c.all = c.foreign = c.caps = c.triggers = c.rebuilds = c.flips = c.verified =
        c.misses = 0;
    auto t = now();
    current = &c;
    originalPass(owner);
    current = nullptr;
    totals.elapsed += now() - t;
    ++totals.large;
    totals.calls += c.count;
    totals.reads += c.all;
    totals.foreign += c.foreign;
    totals.caps += c.caps;
    totals.triggers += c.triggers;
    totals.rebuilds += c.rebuilds;
    totals.flips += c.flips;
    totals.verified += c.verified;
    totals.misses += c.misses;
}
static uint32_t check(Bytes entry, int queued, int left, void *tooltip) {
    auto *c = ctx();
    if (!c || !entry)
        return originalCheck(entry, queued, left, tooltip);
    auto site = SITE;
    auto was = load_pod<uint8_t>(entry + 0x40);
    auto result = originalCheck(entry, queued, left, tooltip);
    if (site != 0x47bd50 && site != 0x47b74c) {
        c->invalidate();
        return result;
    }
    bool active = result & 1;
    if (active != was) {
        ++c->flips;
        ++c->validity;
        // The caller writes the returned bit immediately after ValidateElement.
        if (!c->queues.apply_entry_flip(c->epoch, c->epoch, entry, active) ||
            !c->owners.apply_entry_flip(c->epoch, c->epoch, entry, active))
            c->invalidate();
    }
    return result;
}
static uint32_t count(Bytes queue, Bytes type, Bytes state) {
    auto *c = ctx();
    if (!c || !queue || !type || !state || SITE != 0x47bd3c)
        return originalCount(queue, type, state);
    uint32_t value = 0;
    bool built = false;
    if (!countQueue(queue, type, state, c->epoch, c->epoch, c->queues, value, built)) {
        ++c->misses;
        return originalCount(queue, type, state);
    }
    ++c->count;
    c->rebuilds += built;
    if (!sample())
        return value;
    auto native = originalCount(queue, type, state);
    ++c->verified;
    if (native != value)
        fail("queue");
    return native;
}
static uint32_t investor(Bytes owner, Bytes type, Bytes state) {
    auto *c = ctx();
    if (!c || !owner || !type || !state || SITE != 0x47b738)
        return originalInvestor(owner, type, state);
    uint32_t value = 0, built = 0;
    bool f = false;
    if (!countInvestor(owner, type, state, c->epoch, c->epoch, c->validity, c->queues, c->investors,
                       country, value, built, f)) {
        ++c->misses;
        return originalInvestor(owner, type, state);
    }
    ++c->foreign;
    c->rebuilds += built + f;
    if (!sample())
        return value;
    auto native = originalInvestor(owner, type, state);
    ++c->verified;
    if (native != value)
        fail("investment");
    return native;
}
// Apple Clang emits a separate visitor for the all-investor sum. Keep the
// game's eligibility decisions and fixed-point arithmetic on either side.
static int all(Bytes state, Query *q) {
    auto *c = ctx();
    if (!c || !state || !q || !q->type || !q->counter || SITE != 0x84bb8c)
        return originalAll(state, q);
    auto ownerId = load_pod<uint32_t>(state + 0xe68);
    Bytes owner = country(&ownerId);
    bool built = false;
    if (!owner || !c->owners.ensure_owner(c->epoch, c->epoch, owner, country, built)) {
        ++c->misses;
        return originalAll(state, q);
    }
    ++c->all;
    c->rebuilds += built;
    auto value =
        *q->counter + c->owners.lookup_count(owner, load_pod<uint32_t>(state + 8), q->type);
    if (!sample()) {
        *q->counter = value;
        return 0;
    }
    const int result = originalAll(state, q);
    ++c->verified;
    if (*q->counter != value)
        fail("aggregate");
    return result;
}
// ARM64 returns this 16-byte value by value, unlike the Win64 output pointer.
static Potential maximum(Bytes state, Bytes type, uint64_t flags, void *tooltip) {
    auto *c = ctx();
    if (!c || !state || !type || tooltip || SITE != 0x48d210)
        return originalMax(state, type, flags, tooltip);
    const auto epoch = c->validity;
    Potential v{};
    bool hit = c->potentials.lookup(epoch, state, type, flags, v);
    if (hit) {
        ++c->caps;
        if (!sample())
            return v;
    }
    auto value = originalMax(state, type, flags, tooltip);
    if (hit) {
        ++c->verified;
        if (memcmp(&value, &v, sizeof v))
            fail("potential");
    }
    if (epoch == c->validity)
        c->potentials.store(epoch, state, type, flags, value);
    return value;
}
static void trigger(Bytes type, Bytes identity, Bytes state, int levels, int kind, uint64_t *err,
                    void *tooltip) {
    auto *c = ctx();
    if (!c || !type || !state || !identity || !err || tooltip || levels != 1 || kind != 1 ||
        SITE != 0x47c710)
        return originalTrigger(type, identity, state, levels, kind, err, tooltip);
    uint64_t input = load_pod<uint64_t>(err);
    auto &m = c->validation[mix_u64x3(uintptr_t(type), uintptr_t(state), input) & 2047];
    uint64_t ep = c->validity;
    bool hit = m.epoch == ep && m.type == type && m.state == state && m.input == input &&
               !memcmp(m.identity, identity, sizeof m.identity);
    uint64_t expected = m.output;
    if (hit) {
        ++c->triggers;
        if (!sample()) {
            store_pod(err, expected);
            return;
        }
    }
    originalTrigger(type, identity, state, levels, kind, err, tooltip);
    auto value = load_pod<uint64_t>(err);
    if (hit) {
        ++c->verified;
        if (expected != value)
            fail("trigger");
    }
    if (ep == c->validity) {
        m.epoch = ep;
        m.state = state;
        m.type = type;
        m.input = input;
        m.output = value;
        memcpy(m.identity, identity, sizeof m.identity);
    }
}

#undef SITE
} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    if (const auto* every = std::getenv("V3PERF_SHADOW")) shadow = std::strtoull(every, nullptr, 10);
    static void* targets[7];
    std::size_t next = 0;
    const auto hook = [&](const char* name, auto* replacement, auto& native) {
        auto& target = targets[next++];
        symbols.push_back({name, &target});
        hooks.push_back({&target, reinterpret_cast<void*>(replacement), reinterpret_cast<void**>(&native)});
    };
    symbols.push_back({"__ZNK7TPdxRefI8CCountryE6LookupEv", reinterpret_cast<void**>(&country)});
    hook("__ZN8CCountry24FirstQueueValidationPassEv", pass, originalPass);
    hook("__ZN12_GLOBAL__N_115ValidateElementERKN18CConstructionQueue8SElementEiiP11CErrorTable", check, originalCheck);
    hook("__ZNK18CConstructionQueue16CountValidLevelsEPK13CBuildingTypeRK6CState", count, originalCount);
    hook("__ZN18NConstructionQueue16CountValidLevelsERK8CCountryPK13CBuildingTypeRK6CState", investor, originalInvestor);
    hook("__ZNK16CBuildingManager25ForEachQueuedElementConstIZNK6CState30CalcMaxPotentialOfBuildingTypeERK13CBuildingTypeNSt3__18optionalIiEEP7CStringE3$_2EE14EForEachResultRKS1_OT_", all, originalAll);
    hook("__ZNK6CState30CalcMaxPotentialOfBuildingTypeERK13CBuildingTypeNSt3__18optionalIiEEP7CString", maximum, originalMax);
    hook("__ZNK13CBuildingType15CanBuildTriggerERK26CBuildingOwnershipIdentityPK6CStatei25ECanBuildTriggerCheckTypeR18SCommandValidationP11CErrorTable", trigger, originalTrigger);
    enabled.store(true);
    log("queue_index selected shadow=%llu", shadow);
}

void report() {
    auto n = [](auto &v) { return (unsigned long long)v.load(); };
    log("queue_index on=%u passes=%llu items=%llu peak=%llu indexed=%llu single=%llu investors=%llu "
        "all=%llu caps=%llu triggers=%llu builds=%llu flips=%llu checked=%llu fallback=%llu "
        "worker_us=%llu",
        unsigned(enabled.load()), n(totals.passes), n(totals.items), n(totals.maxlen),
        n(totals.large), n(totals.calls), n(totals.foreign), n(totals.reads), n(totals.caps),
        n(totals.triggers), n(totals.rebuilds), n(totals.flips), n(totals.verified),
        n(totals.misses), n(totals.elapsed) / 1000);
}

} // namespace v3mac::queue_index
