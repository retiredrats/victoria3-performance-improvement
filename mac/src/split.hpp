#pragma once
// V3PERF_SPLIT=1: alternate calls between the native code and the replacement in one run and time
// both. Whole runs vary by up to 30 % on this machine, too much to see a saving of a few percent.
#include "runtime.hpp"
#include <atomic>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <time.h>

namespace v3mac {

class Split {
public:
    static bool on() {
        static const bool value = std::getenv("V3PERF_SPLIT") && !loops();
        return value;
    }
    // V3PERF_SPLIT=balance: only the parallel loops. The features that run inside them would switch as
    // well otherwise, but not on the thread that is being timed.
    static bool loops() {
        static const char* text = std::getenv("V3PERF_SPLIT");
        static const bool value = text && !std::strcmp(text, "balance");
        return value;
    }
    // Calls native() or ours(); `work` is any measure of size, to compare the two halves fairly.
    template<class Native, class Ours>
    void run(std::uint64_t work, Native&& native, Ours&& ours) {
        if (std::popcount(turn_.fetch_add(1, std::memory_order_relaxed)) & 1) time(sides_[1], work, ours);  // no fixed rhythm: many calls come in one
        else time(sides_[0], work, native);
    }
    // For rare, expensive calls without side effects: times both on the same input.
    template<class Native, class Ours>
    void both(std::uint64_t work, Native&& native, Ours&& ours) {
        const bool ours_first = turn_.fetch_add(1, std::memory_order_relaxed) & 1;
        if (ours_first) time(sides_[1], work, ours);
        time(sides_[0], work, native);
        if (!ours_first) time(sides_[1], work, ours);
    }
    void report(const char* name) const {
        const Side &n = sides_[0], &o = sides_[1];
        if (!n.calls || !o.calls) return;
        log("split %s native %.3fs / %llu calls / %llu work, ours %.3fs / %llu calls / %llu work", name, n.ns / 1e9,
            n.calls.load(), n.work.load(), o.ns / 1e9, o.calls.load(), o.work.load());
    }

private:
    struct alignas(128) Side { std::atomic<std::uint64_t> ns, calls, work; } sides_[2];

    template<class Call>
    static void time(Side& side, std::uint64_t work, Call& call) {
        const bool outer = timing;
        timing = true;  // counters inside would be timed too
        const auto begin = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        call();
        const auto end = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        timing = outer;
        side.ns.fetch_add(end - begin, std::memory_order_relaxed);
        side.calls.fetch_add(1, std::memory_order_relaxed);
        side.work.fetch_add(work, std::memory_order_relaxed);
    }
    std::atomic<std::uint64_t> turn_;
};

} // namespace v3mac
