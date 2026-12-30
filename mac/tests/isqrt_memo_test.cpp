#include "../src/isqrt_memo.hpp"
#include <cassert>
#include <cstdio>
#include <random>

int main() {
    v3mac::isqrt_memo::Cache a, b;
    bool hit;
    int calls = 0;
    const auto native = [&] { ++calls; return 101; };
    assert(a.get(0, native, hit) == 101 && !hit);
    assert(a.get(123, native, hit) == 101 && !hit);
    assert(a.get(123, native, hit) == 101 && hit && calls == 2);
    assert(b.get(123, native, hit) == 101 && !hit);
    std::mt19937_64 rng(42);
    for (int i = 0; i < 100000; ++i) {
        const auto n = static_cast<std::int64_t>(rng());
        const auto answer = n ^ INT64_MIN;
        assert(a.get(n, [&] { return answer; }, hit) == answer);
        assert(a.get(n, native, hit) == answer && hit);
    }
    std::puts("isqrt_memo_test: repeated keys, independent caches and collisions passed");
}
