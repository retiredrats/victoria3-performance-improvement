#include "features.hpp"
#include "read.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <cstdlib>
#include <cxxabi.h>
#include <pthread.h>
#include <string>
#include <time.h>
#include <unistd.h>
#include <unordered_map>

// Opt-in (V3PERF_DIAG=1): wall time of every tick task, and how much of it the calling thread
// spent waiting for the last worker. A sampling profiler cannot attribute that wait to a task.
// Also how long the simulation waits until the renderer gives the world lock back.
namespace v3mac::diag {
namespace {

using Execute = void (*)(void*, void*);
using Wait = void (*)(const void*);
using Retake = void (*)(void* release);
using Take = void (*)(void* lock, int access, int status, const char* reason);
Execute execute_original;
Wait wait_original;
Retake retake_original;  // inside a tick: the lock was lent to the renderer
Take take_original;      // between ticks

struct Row { std::uint64_t calls, wall, wait, worst; };
std::unordered_map<const void*, Row> rows;  // by vtable
pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
thread_local std::uint64_t waited;
thread_local int depth;
thread_local bool simulation;  // this thread runs the ticks
struct Lock { std::uint64_t wall, calls, worst; } retaken, taken;  // simulation thread only
void add(Lock& lock, std::uint64_t wall) { lock.wall += wall, ++lock.calls, lock.worst = std::max(lock.worst, wall); }

// The AI update runs one job per country and goal. If one job is longer than the others together on
// their threads, better scheduling cannot help.
using Goal = void (*)(const void* goal, const void*, void*, void*);
Goal goal_original;
struct GoalRow { std::uint64_t calls, wall, worst; std::uint32_t country; } goals[64];
std::uint64_t round_sum, round_worst, sums, worsts;  // of this UpdateAI; of all of them

std::uint64_t now() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

std::string name(const void* vtable) {
    const auto* info = static_cast<const std::uintptr_t* const*>(vtable)[-1];
    const char* mangled = reinterpret_cast<const char*>(info[1] & ~(std::uintptr_t{1} << 63));
    int status = 0;
    char* text = abi::__cxa_demangle(mangled, nullptr, nullptr, &status);
    std::string out = text ? text : mangled;
    std::free(text);
    const auto at = out.find("CTickTask_");
    return out.substr(at == out.npos ? 0 : at, 60);
}

void execute(void* state, void* task) {
    const void* type = *static_cast<void**>(task);
    const auto outer = waited;
    simulation = true;
    waited = 0;
    ++depth;
    const auto begin = now();
    execute_original(state, task);
    const auto wall = now() - begin;
    --depth;
    pthread_mutex_lock(&mutex);
    auto& row = rows[type];
    ++row.calls;
    row.wall += wall;
    row.wait += waited;
    row.worst = std::max(row.worst, wall);
    sums += round_sum, worsts += round_worst;
    round_sum = round_worst = 0;
    pthread_mutex_unlock(&mutex);
    if (wall > 1'000'000'000) log("diag slow %.2fs wait %.2fs %s", wall / 1e9, waited / 1e9, name(type).c_str());
    waited += outer;
}

void wait(const void* self) {
    if (!depth) return wait_original(self);
    const auto begin = now();
    wait_original(self);
    waited += now() - begin;
}

void goal(const void* self, const void* a, void* b, void* c) {
    const auto begin = now();
    goal_original(self, a, b, c);
    const auto wall = now() - begin;
    pthread_mutex_lock(&mutex);
    auto& row = goals[read<std::uint32_t>(self, 0xc) & 63];
    ++row.calls, row.wall += wall;
    if (wall > row.worst) row.worst = wall, row.country = read<std::uint32_t>(read<const void*>(self, 0x10), 0x4c);
    round_sum += wall, round_worst = std::max(round_worst, wall);
    pthread_mutex_unlock(&mutex);
}

void retake(void* release) {
    const auto begin = now();
    retake_original(release);
    if (simulation) add(retaken, now() - begin);
}
void take(void* lock, int access, int status, const char* reason) {
    const auto begin = now();
    take_original(lock, access, status, reason);
    if (simulation) add(taken, now() - begin);
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    static void *execute_at, *wait_at, *retake_at, *take_at, *goal_at;
    symbols.push_back({"__ZNK7CAIGoal22CheckForWantedCommandsERK20SAISpendingVariablesR9CPdxArrayI17CPdxScopedPtrImplI18CJominiCommandBaseLb0EEiER12CCrudeRandom", &goal_at});
    hooks.push_back({&goal_at, reinterpret_cast<void*>(goal), reinterpret_cast<void**>(&goal_original)});
    symbols.push_back({"__ZN12_GLOBAL__N_115ExecuteTickTaskER10CGameStateR15CJominiTickTask", &execute_at});
    symbols.push_back({"__ZNK10CStealTask8WaitImplEv", &wait_at});
    symbols.push_back({"__ZN23CScopedGameStateReleaseD2Ev", &retake_at});
    symbols.push_back({"__ZN20CScopedGameStateLockC2E16EGameStateAccess24ESessionThreadSyncStatusPKc", &take_at});
    hooks.push_back({&retake_at, reinterpret_cast<void*>(retake), reinterpret_cast<void**>(&retake_original)});
    hooks.push_back({&take_at, reinterpret_cast<void*>(take), reinterpret_cast<void**>(&take_original)});
    hooks.push_back({&execute_at, reinterpret_cast<void*>(execute), reinterpret_cast<void**>(&execute_original)});
    hooks.push_back({&wait_at, reinterpret_cast<void*>(wait), reinterpret_cast<void**>(&wait_original)});
}

void report() {
    if (!counters) pace::report(), frame_pace::report(), balance::report();
    pthread_mutex_lock(&mutex);
    std::vector<std::pair<const void*, Row>> top(rows.begin(), rows.end());
    pthread_mutex_unlock(&mutex);
    std::uint64_t wall = 0, wait = 0;
    for (const auto& [_, r] : top) wall += r.wall, wait += r.wait;
    for (const auto& [name, l] : {std::pair{"in ticks", retaken}, std::pair{"between ticks", taken}})
        log("diag world lock %s %.2fs / %llu calls, worst %.0f ms", name, l.wall / 1e9, l.calls, l.worst / 1e6);
    log("diag tasks=%zu wall=%.2fs wait=%.2fs", top.size(), wall / 1e9, wait / 1e9);
    std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.second.wall > b.second.wall; });
    if (top.size() > 40) top.resize(40);
    for (const auto& [type, r] : top)
        log("diag %8.2fs wait %7.2fs worst %7.1fms calls %6llu %s", r.wall / 1e9, r.wait / 1e9, r.worst / 1e6, r.calls, name(type).c_str());
    log("diag AI goals: %.2fs of work, longest goal of each update adds up to %.2fs", sums / 1e9, worsts / 1e9);
    for (int i = 0; i < 64; ++i)
        if (const auto& g = goals[i]; g.wall > 20'000'000)
            log("diag goal type %2d %7.2fs worst %7.1fms (country %u) calls %6llu", i, g.wall / 1e9, g.worst / 1e6, g.country & 0xffffff, g.calls);
}

} // namespace v3mac::diag
