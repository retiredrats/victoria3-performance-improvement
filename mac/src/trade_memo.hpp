#pragma once
#include "read.hpp"
#include <arm_neon.h>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>

// What SStateTrade::CalcAndSetValues last found for every good a state may trade. Within one weekly
// update the outcome depends only on SProductionAndConsumptionChanges: on the numbers of that good in
// all eight tables, and on the change of supply of the goods that satisfy the same pop needs. From one
// round to the next only a few of those numbers change.
namespace v3mac::state_trades {

constexpr std::int32_t kMaxGoods = 128;
constexpr std::int32_t kPools = 8;    // of SProductionAndConsumptionChanges, 0x50 bytes each
constexpr std::int32_t kKinds = 4;    // import or export, of a trade that exists or of a new one

struct GoodsSet {
    std::uint64_t word[2]{};
    bool has(std::uint32_t good) const { return word[good / 64] >> (good & 63) & 1; }
    void add(std::uint32_t good) { word[good / 64] |= std::uint64_t{1} << (good & 63); }
    void add(const GoodsSet& other) { word[0] |= other.word[0], word[1] |= other.word[1]; }
    void drop(const GoodsSet& other) { word[0] &= ~other.word[0], word[1] &= ~other.word[1]; }
    void clear() { word[0] = word[1] = 0; }
    template<class Visit>
    bool all(Visit visit) const {
        for (std::uint32_t w = 0; w < 2; ++w)
            for (auto bits = word[w]; bits; bits &= bits - 1)
                if (!visit(w * 64 + static_cast<std::uint32_t>(__builtin_ctzll(bits)))) return false;
        return true;
    }
};

struct Values { std::int64_t number[6]; };  // of SStateTrade: +0x10, +0x18, +0x20, +0x30, +0x38, +0x40

class TradeMemo {
    std::int32_t goods_ = 0;
    std::unique_ptr<std::int64_t[]> seen_;  // the tables of the last refresh(), zero where a pool has no number
    std::unique_ptr<Values[]> values_;
    GoodsSet known_[kKinds];
    GoodsSet present_[kPools]{};
    bool sparse_ = false;

    // A round typically changes a few products, even in larger modern markets.
    // A cleared bit can leave a stale nonzero array element, so visit the union
    // of the old and new masks and explicitly clear goods that disappeared.
    void update(const void* changes, int p, GoodsSet& changed) {
        const auto* table = pool(changes, p);
        auto* seen = &seen_[p * goods_];
        if (!sparse_) return take(table, seen, changed);
        GoodsSet current;
        if (read<std::int32_t>(table, 0x14)) {
            current.word[0] = read<std::uint64_t>(table, 0x20);
            if (goods_ < 64) current.word[0] &= (std::uint64_t{1} << goods_) - 1;
            if (goods_ > 64) {
                current.word[1] = read<std::uint64_t>(table, 0x28);
                if (goods_ < 128) current.word[1] &= (std::uint64_t{1} << (goods_ - 64)) - 1;
            }
        }
        auto visit = present_[p];
        present_[p] = current;
        visit.add(current);
        if (!(visit.word[0] | visit.word[1])) return;
        if ((std::popcount(visit.word[0]) + std::popcount(visit.word[1])) * 4 > goods_)
            return take(table, seen, changed);
        const auto* amounts = read<const std::int64_t*>(table, 8);
        visit.all([&](std::uint32_t i) {
            const auto now = current.has(i) ? amounts[i] : 0;
            if (now != seen[i]) {
                changed.add(i);
                seen[i] = now;
            }
            return true;
        });
    }

    static std::int64_t number(const void* pool, std::uint32_t good) {  // CGoodsPool::Get
        return read<std::uint64_t>(pool, 0x20 + good / 64 * 8) >> (good & 63) & 1 ? read<const std::int64_t*>(pool, 8)[good] : 0;
    }
    static const std::uint8_t* pool(const void* changes, std::int32_t i) { return static_cast<const std::uint8_t*>(changes) + i * 0x50; }

    // Takes over one table and adds the goods whose number is a different one now.
    void take(const void* pool, std::int64_t* seen, GoodsSet& changed) const {
        const auto* amounts = read<const std::int64_t*>(pool, 8);
        const bool empty = !read<std::int32_t>(pool, 0x14);
        const uint64x2_t two = {1, 2};
        std::int32_t i = 0;
        for (; i + 2 <= goods_; i += 2) {
            const auto bits = read<std::uint64_t>(pool, 0x20 + static_cast<std::size_t>(i / 64) * 8);
            const auto now = empty ? vdupq_n_s64(0) : vandq_s64(vld1q_s64(amounts + i), vreinterpretq_s64_u64(vtstq_u64(vdupq_n_u64(bits >> (i & 63)), two)));
            const auto same = vceqq_s64(now, vld1q_s64(seen + i));
            changed.word[i / 64] |= vaddvq_u64(vbicq_u64(two, same)) << (i & 63);
            vst1q_s64(seen + i, now);
        }
        if (i < goods_) {
            const auto now = empty ? 0 : number(pool, static_cast<std::uint32_t>(i));
            if (now != seen[i]) changed.add(static_cast<std::uint32_t>(i));
            seen[i] = now;
        }
    }

public:
    // Forgets everything.
    void start(std::int32_t goods, bool sparse = false) {
        if (goods != goods_ || sparse != sparse_) {
            sparse_ = sparse;
            for (auto& mask : present_) mask.clear();
            seen_ = std::make_unique<std::int64_t[]>(static_cast<std::size_t>(goods * kPools));
            values_ = std::make_unique<Values[]>(static_cast<std::size_t>(goods * kKinds));
            goods_ = goods;
        }
        for (auto& set : known_) set.clear();
    }

    // Adopts the changes and forgets what depends on the numbers that differ from the last ones.
    // `shared[g]` are the goods that have a pop need in common with g. False if a table has another size.
    bool refresh(const void* changes, const GoodsSet* shared) {
        for (std::int32_t p = 0; p < kPools; ++p)
            if (const auto size = read<std::int32_t>(pool(changes, p), 0x14); size && size != goods_) return false;
        GoodsSet stale;
        update(changes, 0, stale);
        const GoodsSet supplied = stale;
        supplied.all([&](std::uint32_t good) { stale.add(shared[good]); return true; });
        for (std::int32_t p = 1; p < kPools; ++p) update(changes, p, stale);
        for (auto& set : known_) set.drop(stale);
        return true;
    }

    // Whether what is known about this good also holds for these changes.
    bool holds(const void* changes, std::uint32_t good, const GoodsSet* shared) const {
        for (std::int32_t p = 0; p < kPools; ++p) {
            const auto* table = pool(changes, p);
            if (const auto size = read<std::int32_t>(table, 0x14); size && size != goods_) return false;
            if (number(table, good) != seen_[static_cast<std::size_t>(p * goods_) + good]) return false;
        }
        return shared[good].all([&](std::uint32_t other) { return number(pool(changes, 0), other) == seen_[other]; });
    }

    bool covers(std::uint32_t good) const { return good < static_cast<std::uint32_t>(goods_); }
    const Values* find(std::int32_t kind, std::uint32_t good) const {
        return known_[kind].has(good) ? &values_[static_cast<std::size_t>(kind * goods_) + good] : nullptr;
    }
    void put(std::int32_t kind, std::uint32_t good, const Values& values) {
        values_[static_cast<std::size_t>(kind * goods_) + good] = values;
        known_[kind].add(good);
    }
};

} // namespace v3mac::state_trades
