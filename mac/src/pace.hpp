#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace v3mac::pace {

inline constexpr int kDefault = 50, kMaximum = 100;
inline constexpr double kActiveSeconds = 1.5;
inline constexpr int kSettledTicks = 16;            // four game days
inline constexpr std::int64_t kBetweenTicks = 300;  // longer without a tick: paused, or a slow speed

inline int idle_interval(const char* text) {
    if (!text || !*text) return kDefault;
    char* end = nullptr;
    const long value = std::strtol(text, &end, 10);
    return *end ? kDefault : static_cast<int>(std::clamp(value, 0L, long{kMaximum}));
}

// Any recent keyboard or mouse input restores the native interval. A failed query (negative or
// NaN) counts as activity.
inline int choose(double seconds_since_input, int native, int idle) {
    return seconds_since_input >= kActiveSeconds ? idle : native;
}

// In unattended speed 5 only, allow a longer interval inside an expensive tick.
// Stop extending during a stall. Keep the user's configured base interval.
inline int adaptive_interval(int base, std::int64_t age, std::int64_t cost) {
    if (base <= 0 || age < 0 || age >= 1000) return base;
    return age >= 250 || cost >= 25 ? kMaximum : base;
}

// Whether the game is running at full speed, and for how long. Commands that the interface sends right after a
// save has been loaded must not move to another tick, so the first days are left alone.
class Ticks {
public:
    void begin(const void* state, std::int32_t hours, bool fastest, std::int64_t now = 0) {
        began_ = now;
        const auto step = static_cast<std::int64_t>(hours) - hours_;
        if (state != state_ || step < 0 || step > 24) count_ = 0;
        state_ = state;
        hours_ = hours;
        fastest_ = fastest;
        inside_ = true;
    }
    void end(std::int64_t now) {
        inside_ = false;
        ended_ = now;
        if (count_ < kSettledTicks) ++count_;
    }
    // At the slower speeds the simulation has time to spare, and frames cost it nothing.
    bool racing(std::int64_t now) const {
        return fastest_ && count_ >= kSettledTicks && (inside_ || now - ended_ < kBetweenTicks);
    }
    std::int64_t age(std::int64_t now) const { return inside_ && racing(now) ? now - began_ : -1; }
    bool inside() const { return inside_; }

private:
    const void* state_ = nullptr;
    std::int32_t hours_ = 0;
    int count_ = 0;
    bool fastest_ = false, inside_ = false;
    std::int64_t ended_ = 0, began_ = 0;
};

// Milliseconds until the next picture is due.
inline std::int64_t rest(std::int64_t now, std::int64_t last, int interval) {
    return now >= last && now - last < interval ? interval - (now - last) : 0;
}

// The time from which the next interval counts: the start of the picture, unless drawing took more
// than half of the interval. The simulation always gets the other half.
inline std::int64_t drawn_at(std::int64_t start, std::int64_t end, int interval) { return std::max(start, end - interval / 2); }

// Milliseconds between two pictures while somebody plays: as many per second as the display shows, or the
// game's own limit if that is lower. 0 draws after every pass, like the game. `wanted` replaces that limit.
// Two milliseconds less, so that a picture which waits for the display does not miss its turn.
inline int active_interval(const char* wanted, int limit, double hertz) {
    if (wanted && *wanted) {
        char* end = nullptr;
        const long value = std::strtol(wanted, &end, 10);
        if (!*end && value == 0) return 0;
        if (!*end && value > 0) limit = static_cast<int>(std::min(value, 1000L));
    }
    double fps = hertz >= 1 ? hertz : 120;  // some displays do not tell
    if (limit > 0) fps = std::min(fps, double(limit));
    return std::clamp(static_cast<int>(1000 / fps) - 2, 1, kMaximum);
}

// The mouse tells how far it moved since the last pass of the main loop. Rotating the map needs the way since the last picture.
struct Movement {
    int x = 0, y = 0, wheel = 0;
    Movement& operator+=(const Movement& m) { return x += m.x, y += m.y, wheel += m.wheel, *this; }
};

// How long the main thread sleeps instead of drawing. The end of a tick wakes it; between ticks it
// looks again at once, because the game needs a moment to finish the tick's follow-up commands.
inline std::int64_t nap(std::int64_t rest, bool inside_tick) { return std::min<std::int64_t>(rest, inside_tick ? 8 : 1); }

} // namespace v3mac::pace
