#include "../src/decision_queries.hpp"
#include "../src/strait_ranges.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <random>
#include <vector>

using namespace v3mac::decisions;

std::vector<Range> encode(const std::array<bool, 200>& map) {
    std::vector<Range> out;
    for (unsigned i = 0; i < map.size(); ++i) {
        if (!map[i]) continue;
        if (i && map[i - 1]) ++out.back().span;
        else out.push_back({static_cast<std::uint16_t>(i), 0});
    }
    return out;
}

int main() {
    Window w;
    Table<int, 2> cache;
    int a, b;
    bool hit;
    auto ask = [&](int x) { return cache.get(w.epoch(), &a, &b, 3, hit, [=] { return x; }); };
    assert(ask(1) == 1 && !hit);
    {
        Window::Scope outer(w, true);
        assert(ask(0) == 0 && !hit);
        assert(ask(1) == 0 && hit);
        {
            Window::Scope nested(w, true);
            assert(ask(2) == 2 && !hit);
        }
        assert(ask(3) == 3 && !hit);
        assert(cache.get(w.epoch(), &a, &b, 4, hit, [] { return 4; }) == 4 && !hit);
    }
    assert(!w.epoch());
    std::mt19937 rng(12345);
    int keys[51]{};
    for (int n = 0; n < 200; ++n) {
        Window::Scope scope(w, true);
        for (int i = 0; i < 1000; ++i) {
            int x = rng() % 51, y = rng() % 51, z = rng() % 3;
            int expected = n * 10000 + x * 100 + y + z * 10000000;
            assert(cache.get(w.epoch(), keys+x, keys+y, z, hit, [=] { return expected; }) == expected);
        }
    }
    Union u;
    const Range invalid[] = {{65534, 1}, {2, 5}, {1, 0}};
    assert(!u.merge(nullptr, 0, invalid, 1));
    assert(!u.merge(nullptr, 0, invalid + 1, 2));
    assert(!u.merge(nullptr, 0, invalid, 257));
    for (int test = 0; test < 50000; ++test) {
        std::array<bool, 200> x{}, y{}, z{};
        int added = 0;
        for (int i = 0; i < 200; ++i) {
            x[i] = rng() % 4 == 0;
            y[i] = rng() % 3 == 0;
            z[i] = x[i] || y[i];
            added += !x[i] && y[i];
        }
        const auto first = encode(x), second = encode(y), expected = encode(z);
        assert(u.merge(first.data(), int(first.size()), second.data(), int(second.size())));
        assert(u.added == added && u.count == int(expected.size()));
        for (int i = 0; i < u.count; ++i) assert(expected[i] == u.ranges[i]);
    }
    std::puts("decision_queries_test: 200000 cache lookups, 50000 unions and nested passes passed");
}
