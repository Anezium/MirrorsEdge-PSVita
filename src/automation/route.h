#pragma once

// No world access. Both games supply one observation and receive one controller sample.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <istream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace route {
enum class Key { None, Jump, Slide, Use, Attack };
struct Pad {
    int lx = 128, ly = 128, rx = 128, ry = 128;
    Key key = Key::None;
};
struct View {
    float x, y, z;
    int yaw, move;
    bool dead;
    std::string checkpoint;
};
struct Step {
    std::string op, name;
    float x = 0, y = 0, z = 0, radius = 0, seconds = 0;
    int line = 0;
};

inline std::vector<Step> read(std::istream& file) {
    std::vector<Step> steps;
    std::string line;
    int n = 0;
    while (std::getline(file, line)) {
        Step s;
        s.line = ++n;
        std::istringstream row(line.substr(0, line.find('#')));
        if (!(row >> s.op)) continue;
        bool valid = true;
        if (s.op == "wait" || s.op == "use" || s.op == "attack") row >> s.seconds;
        else if (s.op == "check" || s.op == "until") row >> s.name >> s.seconds;
        else if (s.op == "event") {
            row >> s.name >> s.seconds;
            valid = s.name == "ground" || s.name == "hang" || s.name == "interact";
        }
        else {
            valid = s.op == "run" || s.op == "enter" || s.op == "jump" || s.op == "slide" ||
                    s.op == "climb" || s.op == "barge" || s.op == "die" || s.op == "fatal_jump";
            row >> s.x >> s.y >> s.z >> s.radius >> s.seconds;
            valid &= s.radius > 0 && s.radius < 5000 && std::isfinite(s.x+s.y+s.z);
        }
        std::string extra;
        if (!valid || !row || !(s.seconds > 0 && s.seconds <= 900) || row >> extra ||
            steps.size() >= 4096 || s.name.size() > 63)
            throw std::runtime_error("invalid route line " + std::to_string(n));
        steps.push_back(s);
    }
    if (steps.empty() || steps.front().op != "check" || steps.back().op != "check" || file.bad())
        throw std::runtime_error("route must begin and end at a checkpoint");
    return steps;
}

class Player {
    std::vector<Step> path;
    size_t cursor = 0, restart = 0;
    int age = 0, hz, retries = 0, dead_ticks = 0, stale = 0;
    float best = 1e30f;
    bool dying = false;
    std::vector<bool> died;
    void seek(size_t at) {
        cursor = at;
        stale = age = 0;
        best = 1e30f;
    }
    static int axis(float value) {
        if (std::abs(value) < .02f) return 128;
        // Invert the pad's 30 percent dead zone.
        return 128 + int(std::copysign(39 + 88 * std::min(1.f, std::abs(value)), value));
    }
public:
    int deaths = 0, planned = 0, max_stale = 0;
    std::string failure;
    Player(std::vector<Step> steps, int rate, const std::string& start)
        : path(std::move(steps)), hz(rate), died(path.size()) {
        auto it = std::find_if(path.begin(), path.end(), [&](const Step& s) {
            return s.op == "check" && s.name == start;
        });
        if (it == path.end() || hz <= 0) throw std::runtime_error("invalid start or rate");
        cursor = restart = size_t(it - path.begin());
    }
    bool done() const { return cursor == path.size() || !failure.empty(); }
    int line() const { return cursor < path.size() ? path[cursor].line : 0; }
    const Step* step() const { return cursor < path.size() ? &path[cursor] : nullptr; }
    Pad tick(const View& v) { return tick(v, [](const std::string&) { return false; }); }
    template<class Ready>
    Pad tick(const View& v, Ready ready) {
        if (done()) return {};
        if (v.dead) {
            if (!dying) {
                ++deaths;
                dying = true;
                if (path[cursor].op == "die" || path[cursor].op == "fatal_jump") {
                    died[cursor] = true;
                    ++planned;
                } else if (++retries > 2) failure = "death limit";
            }
            if (++dead_ticks > 20*hz) failure = "respawn timeout";
            return {};
        }
        if (dying) {
            dying = false;
            dead_ticks = 0;
            // The game can award a checkpoint while the approach step is still active.
            // Always restart at the observed save, never request a checkpoint switch.
            for (size_t i=restart; i<path.size(); ++i)
                if (path[i].op == "check" && path[i].name == v.checkpoint) { restart = i; break; }
            seek(restart);
        }
        while (!done()) {
            const Step& s = path[cursor];
            const bool expired = age >= int(std::lround(s.seconds * hz));
            if (s.op == "until") {
                if (ready(s.name)) { seek(cursor+1); continue; }
            } else if (s.op == "event") {
                const int state = s.name == "ground" ? 1 : s.name == "hang" ? 3 : 39;
                if (v.move == state) { seek(cursor+1); continue; }
            } else if (s.op == "check") {
                if (v.checkpoint == s.name) {
                    if (cursor > restart) retries = 0;
                    restart = cursor;
                    seek(cursor+1);
                    continue;
                }
            } else if (s.op == "wait" || s.op == "use" || s.op == "attack") {
                if (expired) { seek(cursor+1); continue; }
                ++age;
                Pad p;
                if (s.op == "use") p.key = Key::Use;
                if (s.op == "attack") p.key = Key::Attack;
                return p;
            } else {
                const float dx = s.x-v.x, dy = s.y-v.y, dz = s.z-v.z;
                const float dist = std::sqrt(dx*dx+dy*dy+dz*dz);
                if (died[cursor] || (s.op != "die" && s.op != "fatal_jump" && dist <= s.radius)) {
                    seek(cursor+1);
                    continue;
                }
                if (!expired) {
                    // Holding the planned hazard is progress until its deadline.
                    // Still fail an approach stuck outside the specified radius.
                    // Door traversal has a separate time limit and wait log.
                    if (s.op == "enter" || dist <= s.radius || dist < best-5) { best = dist; stale = 0; }
                    else max_stale = std::max(max_stale, ++stale);
                    const float turn = std::remainder(std::atan2(dy,dx) - v.yaw * .00009587379924f, 6.283185307f);
                    Pad p;
                    p.rx = axis(turn * 5.f);
                    p.lx = axis(std::sin(turn));
                    p.ly = axis(-std::cos(turn));
                    if ((s.op == "jump" || s.op == "fatal_jump") && age < hz/2) p.key = Key::Jump;
                    if (s.op == "climb" && age % (hz/2+1) != hz/2) p.key = Key::Jump;
                    if (s.op == "slide") p.key = Key::Slide;
                    if (s.op == "barge" && age % (hz/3+1) == 0) p.key = Key::Attack;
                    ++age;
                    return p;
                }
            }
            if (expired) failure = "timeout line " + std::to_string(s.line);
            ++age;
            return {};
        }
        return {};
    }
};
} // namespace route
