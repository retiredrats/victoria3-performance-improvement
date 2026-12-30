#include "balance.hpp"
#include "features.hpp"
#include "read.hpp"
#include "runtime.hpp"
#include "split.hpp"
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cxxabi.h>
#include <cstddef>
#include <cstring>
#include <memory>
#include <pthread.h>
#include <string>
#include <sys/sysctl.h>
#include <unordered_map>

// Every step of a tick is a parallel loop, and everybody waits for the thread that finishes last. The
// game hands out equal numbers of countries, states or pops; it knows neither which of them take long
// nor that some cores of this machine are two to three times slower than the others. Here the pieces
// are small, and those that took long the last time go first, to the fast cores.
//
// Only the order changes. The game hands the same pieces to threads that race each other, on machines
// with any number of cores, so no result may depend on it.
namespace v3mac::balance {
namespace {

using Body = void (*)(void* context, const std::int32_t* range);
struct Function { void* context; Body body; };
struct Descriptor {
    void* scheduler;
    int priority, begin, end, threads, grain, type;
};
using Loop = void (*)(const Descriptor*, Function*, void* scheduler, const char* name, std::uint64_t length, const void* source);
Loop native;
const void* job_type;  // vtable of the job of such a loop

std::uint64_t ticks() { return __builtin_arm_rsr64("cntvct_el0"); }
double seconds_per_tick() {
    static const double value = 1.0 / static_cast<double>(__builtin_arm_rsr64("cntfrq_el0"));
    return value;
}
constexpr float kWorthwhile = 100e-6f;  // seconds of work in a loop; shorter ones are left alone

struct Row {
    std::string name;
    std::vector<float> cost;          // of each piece on a fast core, in ticks of the clock
    std::vector<std::int32_t> order;
    std::vector<std::uint32_t> keys;  // of AI goals, taken before the loop may touch them
    std::unique_ptr<std::atomic<float>[]> spent;
    std::size_t room = 0;
    float work = 1;                   // seconds, the last time
    bool use_native = false;
    float peak = 0;
    int previous_count = 0, previous_threads = 0;
    std::uint64_t loops = 0, native_loops = 0;
    double wall = 0, worked = 0, longest = 0;
    Split split;
};
std::unordered_map<const void*, std::unique_ptr<Row>> rows;  // simulation thread only

// The AI update has one entry per country and goal, and a different selection every time. What an
// entry costs is remembered by country and kind of goal.
struct Known { std::atomic<std::uint32_t> key; std::atomic<float> cost; };
constexpr std::size_t kKnown = 1 << 15;
Known known[kKnown];
std::uint32_t goal_key(const void* goal) {
    return read<std::uint32_t>(read<const void*>(goal, 0x10), 0x4c) << 6 | (read<std::uint32_t>(goal, 0xc) & 63);
}
Known& place(std::uint32_t key) { return known[key * 0x9e3779b1u >> 17]; }
const void* goal_loop;  // vtable of the function

// The game's own non-blocking loop, so that this thread can start at once instead of waiting for a turn.
struct alignas(16) Job {
    std::uint8_t base[0x130];
    std::int32_t next;
    Descriptor descriptor;
    Function* function;
};
static_assert(sizeof(Job) == 0x160 && offsetof(Job, descriptor) == 0x138 && offsetof(Job, function) == 0x158);
struct Name { const char* text; std::uint64_t length; };
void (*job_begin)(Job*, int tasks);
void (*job_fill)(Job*, int tasks, const Name*, const void* source, void* scheduler, int priority);
void (*job_wait)(Job*);
void (*job_end)(Job*);

bool adaptive_grain, cold_war;
std::atomic<bool> report_requested;
std::uint64_t coarsened, saved_claims;
void snapshot();

int slow_cores = 0;  // their numbers come first
bool on_fast_core() {
    std::size_t core = 0;
    return pthread_cpu_number_np(&core) || static_cast<int>(core) >= slow_cores;
}

struct Run {
    Function* function;
    Row* row;
    int begin, count, pieces;
    std::uint64_t start;
    float finish;  // when the loop is expected to end, in ticks after the start
    Hand hand;
};
thread_local bool busy = false;

void work(Run& run, bool leader) {
    if (busy) return;  // waiting inside a piece, this thread picked up another share of the same loop
    busy = true;
    Row& row = *run.row;
    const auto cost = [&](int position) { return row.cost[static_cast<std::size_t>(row.order[static_cast<std::size_t>(position)])]; };
    for (;;) {
        const bool fast = on_fast_core();
        const auto start = ticks();
        const int turn = run.hand.take(leader || fast, [&](int position) {
            return static_cast<float>(start - run.start) + cost(position) * kSlow <= run.finish;
        });
        if (turn < 0) break;
        const auto index = row.order[static_cast<std::size_t>(turn)];
        const Range range = piece(run.begin, run.count, run.pieces, index);
        run.function->body(run.function->context, &range.begin);
        const auto spent = static_cast<float>(ticks() - start);
        row.spent[static_cast<std::size_t>(index)].store(fast ? spent : spent / kSlow, std::memory_order_relaxed);
    }
    busy = false;
}

void balanced(const Descriptor* descriptor, Function* function, Row& row, void* scheduler, const char* name, std::uint64_t length, const void* source, void* const* goals) {
    const int count = descriptor->end - descriptor->begin, threads = descriptor->threads;
    const int full = goals ? count : pieces(count, threads);
    const int n = adaptive_grain && !goals
        ? grain_pieces(count, threads, row.work, row.peak, row.previous_count, row.previous_threads)
        : full;
    if (n != full) {
        ++coarsened;
        saved_claims += static_cast<std::uint64_t>(full - n);
    }
    row.previous_count = count;
    row.previous_threads = threads;
    const auto size = static_cast<std::size_t>(n);
    if (row.room < size) {
        row.room = size * 3 / 2;
        row.spent = std::make_unique<std::atomic<float>[]>(row.room);
    }
    if (goals) {
        row.cost.resize(size);
        row.keys.resize(size);
        for (std::size_t i = 0; i < size; ++i) {
            const auto key = row.keys[i] = goal_key(goals[descriptor->begin + static_cast<int>(i)]);
            const auto& k = place(key);
            row.cost[i] = k.key.load(std::memory_order_relaxed) == key ? k.cost.load(std::memory_order_relaxed) : 0;
        }
    } else {
        stretch(row.cost, n);
    }
    const int heavy = arrange(row.cost, threads, row.order);
    float expected = 0;
    for (const float c : row.cost) expected += c;
    const int fast = std::min(threads, 3);  // this thread and the two workers the game prefers
    expected /= static_cast<float>(fast) + static_cast<float>(threads - fast) / kSlow;
    Run run{function, &row, descriptor->begin, count, n, ticks(), std::max(expected, row.cost[static_cast<std::size_t>(row.order[0])]), {}};
    run.hand.deal(heavy, n);

    const int helpers = std::min(n, threads) - 1;
    Function help{&run, [](void* context, const std::int32_t*) { work(*static_cast<Run*>(context), false); }};
    Job job;
    job_begin(&job, helpers);
    std::memcpy(job.base, &job_type, sizeof job_type);
    job.descriptor = *descriptor;
    job.descriptor.begin = 0;
    job.descriptor.end = helpers;
    job.descriptor.grain = 1;
    job.next = 0;
    job.function = &help;
    const Name label{name, length};
    job_fill(&job, helpers, &label, source, scheduler, descriptor->priority);
    work(run, true);
    job_wait(&job);
    job_end(&job);

    float sum = 0, most = 0;
    for (std::size_t i = 0; i < size; ++i) {
        const float spent = row.spent[i].load(std::memory_order_relaxed);
        sum += spent;
        most = std::max(most, spent);
        if (goals) {
            auto& k = place(row.keys[i]);
            k.key.store(row.keys[i], std::memory_order_relaxed);
            k.cost.store(spent, std::memory_order_relaxed);
        } else {
            row.cost[i] = row.cost[i] > 0 ? (row.cost[i] + spent) / 2 : spent;
        }
    }
    row.work = static_cast<float>(static_cast<double>(sum) * seconds_per_tick());
    row.peak = static_cast<float>(static_cast<double>(most) * seconds_per_tick());
    row.worked += static_cast<double>(row.work);
    row.longest += static_cast<double>(most) * seconds_per_tick();
}

std::string name_of(const void* vtable) {
    const auto* info = static_cast<const std::uintptr_t* const*>(vtable)[-1];
    const char* mangled = reinterpret_cast<const char*>(info[1] & ~(std::uintptr_t{1} << 63));
    int status = 0;
    char* text = abi::__cxa_demangle(mangled, nullptr, nullptr, &status);
    std::string out = text ? text : mangled;
    std::free(text);
    const auto at = out.find("CTickTask_");
    out = out.substr(at == out.npos ? 0 : at + 10, 60);
    return out;
}

void on_loop(const Descriptor* descriptor, Function* function, void* scheduler, const char* name, std::uint64_t length, const void* source) {
    const int count = descriptor->end - descriptor->begin;
    // One caller only, ExecuteTickTask, and not its variant that logs random numbers.
    if (multiplayer() || function->body != at<Body>(0x101181470) || descriptor->type == 3 || descriptor->threads < 2 || count < 2)
        return native(descriptor, function, scheduler, name, length, source);
    // The reporter must not traverse the live map while it is being rehashed.
    if (report_requested.load(std::memory_order_relaxed) && report_requested.exchange(false)) snapshot();
    const auto* step = read<const char*>(read<const void*>(function->context, 0), 0x48);  // the std::function of this step
    const auto* vtable = read<const void*>(step, 0);
    auto& slot = rows[vtable];
    if (!slot) {
        slot = std::make_unique<Row>();
        slot->name = name_of(vtable);
        // The conversion stresses the parallel AI spending pass. Keep both
        // that pass and the order-sensitive infrastructure update on the
        // game's scheduler, with the original descriptor and range.
        slot->use_native = cold_war && native_schedule(slot->name);
        if (slot->use_native) log("Cold War Era: game scheduler for %s", slot->name.c_str());
    }
    if (slot->use_native) return native(descriptor, function, scheduler, name, length, source);
    Row& row = *slot;
    void* const* goals = vtable == goal_loop && count <= 8192 ? read<void* const*>(read<const void*>(step, 8), 0x10) : nullptr;
    const auto start = ticks();
    const auto ours = [&] { balanced(descriptor, function, row, scheduler, name, length, source, goals); };
    const auto theirs = [&] { native(descriptor, function, scheduler, name, length, source); };
    if (row.work < kWorthwhile) {
        theirs();
        const auto wall = static_cast<double>(ticks() - start) * seconds_per_tick();
        if (wall > static_cast<double>(kWorthwhile)) row.work = 1;  // has grown: measure again
        ++row.native_loops;
        return;
    }
    if (Split::loops() && row.loops) row.split.run(static_cast<std::uint64_t>(count), theirs, ours);
    else ours();
    ++row.loops;
    row.wall += static_cast<double>(ticks() - start) * seconds_per_tick();
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    const char* mode = std::getenv("V3PERF_GRAIN");
    const char* cwe = std::getenv("V3PERF_CWE_SAFE");
    cold_war = cwe && !std::strcmp(cwe, "1");
    adaptive_grain = !cold_war && mode && !std::strcmp(mode, "1");
    if (adaptive_grain) log("balance adaptive grain enabled");
    std::size_t length = sizeof slow_cores;
    if (sysctlbyname("hw.perflevel1.logicalcpu", &slow_cores, &length, nullptr, 0)) slow_cores = 0;  // all alike
    static void *loop_at, *weights_at = at<void*>(0x100e3cb20), *unused;
    goal_loop = at<const void*>(0x1067b5560);
    job_type = at<const void*>(0x1067ac990);
    symbols.push_back({"__ZN4CJobC2Ei", reinterpret_cast<void**>(&job_begin)});
    symbols.push_back({"__ZN4CJobD2Ev", reinterpret_cast<void**>(&job_end)});
    symbols.push_back({"__ZN4CJob12WaitAndClearEv", reinterpret_cast<void**>(&job_wait)});
    symbols.push_back({"__ZN16NParallelForImpl26FillParallelNonBlockingJobIR15CPdxFunctionRefIFvRK9CPdxRangeI20CPdxCountingIteratorS3_NSt3__126random_access_iterator_tagEEEEEEvRNS_15CNonBlockingJobIT_EEiRK14CPdxStringViewRKN6PdxStd15source_locationEP17CPdxTaskSchedulerN8NThreads9EPriorityE", reinterpret_cast<void**>(&job_fill)});
    symbols.push_back({"__ZN16NParallelForImpl18PdxParallelForImplIR15CPdxFunctionRefIFvRK9CPdxRangeI20CPdxCountingIteratorS3_NSt3__126random_access_iterator_tagEEEEEEvRK25CPdxParallelForDescriptorOT_P17CPdxTaskScheduler14CPdxStringViewRKN6PdxStd15source_locationE", &loop_at});
    hooks.push_back({&loop_at, reinterpret_cast<void*>(on_loop), reinterpret_cast<void**>(&native)});
    // The game puts AI goals first that it expects to take long, by a fixed number per kind. Skip that branch.
    hooks.push_back({&weights_at, at<void*>(0x100e3d1b4), &unused});
}

void report() { report_requested.store(true, std::memory_order_relaxed); }

namespace {
// Runs between loops on the simulation thread, only with diagnostics on.
void snapshot() {
    if (adaptive_grain) log("grain coarsened=%llu saved_claims=%llu", coarsened, saved_claims);
    std::vector<const Row*> top;
    double wall = 0, work = 0, longest = 0, ideal = 0;
    for (const auto& [_, row] : rows) {
        wall += row->wall, work += row->worked, longest += row->longest;
        ideal += std::max(row->longest, row->worked / 9);
        top.push_back(row.get());
    }
    log("balance loops=%zu wall=%.2fs work=%.2fs longest pieces=%.2fs ideal=%.2fs", top.size(), wall, work, longest, ideal);
    std::sort(top.begin(), top.end(), [](const Row* a, const Row* b) { return a->wall > b->wall; });
    if (top.size() > 40) top.resize(40);
    for (const Row* r : top) {
        if (r->wall < 0.02) break;
        log("balance %7.3fs work %7.3fs longest %6.3fs loops %6llu native %6llu pieces %4zu %s", r->wall, r->worked, r->longest, r->loops, r->native_loops, r->order.size(), r->name.c_str());
        r->split.report(("balance " + r->name).c_str());
    }
}

} // namespace
} // namespace v3mac::balance
