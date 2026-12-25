#pragma once
// The force fields of a level (RB_CylindricalForceActor, RB_RadialForceActor), as something that one point can ask: its place
// goes in, the push comes out. A loose thing and a particle ask the same function, as on the PC. World units.
#include <cmath>
#include <vector>

#include "me_parkour.h"

namespace amr {

class World;
struct Object;

struct MeCylinderField {
    Vec3 base;             // the middle of the lower end
    Vec3 axis;             // to the middle of the upper end
    float radius = 0, top_radius = 0;
    float radial = 0, rotational = 0, lift = 0;
    float falloff = 1;     // the share of the height where the lift begins to fall
    float escape = 0;      // `leaving`: what is faster than this is let go
    bool leaving = true;   // the radial part takes only what moves away from the axis, and is strongest at the edge
};

struct MeRoundField {
    Vec3 origin;
    float radius = 0, strength = 0;
    float swirl = 0;       // round the z axis, the same everywhere in the field
    bool linear = false;   // the strength falls to 0 at the radius
};

// 0x00ea79e0. False when the point is outside: no push.
inline bool me_field_push(const MeCylinderField& f, Vec3 at, Vec3 speed, Vec3* push) {
    *push = {};
    const float height = std::sqrt(f.axis.x * f.axis.x + f.axis.y * f.axis.y + f.axis.z * f.axis.z);
    if (height < .0001) return false;
    const float over = 1.f / height;
    const Vec3 a{f.axis.x * over, f.axis.y * over, f.axis.z * over};
    const float along = ((at.z - f.base.z) * a.z + (at.y - f.base.y) * a.y) + (at.x - f.base.x) * a.x;
    if (along < 0 || along > height) return false;
    const Vec3 out{at.x - (f.base.x + a.x * along), at.y - (f.base.y + a.y * along), at.z - (f.base.z + a.z * along)};
    const float share = over * along, wide = (f.top_radius - f.radius) * share + f.radius;
    const float away = std::sqrt(out.z * out.z + out.y * out.y + out.x * out.x);
    if (away > wide) return false;
    if (away > .0001) {
        const float one = 1.f / away, edge = away / wide, near = 1.f - edge;
        const Vec3 n{out.x * one, out.y * one, out.z * one};
        *push = {(n.y * a.z - n.z * a.y) * near * f.rotational, (n.z * a.x - n.x * a.z) * near * f.rotational,
                 (n.x * a.y - n.y * a.x) * near * f.rotational};
        float k = near;
        if (f.leaving) {
            const float leaves = (n.x * speed.x + n.z * speed.z) + n.y * speed.y;
            const bool held = leaves > .0001 && f.escape > std::sqrt(speed.z * speed.z + speed.y * speed.y + speed.x * speed.x);
            k = held ? edge : 0.f;
        }
        *push = {push->x + n.x * k * f.radial, push->y + n.y * k * f.radial, push->z + n.z * k * f.radial};
    }
    const float keep = share > f.falloff ? 1.f - (share - f.falloff) / (1.f - f.falloff) : 1.f;
    *push = {push->x + f.lift * a.x * keep, push->y + f.lift * a.y * keep, push->z + a.z * f.lift * keep};
    return true;
}

// 0x00ea6dd0
inline bool me_field_push(const MeRoundField& f, Vec3 at, Vec3 /*speed*/, Vec3* push) {
    *push = {};
    const Vec3 out{at.x - f.origin.x, at.y - f.origin.y, at.z - f.origin.z};
    const float away = std::sqrt(out.x * out.x + out.y * out.y + out.z * out.z);
    if (away > f.radius) return false;
    const Vec3 n = me_normalized(out);
    const float k = f.linear ? (1.f - away / f.radius) * f.strength : f.strength;
    *push = {n.x * k - n.y * f.swirl, n.y * k + n.x * f.swirl, n.z * k};
    return true;
}

// One field that is on, with the actor that makes it.
struct MeForceField {
    Object* actor = nullptr;
    bool round = false;
    bool bodies = false, cloth = false, particles = false;  // whom it is meant for
    uint32_t channels = 0;  // of the bodies that it takes, one bit for each ERBCollisionChannel
    MeCylinderField cylinder;
    MeRoundField ball;
    Vec3 low, high;         // the box round it, in the world

    // The force on a point, in the units of the actor. False outside.
    bool push(Vec3 at, Vec3 speed, Vec3* out) const { return round ? me_field_push(ball, at, speed, out) : me_field_push(cylinder, at, speed, out); }
};

// The fields that are on in this tick, 0x00ea8250 and 0x00ea7360. Read once a tick after the actors: bodies and particles ask
// the same list. A round field of the impulse kind is on for one tick and goes off by itself.
class MeForceFields {
public:
    void tick(World& world);
    const std::vector<MeForceField>& active() const { return active_; }
    void clear() { active_.clear(); }

private:
    std::vector<MeForceField> active_;
};

}  // namespace amr
