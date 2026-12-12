#pragma once
#include <atomic>

namespace amr { namespace vita {
// Single display-callback producer, main-thread consumer. No allocation or file
// I/O on the presentation thread. Queue pending <=2; drain once per game frame.
struct PresentSample {
    unsigned frame, buffer, vcount, delta, valid, vsync;
    int set_rc, wait_rc;
    unsigned long long flip_us;
};
class PresentTiming {
public:
    void record(unsigned frame, unsigned buffer, unsigned vcount, bool vsync,
                int set_rc, int wait_rc, unsigned long long flip_us = 0) {
        const unsigned w = write_.load(std::memory_order_relaxed);
        const PresentSample sample{frame, buffer, vcount,
            have_previous_ ? vcount - previous_ : 0, unsigned(have_previous_),
            unsigned(vsync), set_rc, wait_rc, flip_us};
        previous_ = vcount; have_previous_ = true;
        if (w - read_.load(std::memory_order_acquire) == kCapacity) {
            dropped_.fetch_add(1, std::memory_order_relaxed); return;
        }
        samples_[w % kCapacity] = sample;
        write_.store(w + 1, std::memory_order_release);
    }
    bool take(PresentSample& sample) {
        const unsigned r = read_.load(std::memory_order_relaxed);
        if (r == write_.load(std::memory_order_acquire)) return false;
        sample = samples_[r % kCapacity];
        read_.store(r + 1, std::memory_order_release); return true;
    }
    unsigned dropped() const { return dropped_.load(std::memory_order_relaxed); }
private:
    static constexpr unsigned kCapacity = 16;
    PresentSample samples_[kCapacity]{};
    std::atomic<unsigned> write_{0}, read_{0}, dropped_{0};
    unsigned previous_ = 0;
    bool have_previous_ = false;
};
}}
