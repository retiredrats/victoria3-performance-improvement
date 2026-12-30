#pragma once
#include <array>
#include <cstdint>

namespace v3mac::market_interest {

using Ptr = const void*;

// The same market occurs on several routes and for several goods. Keys are
// addresses only within one state's read-only pricing pass, never across ticks.
class Queries {
    struct Answer {
        Ptr country, market;
        std::uint64_t stamp;
        bool result;
    };
    std::array<Answer, 256> slots_{};
    Ptr manager_ = nullptr, country_ = nullptr, market_ = nullptr, tier_ = nullptr;
    unsigned depth_ = 0;
    std::uint64_t stamp_ = 0;

    void invalidate() {
        if (++stamp_ == 0) slots_.fill({}), ++stamp_;
        manager_ = nullptr;
    }

public:
    struct Pass {
        Queries& q;
        explicit Pass(Queries& queries) : q(queries) { ++q.depth_; q.invalidate(); }
        ~Pass() { --q.depth_; if (q.depth_) q.invalidate(); }
        Pass(const Pass&) = delete;
        Pass& operator=(const Pass&) = delete;
    };

    bool active() const { return depth_ == 1; }

    template<class Lookup>
    bool interested(Ptr country, Ptr market, bool& hit, Lookup lookup) {
        hit = false;
        if (!active() || !country || !market) return lookup();
        const auto key = (std::uintptr_t(country) * 0x9e3779b97f4a7c15ULL ^ std::uintptr_t(market));
        auto& slot = slots_[(key * 0xd6e8feb86659fd93ULL) >> 56];
        if (slot.stamp == stamp_ && slot.country == country && slot.market == market) {
            hit = true;
            return slot.result;
        }
        const auto before = stamp_;
        const bool result = lookup();
        if (stamp_ == before) slot = {country, market, stamp_, result};
        return result;
    }

    template<class Lookup>
    Ptr tier(Ptr manager, Ptr country, Ptr market, bool& hit, Lookup lookup) {
        hit = false;
        if (!active() || !manager || !country || !market) return lookup();
        if (manager_ == manager && country_ == country && market_ == market) {
            hit = true;
            return tier_;
        }
        const auto before = stamp_;
        const auto result = lookup();
        if (stamp_ == before) {
            manager_ = manager;
            country_ = country;
            market_ = market;
            tier_ = result;
        }
        return result;
    }
};

} // namespace v3mac::market_interest
