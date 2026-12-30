#include "../src/balance.hpp"
#include <cstdio>
#include <cassert>
#include <random>

using namespace v3mac::balance;

int main() {
    assert(native_schedule("UpdateBuildingSpendingPriorities_Stage2, void"));
    assert(native_schedule("UpdateStateInfrastructure::Prepare"));
    assert(!native_schedule("UpdateBuildingSpendingPriorities_Stage1"));
    assert(!native_schedule("UpdateStateInfrastructureOther"));
    assert(grain_pieces(2000, 18, .0003f, .000005f, 2000, 18) == 72);
    assert(grain_pieces(2000, 18, .0003f, .0002f, 2000, 18) == 432);
    assert(grain_pieces(2000, 18, .0003f, 0, 1900, 18) == 432);
    assert(grain_pieces(2000, 18, .0003f, 0, 2000, 8) == 432);
    assert(grain_pieces(2000, 18, .002f, .00001f, 2000, 18) == 432);
    std::mt19937_64 random(1);
    const auto below = [&](int n) { return static_cast<int>(random() % static_cast<std::uint64_t>(n)); };
    long checks = 0, failures = 0, heavy = 0;
    std::vector<float> cost;
    std::vector<std::int32_t> order;
    for (int round = 0; round < 20000; ++round) {
        const int threads = 1 + below(16), count = 1 + below(round % 3 ? 300 : 90000), begin = below(3) ? 0 : below(1000), n = round % 2 ? pieces(count, threads)
            : grain_pieces(count, threads, (1 + below(125)) * threads * 1e-6f, 2e-6f, count, threads);
        failures += n < std::min(threads, count) || n > pieces(count, threads);
        // Together the pieces cover every index once.
        int at = begin;
        for (int i = 0; i < n; ++i) {
            const auto [a, b] = piece(begin, count, n, i);
            failures += a != at || b <= a;
            at = b;
        }
        failures += at != begin + count;
        const auto before = cost;
        stretch(cost, n);
        failures += static_cast<int>(cost.size()) != n;
        if (!before.empty()) failures += cost.front() != before.front();
        for (float& c : cost)
            if (below(2)) c = static_cast<float>(below(20) ? below(100) : below(100000));
        arrange(cost, threads, order);
        std::vector<int> seen(static_cast<std::size_t>(n));
        for (const auto i : order) ++seen[static_cast<std::size_t>(i)];
        for (const int s : seen) failures += s != 1;
        failures += order.back() != n - 1;
        // First the heavy ones, falling; then the rest in their own order.
        int k = 1;
        while (k < n - 1 && cost[static_cast<std::size_t>(order[static_cast<std::size_t>(k)])] <= cost[static_cast<std::size_t>(order[static_cast<std::size_t>(k - 1)])] &&
               order[static_cast<std::size_t>(k)] != order[static_cast<std::size_t>(k - 1)] + 1) ++k;
        heavy += k;
        double sum = 0;
        for (const float c : cost) sum += static_cast<double>(c);
        const float limit = static_cast<float>(sum / (threads * 12.0));
        bool light = false;
        for (int i = 0; i + 1 < n; ++i) {
            const auto o = order[static_cast<std::size_t>(i)];
            const bool now = !(cost[static_cast<std::size_t>(o)] > limit);
            failures += light && !now;
            if (i && light && now) failures += o < order[static_cast<std::size_t>(i - 1)];
            if (i && !now) failures += cost[static_cast<std::size_t>(o)] > cost[static_cast<std::size_t>(order[static_cast<std::size_t>(i - 1)])];
            light = now;
        }
        ++checks;
    }
    std::printf("balance: %ld loops, %ld long pieces, %ld failures\n", checks, heavy, failures);
    return failures != 0;
}
