// Owner-only activation diagnostics. Never used to choose logical scheduling.
#pragma once
#include <chrono>
#include <cstdint>
namespace amr {
inline uint64_t activation_clock() {
    return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
struct ActivationTiming {
    uint64_t default_resets = 0;
    uint64_t defaults = 0, callbacks = 0, collision_wait = 0, collision_adopt = 0;
};
inline ActivationTiming* activation_timing = nullptr;
struct ActivationScope {
    ActivationTiming value;
    ActivationTiming* previous = activation_timing;
    ActivationScope() { activation_timing = &value; }
    ~ActivationScope() { activation_timing = previous; }
};
struct ActivationCounter {
    uint64_t* total;
    uint64_t begin;
    explicit ActivationCounter(uint64_t* p) : total(p), begin(p ? activation_clock() : 0) {}
    ~ActivationCounter() { if (total) *total += activation_clock() - begin; }
};
}
