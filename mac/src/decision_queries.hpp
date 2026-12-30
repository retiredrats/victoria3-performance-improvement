#pragma once
#include <array>
#include <cstdint>

namespace v3mac::decisions {
using Ptr = const void*;

// Records belong to a single worker and a single synchronous read-only pass.
// Use the full key to disambiguate collisions. No game objects are retained
// by ownership, and a new epoch never consults values from the previous one.
template<class T, unsigned Bits>
class Table {
    struct Slot { Ptr first, second; std::uint64_t generation; std::uint32_t mode; T value; };
    std::array<Slot, 1U << Bits> slots_{};
public:
    template<class Get>
    T get(std::uint64_t epoch, Ptr first, Ptr second, std::uint32_t mode, bool& hit, Get native) {
        hit = false;
        if (!epoch || !first) return native();
        const auto h = (std::uintptr_t(first) * 0x9e3779b97f4a7c15ULL ^ std::uintptr_t(second) ^ mode);
        auto& s = slots_[(h * 0xd6e8feb86659fd93ULL) >> (64 - Bits)];
        if (s.generation == epoch && s.first == first && s.second == second && s.mode == mode) {
            hit = true;
            return s.value;
        }
        const auto result = native();
        s = {first, second, epoch, mode, result};
        return result;
    }
};

// Re-entrant game jobs can run on an already occupied worker. Suspend the
// outer pass and invalidate its answers on both sides of a nested call.
struct Window {
    std::uint64_t serial = 0;
    unsigned depth = 0;
    bool enabled = false;
    std::uint64_t epoch() const { return depth == 1 && enabled ? serial : 0; }

    struct Scope {
        Window& window;
        const bool previous;
        Scope(Window& w, bool allow) : window(w), previous(w.enabled) {
            ++w.serial;
            ++w.depth;
            w.enabled = allow;
        }
        Scope(const Scope&) = delete;
        ~Scope() { ++window.serial; --window.depth; window.enabled = previous; }
    };
};
} // namespace v3mac::decisions
