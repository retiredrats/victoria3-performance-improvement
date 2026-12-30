#include "../src/market_interest.hpp"
#include <cassert>
#include <cstdio>
#include <random>

using namespace v3mac::market_interest;

int main() {
    Queries q;
    bool hit;
    int a = 0, b = 0, c = 0, d = 0;
    const auto yes = [] { return true; };
    const auto no = [] { return false; };
    const auto first = [&] { return &a; };
    const auto other = [&] { return &b; };
    assert(q.interested(&a, &b, hit, yes) && !hit);
    {
        Queries::Pass pass(q);
        assert(!q.interested(&a, &b, hit, no) && !hit);
        assert(!q.interested(&a, &b, hit, yes) && hit);
        assert(q.interested(&b, &a, hit, yes) && !hit);
        assert(q.tier(&a, &b, &c, hit, first) == &a && !hit);
        assert(q.tier(&a, &b, &c, hit, other) == &a && hit);
        assert(q.tier(&d, &b, &c, hit, other) == &b && !hit);
        {
            Queries::Pass nested(q);
            assert(!q.active() && q.interested(&a, &b, hit, yes) && !hit);
        }
        assert(q.interested(&a, &b, hit, yes) && !hit);
        assert(q.tier(&d, &b, &c, hit, first) == &a && !hit);
    }
    assert(!q.active() && !q.interested(&a, &b, hit, no) && !hit);
    std::mt19937 rng(271);
    int ids[400]{};
    for (int epoch = 0; epoch < 100; ++epoch) {
        Queries::Pass pass(q);
        for (int call = 0; call < 5000; ++call) {
            const auto x = rng() % 400, y = rng() % 23;
            const auto result = ((x + 7 * y + epoch) % 5) == 0;
            assert(q.interested(ids + x, ids + y, hit, [&] { return result; }) == result);
        }
    }
    std::puts("market_interest_test: 500000 queries, collisions, nested passes and invalidation passed");
}
