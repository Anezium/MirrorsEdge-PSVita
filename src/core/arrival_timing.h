// Exclusive wall time on the owner thread. Worker CPU time never enters this sum.
#pragma once

#include "activation_timing.h"
#include <array>
#include <string>
#include <cstddef>

namespace amr {
enum class ArrivalPhase : size_t {
    Read, Decompress, Link, Instantiate, Collision, BeginPlay, Kismet, Unload, Detach, GC, Other, Count
};

struct ArrivalTiming {
    using Phase = ArrivalPhase;
    std::array<uint64_t, size_t(Phase::Count)> us{};
    Phase phase = Phase::Other;
    uint64_t start, last;
    explicit ArrivalTiming(uint64_t now) : start(now), last(now) {}

    uint64_t operator[](Phase p) const { return us[size_t(p)]; }
    Phase enter(Phase next, uint64_t now) {
        const auto previous = phase;
        us[size_t(previous)] += now - last;
        last = now;
        phase = next;
        return previous;
    }
    uint64_t total() const { return last - start; }
};

// Every phase in microseconds, for the log (streaming.cpp).
std::string describe(const ArrivalTiming& timing);

inline thread_local ArrivalTiming* arrival_timing = nullptr;

class ArrivalTick {
    ArrivalTiming* previous_ = arrival_timing;
public:
    ArrivalTiming timing{activation_clock()};
    ArrivalTick() { arrival_timing = &timing; }
    ~ArrivalTick() { arrival_timing = previous_; }
    ArrivalTick(const ArrivalTick&) = delete;
    ArrivalTick& operator=(const ArrivalTick&) = delete;

    ArrivalTiming finish() {
        timing.enter(ArrivalPhase::Other, activation_clock());
        return timing;
    }
};

class ArrivalZone {
    ArrivalTiming* timing_ = arrival_timing;
    ArrivalPhase previous_ = ArrivalPhase::Other;
public:
    explicit ArrivalZone(ArrivalPhase phase) {
        if (timing_) previous_ = timing_->enter(phase, activation_clock());
    }
    ~ArrivalZone() {
        if (timing_) timing_->enter(previous_, activation_clock());
    }
    ArrivalZone(const ArrivalZone&) = delete;
    ArrivalZone& operator=(const ArrivalZone&) = delete;
};
}  // namespace amr
