#pragma once
#include "route.h"
#include <cstdio>
#include <array>
#include <map>
#include <set>

namespace route {
// One row on each transition and minute, plus a terminal row even on a timeout.
// Unknown metrics use -1. A reference comparison must preserve that distinction.
struct Report {
    int actors = 0, enemies = 0, scripts = 0, natives = 0, actions = 0, streaming = 0;
    int order = 0, frame = 0, zone = -1, hz;
    long long memory = -1, cdram = -1, heap = -1, gap = -1;
    std::string last;
    std::vector<std::string> expected;
    size_t reached = 0;
    FILE* out;
    using Pose = std::array<float,6>;
    std::map<std::string,Pose> initial;
    std::set<std::string> doors, lifts, moved;

    Report(FILE* file, int rate, const std::vector<Step>& steps, const std::string& start)
        : hz(rate), out(file) {
        if (!out) throw std::runtime_error("cannot create route table");
        for (auto& s : steps) if (s.op == "check" && (s.name == start || !expected.empty()))
            expected.push_back(s.name);
        std::fprintf(out,"frame\thz\tzone\tcheckpoint\tline\tx\ty\tz\tmove\torder_errors\tscripts\tnatives\tactions\tstreaming\tactors\tenemies\tdoors\tlifts\tmovers\tstalled_ms\tmemory_bytes\tdeaths\tplanned\tcdram_free\theap_used\tgap_us\tresult\n");
    }
    void track(const std::string& name, std::string kind, Pose pose) {
        auto [it, fresh] = initial.emplace(name,pose);
        if (fresh || moved.count(name)) return;
        bool changed = false;
        for (int i=0; i<6; ++i) changed |= std::abs(it->second[i]-pose[i]) > 1;
        if (!changed) return;
        moved.insert(name);
        for (auto& c : kind) if (c >= 'A' && c <= 'Z') c += 'a'-'A';
        if (kind.find("door") != std::string::npos) doors.insert(name);
        else if (kind.find("elev") != std::string::npos || kind.find("lift") != std::string::npos)
            lifts.insert(name);
    }
    bool checkpoint(const std::string& cp) {
        if (cp.empty() || cp == last) return false;
        last = cp;
        if (reached == expected.size() || cp != expected[reached]) ++order;
        else ++reached;
        return true;
    }
    bool failed(const Player& p) const {
        return !p.done() || !p.failure.empty() || order || reached != expected.size() ||
               scripts > 0 || natives > 0 || actions > 0 || streaming > 0 || actors <= 0 ||
               p.max_stale >= hz*5 || memory <= 0 || p.deaths != p.planned;
    }
    void row(const View& v, const Player& p, bool end) {
        std::fprintf(out,"%d\t%d\t%d\t%s\t%d\t%.1f\t%.1f\t%.1f\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%d\t%u\t%u\t%u\t%d\t%lld\t%d\t%d\t%lld\t%lld\t%lld\t%s\n",
            frame,hz,zone,v.checkpoint.c_str(),p.line(),v.x,v.y,v.z,v.move,order,scripts,natives,actions,
            streaming,actors,enemies,unsigned(doors.size()),unsigned(lifts.size()),unsigned(moved.size()),
            int(1000LL*p.max_stale/hz),memory,p.deaths,p.planned,cdram,heap,gap,
            !end ? "running" : failed(p) ? "fail" : "pass");
        std::fflush(out);
    }
};
} // namespace route
