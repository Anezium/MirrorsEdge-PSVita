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
enum class Key { None, Jump, Slide, Use, Attack, Skip };  // Skip: the button that skips a film
struct Pad {
    int lx = 128, ly = 128, rx = 128, ry = 128;
    Key key = Key::None;
};
struct View {
    float x, y, z;
    int yaw, move;
    bool dead;
    std::string checkpoint;
    int pitch = 0;
    bool film = false;  // a film that the player may skip is playing, see Player::needs_film
    bool complete = false;  // the chapter is over and the screen that says so is up
    float lean = 0;     // on a beam: how far she leans, -1 to 1. She falls after she stays at one of the ends
};
struct Step {
    std::string op, name;
    float x = 0, y = 0, z = 0, radius = 0, seconds = 0, pitch = 0;
    int line = 0;
    bool resumed = false;  // check: the game does not award it after a resume at the check before
};

// The checkpoint that a run from this start may go without, or none.
inline std::string absent_after_resume(const std::vector<Step>& steps, const std::string& start) {
    const Step* before = nullptr;
    for (const auto& s : steps) {
        if (s.op != "check") continue;
        if (before && before->name == start) return s.resumed ? s.name : "";
        before = &s;
    }
    return "";
}

// Optional QA prefix. Older players reject the directive instead of silently
// measuring a full chapter. Keep the whole route for resume and death handling.
struct Window {
    std::string start;
    int frames = 0;
    std::string chapter = "SP01b";  // the line "chapter ID" before everything else names another one
};

inline std::vector<Step> read(std::istream& file, Window* window = nullptr) {
    if (window) *window = {};
    std::vector<Step> steps;
    std::string line;
    int n = 0;
    while (std::getline(file, line)) {
        Step s;
        s.line = ++n;
        std::istringstream row(line.substr(0, line.find('#')));
        if (!(row >> s.op)) continue;
        if (window && s.op == "chapter" && steps.empty() && !window->frames) {
            std::string extra;
            if (!(row >> window->chapter) || window->chapter.size() > 8 || row >> extra)
                throw std::runtime_error("invalid route chapter");
            continue;
        }
        if (window && s.op == "window" && steps.empty() && !window->frames) {
            int seconds;
            std::string extra;
            if (!(row >> window->start >> seconds) || seconds < 1 || seconds > 3600 || row >> extra)
                throw std::runtime_error("invalid route window");
            window->frames = 30 * seconds;
            continue;
        }
        bool valid = true;
        if (s.op == "wait" || s.op == "use" || s.op == "attack") row >> s.seconds;
        else if (s.op == "check") {
            row >> s.name >> s.seconds;
            std::string word;
            if (row && row >> word) s.resumed = valid = word == "resumed";
            else if (row.eof() && s.seconds > 0) row.clear();
        }
        else if (s.op == "until") row >> s.name >> s.seconds;
        else if (s.op == "face") {
            row >> s.x >> s.y >> s.seconds;
            valid = std::isfinite(s.x) && std::isfinite(s.y);
        }
        else if (s.op == "event") {
            row >> s.name >> s.seconds;
            valid = s.name == "ground" || s.name == "hang" || s.name == "interact" || s.name == "film" ||
                    s.name == "complete";
        }
        else if (s.op == "skip") s.seconds = 2;  // for the film to end
        else if (s.op == "look") {
            int ticks = 0;
            row >> s.pitch >> ticks;
            s.seconds = float(ticks) / 30;
            valid = std::abs(s.pitch) >= 1 && std::abs(s.pitch) < 90;
            if (row && !row.eof() && !(row >> std::ws).eof()) {
                row >> s.x >> s.y >> s.z >> s.radius;
                valid &= s.radius > 0 && s.radius < 5000 && std::isfinite(s.x+s.y+s.z);
            }
        }
        else {
            valid = s.op == "run" || s.op == "enter" || s.op == "jump" || s.op == "slide" ||
                    s.op == "climb" || s.op == "mount" || s.op == "barge" || s.op == "die" || s.op == "fatal_jump";
            row >> s.x >> s.y >> s.z >> s.radius >> s.seconds;
            valid &= s.radius > 0 && s.radius < 5000 && std::isfinite(s.x+s.y+s.z);
        }
        std::string extra;
        if (!valid || !row || !(s.seconds > 0 && s.seconds <= 900) || row >> extra ||
            steps.size() >= 4096 || s.name.size() > 63)
            throw std::runtime_error("invalid route line " + std::to_string(n));
        steps.push_back(s);
    }
    if (steps.empty() || steps.front().op != "check" || file.bad() ||
        (steps.back().op != "check" && steps.back().name != "complete"))
        throw std::runtime_error("route must begin at a checkpoint and end at one or with the chapter");
    if (window && window->frames && std::none_of(steps.begin(), steps.end(), [&](const Step& s) {
            return s.op == "check" && s.name == window->start;
        })) throw std::runtime_error("unknown route checkpoint");
    return steps;
}

class Player {
    std::vector<Step> path;
    size_t cursor = 0, restart = 0;
    int age = 0, phase = 0, hz, retries = 0, dead_ticks = 0, stale = 0;
    float best = 1e30f;
    bool dying = false;
    std::string absent;
    std::vector<bool> died;
    void seek(size_t at) {
        cursor = at;
        stale = age = phase = 0;
        best = 1e30f;
    }
    static int axis(float value) {
        if (std::abs(value) < .02f) return 128;
        // Invert the pad's 30 percent dead zone.
        return 128 + int(std::copysign(39 + 88 * std::min(1.f, std::abs(value)), value));
    }
    static constexpr float kRadians = .00009587379924f;
    static float turn_to(float dx, float dy, int yaw) {
        return std::remainder(std::atan2(dy,dx) - yaw * kRadians, 6.283185307f);
    }
    static Pad toward(float dx, float dy, int yaw) {
        const float turn = turn_to(dx,dy,yaw);
        Pad p;
        p.rx = axis(turn * 5.f);
        p.lx = axis(std::sin(turn));
        p.ly = axis(-std::cos(turn));
        return p;
    }
    void fail(const char* reason) { failure = std::string(reason) + " line " + std::to_string(line()); }
    // Press the button once, as a tap, then wait for the film to end.
    bool skip(const View& v, Pad& p) {
        if (!phase) {
            if (!v.film) { fail("no film to skip"); return true; }
            phase = 1;
        }
        const int tap = std::max(1,hz/15);
        if (age < tap) p.key = Key::Skip;
        else if (!v.film) { seek(cursor+1); return false; }
        else if (age >= 2*hz) { fail("the film goes on"); return true; }
        ++age;
        return true;
    }
    // Phases: turn the view to the pitch, hold it, bring it back to level.
    bool look(const Step& s, const View& v, Pad& p) {
        const float error = std::remainder((phase == 2 ? 0 : s.pitch * .01745329252f) - v.pitch * kRadians, 6.283185307f);
        const bool there = std::abs(error) < .035f;
        if (phase == 0 && there) { phase = 1; age = 0; }
        if (phase == 1 && age >= int(std::lround(s.seconds * hz))) { phase = 2; age = 0; return look(s,v,p); }
        if (phase == 2 && there) { seek(cursor+1); return false; }
        if (phase != 1 && age >= 2*hz) { fail(phase ? "the view does not come back to level" : "the view does not reach the pitch"); return true; }
        const float dx = s.x-v.x, dy = s.y-v.y, dz = s.z-v.z;
        if (s.radius > 0 && dx*dx+dy*dy+dz*dz > s.radius*s.radius) p = toward(dx,dy,v.yaw);
        p.ry = axis(-error * 5.f);
        ++age;
        return true;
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
        absent = absent_after_resume(path,start);
    }
    bool done() const { return cursor == path.size() || !failure.empty(); }
    int line() const { return cursor < path.size() ? path[cursor].line : 0; }
    // Looking for a film costs a search. Observe it only for a step that asks.
    bool needs_film() const {
        return !done() && (path[cursor].op == "skip" || path[cursor].name == "film" ||
                           (cursor+1 < path.size() && path[cursor+1].op == "skip"));
    }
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
                if (s.name == "film" ? v.film : s.name == "complete" ? v.complete : v.move == state) { seek(cursor+1); continue; }
            } else if (s.op == "face") {
                // Turn in place before Use, even when the approach was a strafe.
                const float turn = turn_to(s.x-v.x,s.y-v.y,v.yaw);
                if (std::abs(turn) <= .045f) { seek(cursor+1); continue; }
                if (!expired) {
                    ++age;
                    Pad p;
                    p.rx = axis(turn * 5.f);
                    return p;
                }
            } else if (s.op == "check") {
                if (v.checkpoint == s.name) {
                    if (cursor > restart) retries = 0;
                    restart = cursor;
                    seek(cursor+1);
                    continue;
                }
                if (expired && s.name == absent) { seek(cursor+1); continue; }
            } else if (s.op == "skip" || s.op == "look") {
                Pad p;
                if (s.op == "skip" ? skip(v,p) : look(s,v,p)) return failure.empty() ? p : Pad{};
                continue;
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
                // A pass through the air does not count as being up there.
                const bool there = dist <= s.radius && (s.op != "mount" || v.move == 1 || v.move == 15);
                if (died[cursor] || (s.op != "die" && s.op != "fatal_jump" && there)) {
                    seek(cursor+1);
                    continue;
                }
                if (!expired) {
                    // Holding the planned hazard is progress until its deadline.
                    // Still fail an approach stuck outside the specified radius.
                    // Door traversal has a separate time limit and wait log.
                    if (s.op == "enter" || dist <= s.radius || dist < best-5) { best = dist; stale = 0; }
                    else max_stale = std::max(max_stale, ++stale);
                    Pad p = toward(dx,dy,v.yaw);
                    if ((s.op == "jump" || s.op == "fatal_jump") && age < hz/2) p.key = Key::Jump;
                    if ((s.op == "climb" || s.op == "mount") && age % (hz/2+1) != hz/2) p.key = Key::Jump;
                    if (s.op == "slide") p.key = Key::Slide;
                    if (s.op == "barge" && age % (hz/3+1) == 0) p.key = Key::Attack;
                    // On a beam the side stick corrects the lean. The game itself keeps her on the middle line.
                    if (v.move == 29) p.lx = axis(v.lean * -4.f);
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
