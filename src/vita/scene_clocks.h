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
    void (*wait_us)(unsigned) = nullptr;
};

// Request the maximum application clocks. ScePower rejects a 222 MHz GPU
// crossbar (rc -2144665600, left at 111); 166 is the highest accepted step.
// Restore the previous settings before idling, including on setup failures.
//
// A clock that reads its target may not run at it: a title that leaves the GPU
// at 222 MHz makes the next program read 222 and draw 40 % slower until the
// clock changes. Step down first where possible. The bus stays at 222 MHz
// even when ScePower reports success for 166 MHz.
class SceneClocks {
public:
    SceneClocks(std::FILE* f, const ClockPorts& ports, bool arm_333)
        : clocks{{"arm", ports.arm, 444, 333, 333}, {"bus", ports.bus, 222, 0, 222},
                 {"gpu", ports.gpu, 222, 111, 111}, {"xbar", ports.xbar, 166, 111, 111}},
          file(f), wait_us(ports.wait_us) {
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
            const int actual = read_back(c, c.restore, rc);
            std::fprintf(file, "clock %s restore rc %d actual %d MHz\n", c.name, rc, actual);
            check(c, c.restore, rc, actual);
        }
    }
    SceneClocks(const SceneClocks&) = delete;
    SceneClocks& operator=(const SceneClocks&) = delete;

private:
    struct Clock {
        const char* name;
        ClockPort port;
        int target;
        int step;     // below the target, or zero to request the target directly
        int restore;  // the console's own value at a normal start, or what this scene found below the target
        int before = 0;
    };
    int read_back(const Clock& c, int asked, int rc) const {
        int actual = c.port.get();
        // The first step on two direct boots settled at 17 and 47.687 ms.
        // Read until the change is visible, without reissuing the request.
        if (&c == &clocks[2] && rc == 0 && wait_us && actual != asked) {
            const int attempts = c.before == c.target && asked == c.step ? 100 : 33;
            for (int i = 0; i < attempts; ++i) {
                wait_us(1000);
                actual = c.port.get();
                if (actual == asked) break;
            }
        }
        return actual;
    }
    void raise() {
        for (auto& c : clocks) {
            // Establish this process's target before stepping down on direct boot.
            if (&c == &clocks[2] && c.before == c.target) {
                const int rc = c.port.set(c.target);
                const int actual = read_back(c, c.target, rc);
                std::fprintf(file, "clock gpu inherited %d rc %d actual %d MHz\n", c.target, rc, actual);
                check(c, c.target, rc, actual);
            }
            if (c.step > 0) {
                const int down = c.port.set(c.step);
                const int actual = read_back(c, c.step, down);
                std::fprintf(file, "clock %s step %d rc %d actual %d MHz\n", c.name, c.step, down, actual);
                check(c, c.step, down, actual);
            }
            const int rc = c.port.set(c.target);
            const int actual = read_back(c, c.target, rc);
            std::fprintf(file, "clock %s before %d target %d rc %d actual %d MHz\n", c.name, c.before, c.target, rc, actual);
            check(c, c.target, rc, actual);
        }
    }
    void check(const Clock& c, int asked, int rc, int now) {
        if (rc < 0 || now != asked)
            std::fprintf(file, "ERROR clock %s: %d MHz refused, rc %d, now %d MHz\n", c.name, asked, rc, now);
    }
    Clock clocks[4];
    std::FILE* file;
    void (*wait_us)(unsigned);
};

}  // namespace amr::vita
