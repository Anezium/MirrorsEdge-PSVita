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
//
// A clock that reads its target may not run at it: a title that leaves the GPU
// at 222 MHz makes the next program read 222 and draw 40 % slower until the
// clock changes. So each clock goes to a lower step first, then to its target.
class SceneClocks {
public:
    SceneClocks(std::FILE* f, const ClockPorts& ports, bool arm_333)
        : clocks{{"arm", ports.arm, 444, 333, 333}, {"bus", ports.bus, 222, 166, 222},
                 {"gpu", ports.gpu, 222, 166, 111}, {"xbar", ports.xbar, 166, 111, 111}}, file(f) {
        for (auto& c : clocks) {
            const int before = c.port.get();
            // The highest step was left there by another program: the next one must not find it.
            if (before > 0 && before < c.target) c.restore = before;
            c.before = before;
        }
        // A tick that waits on memory hardly slows down with the processor.
        if (arm_333) clocks[0].target = 333, clocks[0].step = 222;
        raise();
    }
    ~SceneClocks() {
        for (auto& c : clocks) {
            const int rc = c.port.set(c.restore);
            std::fprintf(file, "clock %s restore rc %d actual %d MHz\n", c.name, rc, c.port.get());
            check(c, c.restore, rc);
        }
    }
    SceneClocks(const SceneClocks&) = delete;
    SceneClocks& operator=(const SceneClocks&) = delete;

private:
    struct Clock {
        const char* name;
        ClockPort port;
        int target;
        int step;     // accepted, below the target
        int restore;  // the console's own value at a normal start, or what this scene found below the target
        int before = 0;
    };
    void raise() {
        for (auto& c : clocks) {
            const int down = c.port.set(c.step);
            std::fprintf(file, "clock %s step %d rc %d actual %d MHz\n", c.name, c.step, down, c.port.get());
            check(c, c.step, down);
            const int rc = c.port.set(c.target);
            std::fprintf(file, "clock %s before %d target %d rc %d actual %d MHz\n", c.name, c.before, c.target, rc, c.port.get());
            check(c, c.target, rc);
        }
    }
    void check(const Clock& c, int asked, int rc) {
        const int now = c.port.get();
        if (rc < 0 || now != asked)
            std::fprintf(file, "ERROR clock %s: %d MHz refused, rc %d, now %d MHz\n", c.name, asked, rc, now);
    }
    Clock clocks[4];
    std::FILE* file;
};

}  // namespace amr::vita
