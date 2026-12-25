#pragma once
// Light of a mesh that the editor did not give a light map: doors, lifts and other moving actors.
//
// The PC lights them while it runs. A lighting channel decides which lights meet which mesh. With a
// DynamicLightEnvironment the lights are summed at the middle of the actor, one direction and one
// strength each, and a light must reach that point. Without one each pixel is lit by itself. A light
// that moves is never part of that sum: it lights each pixel, environment or not.
// An environment can also glow by itself, and a cheap one keeps only the mean of its light.
// The cook does this sum once, where the level places the actor, and stores it on the vertices.
#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <string>
#include <vector>

#include "core/particle_source.h"
#include "core/vm.h"
#include "core/ue_math.h"
#include "core/world.h"

namespace amr::me {

using Light3 = std::array<float,3>;

struct PlacedLight {
    enum class Kind { Point, Spot, Directional, Sky } kind = Kind::Point;
    Vec3 origin{}, direction{};  // direction: the way the light travels
    float radius = 0, falloff = 2, inner = 1, outer = 0;  // cone limits are cosines
    Light3 color{}, lower{};     // linear, brightness included; `lower` is the ground half of a sky light
    uint32_t channels = 0;       // for a direct meeting
    uint32_t composite = 0;      // for a light environment: CompositeDynamic stands for Dynamic
    bool shadows = false;
    bool movable = false;  // a lamp that rides with a lift: each point is lit by itself
};

struct LitActor {
    uint32_t channels = 0;
    bool environment = false;
    Vec3 centre{};
    Light3 glow{};  // AmbientGlow of its light environment: linear, from every side, with no lamp
    bool mean = false;  // the environment makes neither a lamp nor a harmonic light: only its mean is left
};

inline float dot3(const Vec3& a, const Vec3& b) { return a.x*b.x+a.y*b.y+a.z*b.z; }

// Light that arrives at a point, and the direction it comes from.
inline Light3 arriving(const PlacedLight& l, const Vec3& at, Vec3& from) {
    float gain = 1;
    if (l.kind == PlacedLight::Kind::Directional) from={-l.direction.x,-l.direction.y,-l.direction.z};
    else {
        const Vec3 d{l.origin.x-at.x,l.origin.y-at.y,l.origin.z-at.z};
        const float square = dot3(d,d), length = std::sqrt(square);
        from = length > 0 ? Vec3{d.x/length,d.y/length,d.z/length} : Vec3{0,0,1};
        gain = l.radius > 0 ? std::pow(std::max(0.f,1-square/(l.radius*l.radius)),l.falloff) : 0;
        if (l.kind == PlacedLight::Kind::Spot) {
            const float k = std::clamp((-dot3(from,l.direction)-l.outer)/std::max(1e-4f,l.inner-l.outer),0.f,1.f);
            gain *= k*k;
        }
    }
    return {l.color[0]*gain,l.color[1]*gain,l.color[2]*gain};
}

inline bool meets(const PlacedLight& l, const LitActor& a) {
    return ((a.environment && !l.movable ? l.composite : l.channels) & a.channels) != 0;
}

// `clear(from, to)` is true when nothing stands between two points.
template<class Clear>
Light3 mover_light(const std::vector<PlacedLight>& lights, const LitActor& actor, const Vec3& at,
                   const Vec3& normal, const Clear& clear) {
    const float up = .5f+.5f*normal.z;
    Light3 sum = actor.glow;
    if (actor.mean) for (auto& x : sum) x *= up;
    for (const auto& l : lights) {
        if (!meets(l,actor)) continue;
        const bool mean = actor.mean && !l.movable;
        const Vec3 point = actor.environment && !l.movable ? actor.centre : at;
        if (l.kind == PlacedLight::Kind::Sky) {
            for (int k=0;k<3;++k)
                sum[k]+=mean ? .5f*(l.color[k]+l.lower[k])*up : l.color[k]*up+l.lower[k]*(1-up);
            continue;
        }
        Vec3 from;
        const auto light = arriving(l,point,from);
        const float facing = mean ? .25f*up : dot3(normal,from);
        if (facing <= 0 || light[0]+light[1]+light[2] <= 0) continue;
        if (l.shadows && !clear(l,actor.centre)) continue;
        for (int k=0;k<3;++k) sum[k]+=light[k]*facing;
    }
    return sum;
}

// Can a ray from `a` to `b` touch the triangle? The ends do not count.
inline bool crosses(const Vec3& a, const Vec3& b, const Vec3& p, const Vec3& q, const Vec3& r) {
    const Vec3 d{b.x-a.x,b.y-a.y,b.z-a.z}, e{q.x-p.x,q.y-p.y,q.z-p.z}, f{r.x-p.x,r.y-p.y,r.z-p.z};
    const Vec3 h{d.y*f.z-d.z*f.y,d.z*f.x-d.x*f.z,d.x*f.y-d.y*f.x};
    const float det = dot3(e,h);
    if (std::abs(det) < 1e-6f) return false;
    const Vec3 s{a.x-p.x,a.y-p.y,a.z-p.z};
    const float u = dot3(s,h)/det;
    if (u < 0 || u > 1) return false;
    const Vec3 c{s.y*e.z-s.z*e.y,s.z*e.x-s.x*e.z,s.x*e.y-s.y*e.x};
    const float v = dot3(d,c)/det;
    if (v < 0 || u+v > 1) return false;
    const float t = dot3(f,c)/det;
    return t > 1e-3f && t < 1-1e-3f;
}

// The opaque walls of one level that do not move. They hide a lamp from a mesh and end a beam of light.
struct Casters {
    struct Caster { Vec3 lo, hi; size_t first, end; bool two_sided, flipped; };
    std::vector<Caster> casters;
    std::vector<Vec3> points;

    // `flipped`: the pose mirrors the mesh, so its triangles turn the other way.
    template<class Point>
    void add(size_t count, Point at, bool two_sided = false, bool flipped = false) {
        Caster c{{INFINITY, INFINITY, INFINITY}, {-INFINITY, -INFINITY, -INFINITY},
                 points.size(), points.size() + count, two_sided, flipped};
        for (size_t i = 0; i < count; ++i) {
            const auto p = at(i);
            c.lo = {std::min(c.lo.x, p.x), std::min(c.lo.y, p.y), std::min(c.lo.z, p.z)};
            c.hi = {std::max(c.hi.x, p.x), std::max(c.hi.y, p.y), std::max(c.hi.z, p.z)};
            points.push_back(p);
        }
        casters.push_back(c);
    }

    // Each triangle in the order that the scene draws it.
    template<class See> void triangles(See see) const {
        for (const auto& c : casters)
            for (size_t i = c.first; i < c.end; i += 3)
                see(points[i], points[i + (c.flipped ? 2 : 1)], points[i + (c.flipped ? 1 : 2)], c.two_sided);
    }

    bool blocked(const Vec3& a, const Vec3& b) const {
        const float from[] = {a.x, a.y, a.z}, to[] = {b.x, b.y, b.z};
        for (const auto& c : casters) {
            float enter = 0, leave = 1;
            const float lo[] = {c.lo.x, c.lo.y, c.lo.z}, hi[] = {c.hi.x, c.hi.y, c.hi.z};
            for (int k = 0; k < 3; ++k) {
                const float d = to[k]-from[k];
                if (std::abs(d) < 1e-6f) {
                    if (from[k] < lo[k] || from[k] > hi[k]) leave = -1;
                    continue;
                }
                const float s = (lo[k]-from[k])/d, t = (hi[k]-from[k])/d;
                enter = std::max(enter, std::min(s, t));
                leave = std::min(leave, std::max(s, t));
            }
            if (enter > leave) continue;
            for (size_t i = c.first; i < c.end; i += 3)
                if (crosses(a, b, points[i], points[i+1], points[i+2])) return true;
        }
        return false;
    }
};

// Only levels that can be visible with this mesh may contribute. Separate parts of a
// chapter can reuse a channel for unrelated sky lights. Count each level only once.
inline std::set<std::string> mover_levels(const std::vector<std::vector<std::string>>& zones,
                                          const std::string& level) {
    std::set<std::string> result;
    for (const auto& zone : zones)
        if (std::find(zone.begin(), zone.end(), level) != zone.end())
            result.insert(zone.begin(), zone.end());
    return result;
}

// Lighting channels are named bits of a struct. `composite` moves CompositeDynamic onto Dynamic,
// the way a light environment reads a light.
inline uint32_t lighting_channels(const Object* component, bool composite = false) {
    const auto* p = component && component->cls && component->props
        ? component->cls->find_prop(names().make("LightingChannels")) : nullptr;
    if (!p || p->pk != PropKind::Struct || !p->ref) return 0;
    const auto* type = static_cast<const Struct*>(p->ref);
    auto bit = [&](const char* name) {
        const auto* b = type->find_prop(names().make(name));
        return b && b->pk == PropKind::Bool ? b->bool_mask : 0u;
    };
    uint32_t bits = 0;
    std::memcpy(&bits,component->props+p->offset,std::min<size_t>(4,size_t(p->elem_size)));
    bits &= ~bit("bInitialized");
    if (composite) {
        const bool on = bits & bit("CompositeDynamic");
        bits = (bits & ~(bit("Dynamic") | bit("CompositeDynamic"))) | (on ? bit("Dynamic") : 0);
    } else bits &= ~bit("CompositeDynamic");
    return bits;
}

} // namespace amr::me
