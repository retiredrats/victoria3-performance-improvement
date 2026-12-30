#include "features.hpp"
#include "pace.hpp"
#include "read.hpp"
#include "runtime.hpp"
#include <ApplicationServices/ApplicationServices.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <utility>

// The main loop does two things in turn: the logic step, which posts the next tick once the last one
// is done, and the picture. The picture takes 15 to 30 ms, mostly waiting for the display, so a tick
// that takes 10 ms is followed by idle time, and each picture holds the world lock for a while. The
// loop therefore goes on without a picture until the next one is due: with nobody at the keyboard
// after pace::frame_interval(), otherwise when the display or the game's own limit asks for it (the game
// applies its limit only without vsync, and then spins until the time has come).
namespace v3mac::frame_pace {
namespace {

using Picture = void (*)(void* idler);
Picture target, native;
using Limit = int (*)(const void* settings);
Limit limit;  // CGraphicsSettings::GetFramerateCap() reads the one global object, whatever it is called on
using Mouse = char* (*)(const void* application);
Mouse the_mouse;  // the same for CApplication::GetMouse()
std::atomic<std::uint64_t> drawn, skipped;
const char* wanted;

constexpr std::size_t kApplication = 0x28, kStep = 0x4c0, kFrame = 0x4c8;  // seconds since the last pass of the loop; its number

double& step(void* idler) { return *reinterpret_cast<double*>(read<char*>(idler, kApplication) + kStep); }
std::uint64_t& frame(void* idler) { return *reinterpret_cast<std::uint64_t*>(read<char*>(idler, kApplication) + kFrame); }

double refresh_rate() {
    CGDirectDisplayID displays[16];
    std::uint32_t count = 0;
    double best = 0;
    if (CGGetOnlineDisplayList(16, displays, &count) != kCGErrorSuccess) return 0;
    for (std::uint32_t i = 0; i < count; ++i)
        if (const auto mode = CGDisplayCopyDisplayMode(displays[i])) {
            best = std::max(best, CGDisplayModeGetRefreshRate(mode));
            CGDisplayModeRelease(mode);
        }
    return best;
}

int active_interval(std::int64_t now) {
    static std::int64_t next = 0;
    static int interval = 0;
    if (now >= next) {
        next = now + 5000;
        const int cap = limit(nullptr);
        const double hertz = refresh_rate();
        const int fresh = pace::active_interval(wanted, cap, hertz);
        if (fresh != interval) log("frame_pace active=%d ms cap=%d hertz=%.0f", fresh, cap, hertz);
        interval = fresh;
    }
    return interval;
}

void on_picture(void* idler) {
    static std::int64_t last = 0;
    static double missed = 0;
    static pace::Movement moved;  // of the mouse, in the passes without a picture
    const auto start = pace::now();
    char* const mouse = the_mouse(nullptr);
    auto& way = *reinterpret_cast<pace::Movement*>(mouse + 8);  // since the last pass; stands still while a gamepad moves the pointer
    const bool gamepad = read<std::uint8_t>(mouse, 0x24);
    const bool idle = pace::idle() && pace::frame_interval();
    int interval = 0;
    if (!multiplayer() && pace::racing()) {
        interval = idle ? pace::frame_interval() : active_interval(start);
        if (const auto rest = pace::rest(start, last, interval)) {
            missed += step(idler);
            // Pictures must follow each other in number, or the map takes this for a pause and
            // colours every province again, with the world locked.
            --frame(idler);
            if (!gamepad) moved += way;
            skipped.fetch_add(1, std::memory_order_relaxed);
            return pace::sleep_until_tick_ends(rest);
        }
    }
    // Animations and the camera move by the time since the last picture, not the last pass.
    double& time = step(idler);
    const double own = time;
    time += std::exchange(missed, 0);
    const auto pass = way;
    way += std::exchange(moved, {});
    native(idler);
    way = pass;
    time = own;  // the music is updated on every pass
    if (idle && interval) {
        const auto end = pace::now();
        pace::picture_cost(end - start);
        last = pace::drawn_at(start, end, interval);
    } else {
        pace::picture_cost(0);
        last = start;
    }
    drawn.fetch_add(1, std::memory_order_relaxed);
}

} // namespace

void collect(std::vector<Symbol>& symbols, std::vector<Hook>& hooks) {
    wanted = std::getenv("V3PERF_ACTIVE_FPS");
    symbols.push_back({"__ZNK17CGraphicsSettings15GetFramerateCapEv", reinterpret_cast<void**>(&limit)});
    symbols.push_back({"__ZN24CIngameInterfaceIdlerGfx14UpdateOneFrameEv", reinterpret_cast<void**>(&target)});
    hooks.push_back({&target, reinterpret_cast<void*>(on_picture), reinterpret_cast<void**>(&native)});
    symbols.push_back({"__ZNK12CApplication8GetMouseEv", reinterpret_cast<void**>(&the_mouse)});
}

void report() { log("frame_pace drawn=%llu skipped=%llu", drawn.load(), skipped.load()); }

} // namespace v3mac::frame_pace
