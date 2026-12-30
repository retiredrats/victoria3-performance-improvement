#include "features.hpp"
#include "fixed.hpp"
#include "frozen_memo.hpp"
#include "goods_view.hpp"
#include "db_access.hpp"
#include "read.hpp"
#include "runtime.hpp"
#include "split.hpp"
#include "trade_memo.hpp"
#include <atomic>
#include <cstdlib>
#include <cstring>

// Every state that may trade tries all goods in both directions and keeps the best. For each of them
// the game walks through all treaties of the country to see whether one forbids it, and to predict the
// revenue it copies eight tables of goods in order to change one number in two of them. Then every
// state adds one unit of its best trade and the search starts again, until no state has capacity left:
// thousands of rounds in a late game with Victorian Century, although a unit changes the prices of
// only a few goods. What is known about the others is kept.
namespace v3mac::state_trades {
namespace {

using Update = void (*)(void* states);
using Prohibits = bool (*)(const void* country, const void* good);
using Revenue = void (*)(void* trade, const void* changes);
using Predict = std::int64_t (*)(const void* state, const void* good, std::uint8_t direction, const void* changes);

struct Trade { std::uint8_t bytes[0x48]; };  // SStateTrade: good, direction +8, state +0x28, 1 at +0x2c if it does not exist yet
using Evaluate = void (*)(void* trade, const void* changes);
using Least = Trade (*)(const void* state, const void* changes, int mode, void* random);
using Most = Trade (*)(const void* state, const void* changes, void* random);
using Reduce = int (*)(void* state, int units, void* changes, void* random);
using Execute = bool (*)(void* wish, void*, void*, void*, void*, void*, void*);

Update native_update;
Evaluate native_evaluate;
Least native_least;
Most native_most;
Reduce native_reduce;
Execute native_execute;
Prohibits native_prohibits;
Revenue native_revenue;
Predict predict;
const void* (*lookup_state)(const void* ref);
void (*allocate)(void* pool);

std::uint64_t shadow = 0;
bool count = false, modern = false;
thread_local std::uint64_t turn = 0;
Freeze freeze;  // treaties do not change while states choose their trades
FrozenMemo<15> memo;
std::atomic<std::uint64_t> hits, misses, viewed, copied, checked, mismatched, known, fresh, known_checked, known_mismatched;

Split split;  // whole updates in turn
std::atomic<bool> plain;  // this one is left to the game

bool check() { return shadow && !(++turn % shadow); }
void add(std::atomic<std::uint64_t>& counter) { if (count) counter.fetch_add(1, std::memory_order_relaxed); }

// The number of goods, learnt by letting the game allocate a pool.
std::int32_t goods() {
    thread_local std::int32_t number = 0;
    if (!number) {
        alignas(16) std::uint8_t pool[goods_view::kPool] = {};
        const void* allocator = at<const void*>(0x106c96b60);
        std::memcpy(pool + 0x18, &allocator, 8);
        allocate(pool);
        number = read<std::int32_t>(pool, 0x14);
    }
    return number;
}

// One memo for each state, found by its address. Claimed by whichever thread asks first.
constexpr std::size_t kStates = 4096;
struct Entry {
    std::atomic<const void*> state{nullptr};
    std::uint32_t period = 0;
    TradeMemo memo;
};
Entry* entries;
std::atomic<std::uint32_t> claimed;
GoodsSet shared[kMaxGoods];  // the goods that have a pop need in common with each good, itself included
bool ready = false;

struct Context {
    TradeMemo* memo = nullptr;
    const void* changes = nullptr;  // null: not the ones the memo has adopted
    TradeMemo* reducing = nullptr;
};
thread_local Context context;

// Before the first round: which goods depend on each other. False if the game's tables look different.
bool prepare() {
    const auto number = goods();
    const db_access::Goods all = db_access::goods();
    const void* needs = db_access::database(at<void*>(0x106c6cd90));  // CPopNeedDatabase
    if (number < 1 || number > kMaxGoods || !all.usable() || all.count() != number || !needs || read<std::int32_t>(needs, 0xf84) < number) return false;
    const auto* by_good = read<const std::uint8_t*>(needs, 0xf78);
    for (std::int32_t g = 0; g < number; ++g) {
        shared[g] = {};
        shared[g].add(static_cast<std::uint32_t>(g));
        const auto* list = read<const void* const*>(by_good, static_cast<std::size_t>(g) * 0x18);
        const auto count = read<std::int32_t>(by_good, static_cast<std::size_t>(g) * 0x18 + 0xc);
        for (std::int32_t n = 0; n < count; ++n) {
            const auto* wanted = read<const std::uint8_t*>(list[n], 0x30);
            for (std::int32_t i = 0, end = read<std::int32_t>(list[n], 0x3c); i < end; ++i) {
                const auto other = read<std::uint32_t>(read<const void*>(wanted, static_cast<std::size_t>(i) * 0x28 + 0x20), 8);
                if (other >= static_cast<std::uint32_t>(number)) return false;
                shared[g].add(other);
            }
        }
    }
    if (!entries) entries = new Entry[kStates];
    if (claimed.load(std::memory_order_relaxed) > kStates / 2) {  // states of a game played before
        for (std::size_t i = 0; i < kStates; ++i) entries[i].state.store(nullptr, std::memory_order_relaxed);
        claimed.store(0, std::memory_order_relaxed);
    }
    return true;
}

Entry* entry(const void* state, bool claim) {
    const auto hash = (reinterpret_cast<std::uintptr_t>(state) >> 4) * 0x9e3779b97f4a7c15u >> 40;
    for (std::size_t probe = 0; probe < 16; ++probe) {
        auto& e = entries[(hash + probe) % kStates];
        const void* owner = e.state.load(std::memory_order_acquire);
        if (owner == state) return &e;
        if (owner) continue;
        if (!claim) return nullptr;
        if (e.state.compare_exchange_strong(owner, state, std::memory_order_acq_rel)) {
            claimed.fetch_add(1, std::memory_order_relaxed);
            return &e;
        }
        if (owner == state) return &e;
    }
    return nullptr;
}

// The memo to use while the game looks through the trades of a state, or null.
TradeMemo* adopt(const void* state, const void* changes) {
    if (!ready || multiplayer()) return nullptr;
    const auto period = freeze.period();
    if (!period) return nullptr;
    TradeMemo* found = context.reducing;
    if (!found) {
        auto* e = entry(state, true);
        if (!e) return nullptr;
        if (e->period != period) {
            e->memo.start(goods(), modern);
            e->period = period;
        }
        found = &e->memo;
    }
    return found->refresh(changes, shared) ? found : nullptr;
}

void copy_out(const void* trade, Values& v) {
    std::memcpy(&v.number[0], static_cast<const std::uint8_t*>(trade) + 0x10, 24);
    std::memcpy(&v.number[3], static_cast<const std::uint8_t*>(trade) + 0x30, 24);
}
void copy_in(void* trade, const Values& v) {
    std::memcpy(static_cast<std::uint8_t*>(trade) + 0x10, &v.number[0], 24);
    std::memcpy(static_cast<std::uint8_t*>(trade) + 0x30, &v.number[3], 24);
}

void on_evaluate(void* trade, const void* changes) {
    const auto [memo, adopted, reducing] = context;
    if (!memo) return native_evaluate(trade, changes);
    const auto direction = read<std::uint8_t>(trade, 8);
    const auto created = read<std::uint32_t>(trade, 0x2c);
    const auto good = read<std::uint32_t>(read<const void*>(trade, 0), 8);
    if (direction > 1 || created > 1 || !memo->covers(good)) return native_evaluate(trade, changes);
    const auto kind = static_cast<std::int32_t>(created * 2 + direction);
    const bool own = adopted == changes;
    const Values* values = memo->find(kind, good);
    if (values && !own && !memo->holds(changes, good, shared)) values = nullptr;
    if (!values) {
        native_evaluate(trade, changes);
        add(fresh);
        if (own) {
            Values found;
            copy_out(trade, found);
            memo->put(kind, good, found);
        }
        return;
    }
    add(known);
    if (!check()) return copy_in(trade, *values);
    native_evaluate(trade, changes);
    known_checked.fetch_add(1, std::memory_order_relaxed);
    Values expected;
    copy_out(trade, expected);
    if (std::memcmp(&expected, values, sizeof(expected)) && known_mismatched.fetch_add(1, std::memory_order_relaxed) < 20)
        log("state_trades MISMATCH good %u kind %d own %d: desire native=%lld ours=%lld", good, kind, own, expected.number[2], values->number[2]);
}

// Lets the game search with the memo of the state at hand.
template<class Search>
Trade with_memo(const void* state, const void* changes, Search search) {
    const Context before = context;
    context.memo = adopt(state, changes);
    context.changes = changes;
    const Trade result = search();
    context = before;
    return result;
}

Trade on_least(const void* state, const void* changes, int mode, void* random) {
    return with_memo(state, changes, [&] { return native_least(state, changes, mode, random); });
}

Trade on_most(const void* state, const void* changes, void* random) {
    return with_memo(state, changes, [&] { return native_most(state, changes, random); });
}

// A state above its capacity drops its worst trade one unit at a time.
int on_reduce(void* state, int units, void* changes, void* random) {
    if (units < 2 || !ready || !freeze.period() || multiplayer()) return native_reduce(state, units, changes, random);
    thread_local TradeMemo memo;
    memo.start(goods(), modern);
    const Context before = context;
    context.reducing = &memo;
    const int result = native_reduce(state, units, changes, random);
    context = before;
    return result;
}

// Evaluates the two trades again, because the states before this one may have traded the same goods.
bool on_execute(void* wish, void* a, void* b, void* c, void* d, void* e, void* f) {
    const auto period = freeze.period();
    const Entry* found = ready && period && !multiplayer() ? entry(lookup_state(static_cast<const std::uint8_t*>(wish) + 8), false) : nullptr;
    if (!found || found->period != period) return native_execute(wish, a, b, c, d, e, f);
    const Context before = context;
    context.memo = const_cast<TradeMemo*>(&found->memo);
    context.changes = nullptr;
    const bool result = native_execute(wish, a, b, c, d, e, f);
    context = before;
    return result;
}

void on_update(void* states) {
    const auto ours = [&] {
        freeze.enter();
        ready = prepare();
        native_update(states);
        ready = false;
        freeze.leave();
    };
    if (!Split::on()) return ours();
    split.run(1, [&] { plain = true; native_update(states); plain = false; }, ours);
}

bool on_prohibits(const void* country, const void* good) {
    const auto period = freeze.period();
    if (!period || multiplayer()) return native_prohibits(country, good);
    bool hit;
    const bool result = memo.get(period, reinterpret_cast<std::uintptr_t>(country), reinterpret_cast<std::uintptr_t>(good), hit,
                                 [&] { return std::uint64_t{native_prohibits(country, good)}; }) != 0;
    add(hit ? hits : misses);
    if (!hit || !check()) return result;
    checked.fetch_add(1, std::memory_order_relaxed);
    const bool fresh = native_prohibits(country, good);
    if (fresh != result && mismatched.fetch_add(1, std::memory_order_relaxed) < 20)
        log("state_trades MISMATCH good %u forbidden: native=%d ours=%d", read<std::uint32_t>(good, 8), fresh, result);
    return fresh;
}

void on_revenue(void* trade, const void* changes) {
    const auto direction = read<std::uint8_t>(trade, 8);
    // Only a trade that does not exist yet needs changed tables.
    if (read<std::int32_t>(trade, 0x2c) != 1 || direction > 1 || plain.load(std::memory_order_relaxed) || multiplayer()) return native_revenue(trade, changes);
    const auto* good = read<const void*>(trade, 0);
    const auto index = read<std::uint32_t>(good, 8);
    const auto quantity = read<std::int64_t>(trade, 0x38);
    goods_view::View<8, 2> view(changes);
    if (!view.add(direction ? 0x50 : 0, index, quantity, goods()) || !view.add(direction ? 0x190 : 0x140, index, quantity, goods())) {
        add(copied);
        return native_revenue(trade, changes);
    }
    add(viewed);
    const std::int64_t unit = predict(lookup_state(static_cast<const std::uint8_t*>(trade) + 0x28), good, direction, view.data());
    const std::int64_t values[2] = {fixed::mul(quantity, unit), unit};  // +0x10, +0x18
    if (check()) {
        native_revenue(trade, changes);
        checked.fetch_add(1, std::memory_order_relaxed);
        if (std::memcmp(static_cast<const std::uint8_t*>(trade) + 0x10, values, sizeof(values)) && mismatched.fetch_add(1, std::memory_order_relaxed) < 20)
            log("state_trades MISMATCH good %u direction %d revenue: native=%lld ours=%lld", index, direction,
                read<std::int64_t>(trade, 0x10), values[0]);
        return;
    }
    std::memcpy(static_cast<std::uint8_t*>(trade) + 0x10, values, sizeof(values));
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    const auto* mode = std::getenv("V3PERF_MODERN");
    modern = mode && !std::strcmp(mode, "1");
    if (modern) log("modern: sparse state trade refresh");
    static void* targets[8];
    if (const char* every = std::getenv("V3PERF_SHADOW")) shadow = std::strtoull(every, nullptr, 10);
    count = counting() && !Split::on();
    const auto want = [&](const char* name, auto& out) { symbols.push_back({name, reinterpret_cast<void**>(&out)}); };
    db_access::want_goods(symbols);
    want("__ZNK7TPdxRefI6CStateE6LookupEv", lookup_state);
    want("__ZN10CGoodsPool15EnsureAllocatedEv", allocate);
    want("__ZN11NPrediction52PredictTradeRevenuePerUnitAfterTariffsAndSubventionsERK6CStateRK6CGoods15ETradeDirectionRK32SProductionAndConsumptionChanges", predict);
    auto hook = [&, i = 0](const char* name, auto* replacement, auto& native) mutable {
        symbols.push_back({name, &targets[i]});
        hooks.push_back({&targets[i++], reinterpret_cast<void*>(replacement), reinterpret_cast<void**>(&native)});
    };
    hook("__ZN13CStateManager17UpdateStateTradesEv", on_update, native_update);
    hook("__ZNK8CCountry33ProhibitsGoodTradeWithWorldMarketERK6CGoods", on_prohibits, native_prohibits);
    hook("__ZN11SStateTrade17CalcAndSetRevenueERK32SProductionAndConsumptionChanges", on_revenue, native_revenue);
    hook("__ZN11SStateTrade16CalcAndSetValuesERK32SProductionAndConsumptionChanges", on_evaluate, native_evaluate);
    hook("__ZNK6CState30CalcLeastDesirableCurrentTradeERK32SProductionAndConsumptionChanges24ELeastDesirableTradeCalcR12CCrudeRandom", on_least, native_least);
    hook("__ZNK6CState25CalcMostDesirableNewTradeERK32SProductionAndConsumptionChangesR12CCrudeRandom", on_most, native_most);
    hook("__ZN6CState27TryReduceTradeCapacityUsageEiR32SProductionAndConsumptionChangesR12CCrudeRandom", on_reduce, native_reduce);
    hook("__ZN19SStateDesiredTrades15TryExecuteTradeER10CGoodsPoolS1_S1_S1_S1_S1_", on_execute, native_execute);
}

void report() {
    split.report("state_trades");
    log("state_trades forbidden hits=%llu misses=%llu revenue viewed=%llu copied=%llu checked=%llu mismatched=%llu",
        hits.load(), misses.load(), viewed.load(), copied.load(), checked.load(), mismatched.load());
    log("state_trades values known=%llu calculated=%llu checked=%llu mismatched=%llu", known.load(), fresh.load(), known_checked.load(), known_mismatched.load());
}

} // namespace v3mac::state_trades
