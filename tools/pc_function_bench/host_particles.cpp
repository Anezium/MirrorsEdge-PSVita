// Particles that meet the world (core/particle_collision.cpp).
#include "core/particle_collision.h"
#include "core/particle_cylinder.h"
#include "core/world.h"
#include "host.h"

using namespace amr;
using namespace amr::particles;
using pcbench::Bench;

namespace {
std::string at(const std::string& name, int byte) { return name + "+" + std::to_string(byte); }
Vec3 three(Bench& b, const std::string& name, int byte = 0) {
    return {b.number(at(name, byte)), b.number(at(name, byte + 4)), b.number(at(name, byte + 8))};
}
void put(Bench& b, const std::string& name, int byte, Vec3 v) {
    b.number(at(name, byte)) = v.x, b.number(at(name, byte + 4)) = v.y, b.number(at(name, byte + 8)) = v.z;
}
const pcbench::Register meets("particle_meets", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto *self = b.object("self"), *comp = b.object("comp"), *owner = b.object("owner");
        const CollisionRules rules{w.get_byte(self, "CollisionCompletionOption"), w.get_bool(self, "bPawnsDoNotDecrementCount"),
                                   w.get_bool(self, "bOnlyVerticalNormalsDecrementCount"), w.get_float(self, "DirScalar"),
                                   w.get_float(self, "VerticalFudgeFactor")};
        CollisionSpace space;
        space.local = b.loose("required+92") & 1;
        const Vec3 own = w.get_vec(comp, "Scale3D"), drawn = w.get_vec(owner, "DrawScale3D");
        const float s = w.get_float(comp, "Scale"), t = w.get_float(owner, "DrawScale");
        space.scale = {own.x * s, own.y * s, own.z * s};  // as ParticleLife::tick_component makes it
        if (!w.get_bool(comp, "AbsoluteScale"))
            space.scale = {space.scale.x * (drawn.x * t), space.scale.y * (drawn.y * t), space.scale.z * (drawn.z * t)};
        std::memcpy(space.world, comp->props + w.prop_of(comp, "LocalToWorld")->offset, sizeof space.world);
        for (int k = 0; k < 16; ++k) space.inverse[k / 4][k % 4] = b.number(at("back", 4 * k));
        CollidingParticle p;
        p.old = three(b, "data", 0), p.location = three(b, "data", 0x10), p.base_velocity = three(b, "data", 0x20);
        p.velocity = three(b, "data", 0x30), p.size = three(b, "data", 0x50), p.mesh_rate = three(b, "data", 0xA0);
        p.relative = b.number("data+12"), p.rotation_rate = b.number("data+60"), p.flags = b.loose("data+92");
        p.damping = three(b, "data", 0x80), p.damping_rotation = three(b, "data", 0x8C);
        p.left = int32_t(b.loose("data+152")), p.delay = b.number("data+156");
        CollisionRay ray;
        const bool asks = collision_ray(p, rules, space, b.number("dt"), &ray);
        b.loose("data+92") = p.flags;
        if (!asks) return;
        b.loose("ray.asked") = 1;
        put(b, "ray.start", 0, ray.from), put(b, "ray.end", 0, ray.end);
        if (!(b.loose("hit") & 1)) return;
        b.event("sound");
        const auto result = collide(p, rules, space, ray, {three(b, "normal"), b.number("time"), (b.loose("pawn") & 1) != 0});
        if (result.killed) --b.loose("emit+196");
        if (result.bounced && w.get_bool(self, "bApplyPhysics") && (b.loose("thing") & 1)) {
            const float mass = b.number("mass");
            put(b, "push", 0, {result.push.x * mass, result.push.y * mass, result.push.z * mass});
        }
        put(b, "data", 0x10, p.location), put(b, "data", 0x20, p.base_velocity), put(b, "data", 0x30, p.velocity);
        if (b.loose("emit+320")) put(b, "data", 0xA0, p.mesh_rate);
        b.number("data+60") = p.rotation_rate, b.loose("data+92") = p.flags, b.loose("data+152") = uint32_t(p.left);
    };
});
const pcbench::Register sounds("particle_sound", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto* self = b.object("self");
        if (!w.get_bool(self, "bPlaySoundOnCollision") || !b.loose("acts")) return;
        auto* cue = landing_sound(w, b.loose("meets") ? b.object("met") : nullptr, w.get_object(self, "DefaultImpactMaterial"),
                                  w.get_byte(self, "ParticleType"));
        if (!cue) return;
        for (int i = 0; i < 12; ++i)
            if (b.object("cue" + std::to_string(i)) == cue) b.loose("cue") = uint32_t(i + 1);
        put(b, "place", 0, three(b, "hit", 8));
    };
});
// As the birth of both particle runtimes: the pose is a matrix here, the sum of a row vector is the PC's.
const pcbench::Register cylinder("particle_cylinder", [](Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto *self = b.object("self"), *comp = b.object("comp");
        const CylinderRules rules{w.get_byte(self, "HeightAxis"), w.get_bool(self, "SurfaceOnly"), w.get_bool(self, "RadialVelocity")};
        const Vec3 centre = three(b, "centre");
        Vec3 offset = cylinder_offset(three(b, "unit"), centre, b.number("StartRadius"), b.number("StartHeight"), rules);
        if (!(b.loose("required+92") & 1)) {
            float m[4][4];
            std::memcpy(m, comp->props + w.prop_of(comp, "LocalToWorld")->offset, sizeof m);
            const Vec3 v = offset;
            offset = {(v.z * m[2][0] + v.y * m[1][0]) + v.x * m[0][0], (v.x * m[0][1] + v.z * m[2][1]) + v.y * m[1][1],
                      (v.x * m[0][2] + v.z * m[2][2]) + v.y * m[1][2]};
        }
        const auto plus = [&](int at, Vec3 v) {
            const Vec3 old = three(b, "data", at);
            put(b, "data", at, {old.x + v.x, old.y + v.y, old.z + v.z});
        };
        plus(0x10, offset);
        if (!w.get_bool(self, "Velocity")) return;
        const Vec3 v = cylinder_speed(offset, centre, rules);
        const float s = b.number("VelocityScale");
        plus(0x20, {v.x * s, v.y * s, v.z * s}), plus(0x30, {v.x * s, v.y * s, v.z * s});
    };
});
}  // namespace
