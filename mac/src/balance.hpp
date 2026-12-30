#pragma once
// In which order the pieces of a parallel loop are handed out. Free of game dependencies.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <string_view>
#include <vector>

namespace v3mac::balance {

inline bool native_schedule(std::string_view task) {
    const auto name = task.substr(0, task.find_first_of(", :<("));
    return name == "UpdateBuildingSpendingPriorities_Stage2" || name == "UpdateStateInfrastructure";
}

inline constexpr int kPerThread = 24;

inline int pieces(int count, int threads) { return std::min(count, threads * kPerThread); }

// Short, relatively uniform loops can spend more time claiming little ranges
// than doing the work. Pick a stable tier from the last measured total.
// A cold start, a hot spot or a change in shape keeps the original granularity.
inline int grain_pieces(int count, int threads, float seconds, float peak,
                        int previous_count, int previous_threads) {
    const int full = pieces(count, threads);
    if (count != previous_count || threads != previous_threads || !(seconds > 0) ||
        peak * threads > seconds * 0.75f) return full;
    const float per_worker = seconds / threads;
    const int tier = per_worker < 32e-6f ? 4 : per_worker < 64e-6f ? 8 : per_worker < 96e-6f ? 12 : kPerThread;
    return std::min(full, tier * threads);
}

struct Range { std::int32_t begin, end; };
inline Range piece(int begin, int count, int pieces, int index) {
    const auto edge = [&](int i) { return begin + static_cast<std::int32_t>(std::int64_t{count} * i / pieces); };
    return {edge(index), edge(index + 1)};
}

// The number of pieces has changed: every piece starts with the cost of the one at the same place.
inline void stretch(std::vector<float>& cost, int pieces) {
    const auto old = static_cast<int>(cost.size());
    if (old == pieces) return;
    std::vector<float> next(static_cast<std::size_t>(pieces), 0.f);
    if (old)
        for (int i = 0; i < pieces; ++i) next[static_cast<std::size_t>(i)] = cost[static_cast<std::size_t>(std::int64_t{old} * i / pieces)];
    cost.swap(next);
}

// Pieces that take long go first, the longest at the very front; the others follow as they are. The
// last one stays last: whoever handles the end of a loop also prepares what comes after it. Returns
// the number of long ones.
inline int arrange(const std::vector<float>& cost, int threads, std::vector<std::int32_t>& order) {
    const auto count = static_cast<std::int32_t>(cost.size());
    double sum = 0;
    for (const float c : cost) sum += static_cast<double>(c);
    const auto limit = static_cast<float>(sum / (threads * 12.0));
    order.resize(static_cast<std::size_t>(count));
    std::int32_t heavy = 0, light = count;
    for (std::int32_t i = count - 2; i >= 0; --i) {
        if (cost[static_cast<std::size_t>(i)] > limit) order[static_cast<std::size_t>(heavy++)] = i;
        else order[static_cast<std::size_t>(--light)] = i;
    }
    // The light ones were filled in from the end and leave one gap, for the last piece.
    std::sort(order.begin(), order.begin() + heavy, [&](std::int32_t a, std::int32_t b) {
        const float x = cost[static_cast<std::size_t>(a)], y = cost[static_cast<std::size_t>(b)];
        return x != y ? x > y : a < b;
    });
    std::copy(order.begin() + light, order.end(), order.begin() + heavy);
    if (count) order.back() = count - 1;
    return heavy;
}

// Hands out the pieces of one loop. Fast cores take the long ones, the longest first. Slow cores take
// the others, and a long one only if they are likely to finish it before the loop would end anyway.
// The thread that started the loop counts as fast and goes on until nothing is left.
inline constexpr float kSlow = 2.4f;  // how much longer a slow core takes

class Hand {
public:
    void deal(int heavy, int pieces) {
        heavy_ = heavy;
        pieces_ = pieces;
        ends_.store(static_cast<std::uint64_t>(heavy) << 32, std::memory_order_relaxed);
        next_.store(heavy, std::memory_order_relaxed);
    }
    // Position in the order, or -1. fits(position) tells whether there is time for a long piece.
    template<class Fits>
    int take(bool fast, Fits&& fits) {
        if (fast)
            if (const int p = front(); p >= 0) return p;
        if (next_.load(std::memory_order_relaxed) < pieces_)
            if (const int p = next_.fetch_add(1, std::memory_order_relaxed); p < pieces_) return p;
        return fast ? -1 : back(fits);
    }

private:
    std::atomic<std::uint64_t> ends_;  // of the long ones: taken from the front, and where the rest ends
    std::atomic<int> next_;            // of the others
    int heavy_ = 0, pieces_ = 0;

    int front() {
        auto ends = ends_.load(std::memory_order_relaxed);
        for (;;) {
            const auto from = static_cast<std::uint32_t>(ends), to = static_cast<std::uint32_t>(ends >> 32);
            if (from >= to) return -1;
            if (ends_.compare_exchange_weak(ends, ends + 1, std::memory_order_relaxed)) return static_cast<int>(from);
        }
    }
    template<class Fits>
    int back(Fits& fits) {
        auto ends = ends_.load(std::memory_order_relaxed);
        for (;;) {
            const auto from = static_cast<std::uint32_t>(ends), to = static_cast<std::uint32_t>(ends >> 32);
            if (from >= to || !fits(static_cast<int>(to) - 1)) return -1;
            if (ends_.compare_exchange_weak(ends, ends - (std::uint64_t{1} << 32), std::memory_order_relaxed)) return static_cast<int>(to) - 1;
        }
    }
};

} // namespace v3mac::balance
