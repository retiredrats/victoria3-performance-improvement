#include "features.hpp"
#include "pace.hpp"
#include "read.hpp"
#include "runtime.hpp"
#include <ApplicationServices/ApplicationServices.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <utility>

// While nobody touches the keyboard or mouse, frames only have to show that the game goes on.
// During a tick the simulation thread offers the world lock to the renderer whenever this many
// milliseconds have passed since the last offer, then waits for the frame. The game ships with 1.
// The value is read in one place only: CRenderFrameIfNeeded's constructor (100e36244). Raising it
// changes when frames are drawn, never what is simulated.
namespace v3mac::pace {
namespace {

constexpr std::uintptr_t kInterval = 0x106c71c1c;
std::atomic<std::uint64_t> idle_polls, polls;
std::atomic<bool> idle_now;
std::atomic<int> desired;
std::atomic<std::int64_t> cost;
std::atomic<std::uint64_t> extended;
bool adaptive;
int idle_ms = 0;  // 0: switched off

using Tick = void (*)(void* state, int hours);
Tick tick_target, tick;
constexpr std::int32_t kFastest = 4;                // index of the speed without a pause between ticks
pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;  // ticks: written by the simulation, read by the main thread
pthread_cond_t tick_ended = PTHREAD_COND_INITIALIZER;
std::uint64_t rests = 0, seen = 0;  // how often the simulation ran out of work; the last one the main thread knows of
Ticks ticks;

template<class Action>
auto locked(Action action) {
    pthread_mutex_lock(&mutex);
    const auto result = action();
    pthread_mutex_unlock(&mutex);
    return result;
}

struct { std::uint64_t ended, count, gaps, inside; } between;  // simulation thread; nanoseconds

void on_tick(void* state, int hours) {
    const auto began = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    if (between.ended && began - between.ended < 1'000'000'000) between.gaps += began - between.ended, ++between.count;
    locked([&] { ticks.begin(state, read<std::int32_t>(state, 8), read<std::int32_t>(state, 0x60) == kFastest, began / 1000000); return 0; });
    tick(state, hours);
    locked([&] { ticks.end(now()); return pthread_cond_signal(&tick_ended); });
    between.ended = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    between.inside += between.ended - began;
}

void* poll(void*) {
    pthread_setname_np("v3perf-pace");
    sleep(5);  // static initialisers of the game register this variable
    std::atomic_ref<int> interval(*at<int*>(kInterval));
    const int native = interval.load();
    const int idle = idle_ms;
    if (native < 0 || native >= idle) {
        log("pace inactive native=%d idle=%d", native, idle);
        return nullptr;
    }
    const bool always = std::getenv("V3PERF_PACE_ALWAYS");  // benchmarks: ignore the person at the keyboard
    log("pace native=%d ms idle=%d ms always=%d", native, idle, always);
    for (;;) {
        const double since = always ? kActiveSeconds : CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateCombinedSessionState, kCGAnyInputEventType);
        const bool unattended = !multiplayer() && choose(since, native, idle) == idle;
        int wanted = unattended ? idle : native;
        if (adaptive && unattended) {
            const auto age = locked([] { return ticks.age(now()); });
            wanted = adaptive_interval(idle, age, cost.load(std::memory_order_relaxed));
            if (wanted > idle) extended.fetch_add(1, std::memory_order_relaxed);
        }
        desired.store(unattended ? wanted : idle, std::memory_order_relaxed);
        idle_now.store(unattended, std::memory_order_relaxed);
        if (interval.load(std::memory_order_relaxed) != wanted) interval.store(wanted, std::memory_order_relaxed);
        polls.fetch_add(1, std::memory_order_relaxed);
        idle_polls.fetch_add(unattended, std::memory_order_relaxed);
        usleep(30000);
    }
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    idle_ms = idle_interval(std::getenv("V3PERF_PACE_MS"));
    const auto* mode = std::getenv("V3PERF_ADAPTIVE");
    adaptive = mode && !std::strcmp(mode, "1");
    desired.store(idle_ms);
    symbols.push_back({"__ZN10CGameState15HandleDailyTickEi", reinterpret_cast<void**>(&tick_target)});
    hooks.push_back({&tick_target, reinterpret_cast<void*>(on_tick), reinterpret_cast<void**>(&tick)});
}

void start() {
    pthread_t thread;
    if (!pthread_create(&thread, nullptr, poll, nullptr)) pthread_detach(thread);
}

std::int64_t now() { return static_cast<std::int64_t>(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000); }
bool racing() { return locked([] { return ticks.racing(now()); }); }
void sleep_until_tick_ends(std::int64_t rest) {
    locked([&] {
        if (!ticks.inside() && rests != std::exchange(seen, rests)) return 0;  // the game can go on right now
        const timespec time{0, static_cast<long>(nap(rest, ticks.inside()) * 1'000'000)};
        const int result = pthread_cond_timedwait_relative_np(&tick_ended, &mutex, &time);
        seen = rests;
        return result;
    });
}
void simulation_idle() { locked([] { ++rests; return pthread_cond_signal(&tick_ended); }); }
void picture_cost(std::int64_t milliseconds) {
    if (adaptive) cost.store(milliseconds, std::memory_order_relaxed);
}
int frame_interval() { return desired.load(std::memory_order_relaxed); }
bool idle() { return idle_now.load(std::memory_order_relaxed); }

void report() {
    if (adaptive) log("pace adaptive extended_polls=%llu", extended.load());
    log("pace polls=%llu idle=%llu ticks=%llu inside=%.3f s between=%.3f s", polls.load(), idle_polls.load(), between.count, double(between.inside) / 1e9, double(between.gaps) / 1e9);
}

} // namespace v3mac::pace
