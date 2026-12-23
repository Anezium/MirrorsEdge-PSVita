// A box swept against one convex hull, as FKConvexElem::LineCheck of the PC executable (41238, 00DD2000, box
// branch 00DD23B5..00DD2F3C, one axis 00DD1BD0) computes it. Written from the disassembly, for tests only.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

namespace hull_reference {
struct V { float x, y, z; };
inline V operator-(V a, V b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
inline V operator+(V a, V b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
inline V operator*(V a, float k) { return {a.x*k, a.y*k, a.z*k}; }
inline float dot(V a, V b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
inline V cross(V a, V b) { return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x}; }
inline V unit(V a) { const float q = dot(a, a); return q < 1e-8f ? V{0,0,0} : a * (1.f/std::sqrt(q)); }

struct Hull {
    std::vector<V> points, faces, edges;  // normals and directions of length 1, each once
};
struct Hit {
    enum Kind { Miss, Entry, Close, Inside } kind = Miss;
    float time = 1.f;
    V normal{0,0,0};
    float enter = -3.4e38f, leave = 3.4e38f;
};

inline Hit line_check(const Hull& hull, V start, V end, V extent) {
    Hit out;
    float enter = -3.4e38f, leave = 3.4e38f;
    V enter_normal{0,0,0}, exit_normal{0,0,0}, close_normal{0,0,0};
    bool close = false;
    // 00DD1EC0 and 00DD1BD0: clip the sweep to the slab of the grown hull along n. False: they never meet.
    const auto axis = [&](V n) {
        if (dot(n, n) < 1e-4f) return true;
        const float reach = std::fabs(n.x)*extent.x + std::fabs(n.y)*extent.y + std::fabs(n.z)*extent.z;
        float low = 3.4e38f, high = -3.4e38f;
        for (const V& p : hull.points) { const float d = dot(p, n); low = std::min(low, d); high = std::max(high, d); }
        low -= reach;
        high += reach;
        const float from = dot(start, n), speed = dot(end, n) - from;
        // 00DD1CF3..00DD1D85: less than .01 outside
        if (low > from && from > low - .01f) { close = true; close_normal = n * -1.f; }
        if (from > high && high + .01f > from) { close = true; close_normal = n; }
        if (std::fabs(speed) < 1e-8f) return !(low > from) && !(from > high);
        float in = (low - from) / speed, away = (high - from) / speed;
        V side = n * -1.f;
        if (!(speed > 0.f)) { std::swap(in, away); side = n; }
        if (in > enter) { enter = in; enter_normal = side; }
        if (leave > away) { leave = away; exit_normal = side * -1.f; }
        return !(enter > leave) && !(0.f > leave);
    };
    const V x{1,0,0}, y{0,1,0}, z{0,0,1};
    if (!axis(z) || !axis(x) || !axis(y)) return out;
    for (const V& n : hull.faces) if (!axis(n)) return out;
    for (const V& e : hull.edges)
        if (!axis(cross(x, e)) || !axis(cross(y, e)) || !axis(cross(z, e))) return out;
    out.enter = enter;
    out.leave = leave;
    const V dir = unit(end - start);
    const auto same = [](V a, V b) { return a.x == b.x && a.y == b.y && a.z == b.z; };
    // 00DD2910..00DD2C30: a start that close counts as contact at once, the normal leans back by .05
    if (close && (enter <= 1.f || same(close_normal, enter_normal) || same(close_normal, enter_normal * -1.f))) {
        out.kind = Hit::Close;
        out.time = 0.f;
        out.normal = unit(close_normal - dir * .05f);
        return out;
    }
    if (enter > 1.f) return out;
    if (enter >= 0.f) {
        out.kind = Hit::Entry;
        out.time = enter;
        out.normal = unit(enter_normal);
        return out;
    }
    // 00DD2C84..00DD2F3C: inside. A sweep that leaves by the nearer side passes.
    if (-enter > leave && dot(dir, unit(exit_normal)) > .9f) return out;
    out.kind = Hit::Inside;
    out.time = 0.f;
    out.normal = dir * -1.f;
    return out;
}
}  // namespace hull_reference
