// The clocks of a scene: raised when it opens, put back when it closes. The program gives the console's
// functions, a test on the host gives its own.
#pragma once
#include <cstdio>

namespace amr::vita {

struct ClockPort {
    int (*get)();
    int (*set)(int);
};
struct ClockPorts {
    ClockPort arm, bus, gpu, xbar;
};

// Request the maximum application clocks. ScePower rejects a 222 MHz GPU
// crossbar (rc -2144665600, left at 111); 166 is the highest accepted step.
// Restore the previous settings before idling, including on setup failures.
class SceneClocks {
public:
    SceneClocks(std::FILE* f, const ClockPorts& ports, bool arm_333)
        : clocks{{"arm", ports.arm, 444, 0}, {"bus", ports.bus, 222, 0}, {"gpu", ports.gpu, 222, 0}, {"xbar", ports.xbar, 166, 0}}, file(f) {
        // A tick that waits on memory hardly slows down with the processor.
        if (arm_333) clocks[0].target = 333;
        for (auto& c : clocks) c.original = c.port.get();
        for (auto& c : clocks) {
            const bool lower = arm_333 && c.original > c.target;
            const int rc = c.original > 0 && (c.original < c.target || lower) ? c.port.set(c.target) : 0;
            std::fprintf(file, "clock %s before %d target %d rc %d actual %d MHz\n",
                         c.name, c.original, c.target, rc, c.port.get());
        }
    }
    ~SceneClocks() {
        for (auto& c : clocks) {
            const int rc = c.original > 0 && c.port.get() != c.original ? c.port.set(c.original) : 0;
            std::fprintf(file, "clock %s restore rc %d actual %d MHz\n", c.name, rc, c.port.get());
        }
    }
    SceneClocks(const SceneClocks&) = delete;
    SceneClocks& operator=(const SceneClocks&) = delete;

private:
    struct Clock {
        const char* name;
        ClockPort port;
        int target, original;
    };
    Clock clocks[4];
    std::FILE* file;
};

}  // namespace amr::vita
