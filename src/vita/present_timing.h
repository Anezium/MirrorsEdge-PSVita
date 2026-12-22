#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>

namespace amr { namespace vita {
// The previous game tick estimates the time available for the next private
// slice. Record costs vary by phase. A whole publication can exceed the target.
struct ArrivalBudget {
    unsigned target_us = 1000, units = 512, cost_per_1024 = 4000;

    void sample(unsigned tick_us, unsigned stream_us, bool busy) {
        const auto rest = tick_us - std::min(tick_us, stream_us);
        target_us = std::clamp(30333u - std::min(30333u, rest), 1000u, 18000u);
        // Polls with no work tell us nothing about the cost of a record.
        if (busy && stream_us >= 500) {
            const auto measured = std::min<uint64_t>(100000, uint64_t(stream_us)*1024/units);
            cost_per_1024 = unsigned((cost_per_1024 + measured)/2);
        }
        const unsigned estimate = target_us*1024 / cost_per_1024;
        units = std::clamp(estimate, 512u, std::min(8192u, units*2));
    }
};

// A volume or checkpoint is an observable demand, not proof of a stalled pawn.
// Match only the first demand to the first visibility of this residency.
struct LevelDemand {
    uint64_t request = 0, visible = 0, needed = 0;
    bool reported = false;
    bool observe(uint64_t tick, bool requested, bool shown, bool required) {
        if (!requested && !shown && !required) {
            *this = {};
            return false;
        }
        if (requested && !request) request = tick;
        if (shown && !visible) visible = tick;
        if (required && !needed) needed = tick;
        if (reported || !needed || !visible) return false;
        reported = true;
        return true;
    }
    int64_t margin() const { return int64_t(needed) - int64_t(visible); }
};

// Only the submission owner touches this queue. A new exchange can start
// before the display callback has returned the previous zone's first frame.
struct ZoneTimings {
    struct Window {
        unsigned first = 0, last = 0, slow50 = 0, slow100 = 0, worst = 0;
        uint64_t request = 0, longest = 0;
        int from = 0, to = 0;
    };
    std::deque<Window> pending;
    uint64_t previous = 0;

    void begin(unsigned frame, uint64_t tick) {
        if (!pending.empty() && !pending.back().last) return;
        pending.emplace_back();
        pending.back().first = frame;
        pending.back().request = tick;
    }
    void publish(unsigned frame, int from, int to, uint64_t tick) {
        if (from == to) return;
        begin(frame, tick);
        auto& w = pending.back();
        w.last = frame;
        w.from = from;
        w.to = to;
    }
    bool shown(unsigned frame, uint64_t flip, Window& result) {
        const auto dt = previous && flip > previous ? flip-previous : 0;
        previous = flip;
        if (pending.empty() || frame < pending.front().first) return false;
        auto& w = pending.front();
        w.slow50 += dt > 50000;
        w.slow100 += dt > 100000;
        if (dt > w.longest) {
            w.longest = dt;
            w.worst = frame;
        }
        if (!w.last || frame < w.last) return false;
        result = w;
        pending.pop_front();
        return true;
    }
};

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
