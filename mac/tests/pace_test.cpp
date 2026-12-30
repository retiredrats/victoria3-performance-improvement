#include "../src/pace.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>

int main() {
    using namespace v3mac::pace;
    assert(idle_interval(nullptr) == 50 && idle_interval("") == 50 && idle_interval("x") == 50 && idle_interval("40ms") == 50);
    assert(idle_interval("0") == 0 && idle_interval("80") == 80 && idle_interval("-3") == 0 && idle_interval("5000") == 100);
    assert(choose(0, 1, 50) == 1 && choose(1.49, 1, 50) == 1 && choose(1.5, 1, 50) == 50 && choose(3600, 1, 50) == 50);
    assert(choose(-1, 1, 50) == 1 && choose(std::nan(""), 1, 50) == 1);
    assert(rest(100, 60, 50) == 10 && rest(110, 60, 50) == 0 && rest(500, 60, 50) == 0 && rest(60, 60, 50) == 50);
    assert(rest(59, 60, 50) == 0 && rest(100, 60, 0) == 0);  // the clock went back; switched off

    assert(adaptive_interval(50, 249, 24) == 50);
    assert(adaptive_interval(50, 250, 0) == 100 && adaptive_interval(40, 5, 25) == 100);
    assert(adaptive_interval(50, -1, 100) == 50 && adaptive_interval(50, 1000, 99) == 50);
    assert(adaptive_interval(0, 500, 50) == 0);
    int a = 0, b = 0;
    Ticks t;
    assert(!t.racing(0));
    std::int32_t hours = 1000;
    std::int64_t now = 0;
    const auto run = [&](const void* state, int n) { for (; n > 0; --n) t.begin(state, hours += 6, true), t.end(now += 40); };
    run(&a, 15);
    assert(!t.racing(now));
    run(&a, 1);
    assert(t.racing(now) && t.racing(now + 299) && !t.racing(now + 300));  // paused
    t.begin(&a, hours += 6, true, now);
    assert(t.age(now + 250) == 250);
    assert(t.racing(now + 5000));  // one very long tick
    t.end(now += 5000);
    assert(t.age(now) < 0);
    assert(t.racing(now));
    run(&a, 40);
    hours -= 600;  // an older save of the same session
    run(&a, 1);
    assert(!t.racing(now));
    run(&a, 15);
    assert(t.racing(now));
    hours += 6000;  // a later one
    run(&a, 1);
    assert(!t.racing(now));
    run(&a, 20);
    run(&b, 1);  // another game state
    assert(!t.racing(now));
    run(&b, 20);
    assert(t.racing(now) && !t.inside());
    t.begin(&b, hours += 6, false);  // a slower speed
    assert(!t.racing(now) && t.inside());
    t.end(now);
    run(&b, 1);
    assert(t.racing(now));

    assert(drawn_at(100, 120, 50) == 100 && drawn_at(100, 125, 50) == 100 && drawn_at(100, 180, 50) == 155);
    assert(nap(50, true) == 8 && nap(3, true) == 3 && nap(50, false) == 1);
    assert(active_interval(nullptr, 0, 60) == 14 && active_interval("", 30, 60) == 31 && active_interval(nullptr, 144, 60) == 14);
    assert(active_interval(nullptr, 0, 0) == 6 && active_interval(nullptr, 0, 120) == 6 && active_interval(nullptr, 5, 60) == kMaximum);
    assert(active_interval("0", 30, 60) == 0 && active_interval("60", 30, 60) == 14 && active_interval("20", 30, 60) == 48);
    assert(active_interval("x", 30, 60) == 31 && active_interval("-5", 30, 60) == 31 && active_interval("99999", 0, 5000) == 1);
    Movement m;
    m += {3, -2, 1}, m += {-1, 5, 1};
    assert(m.x == 2 && m.y == 3 && m.wheel == 2);
    std::puts("pace_test: ok");
}
