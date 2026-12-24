#include "me_ragdoll.h"

#include <algorithm>
#include <cctype>
#include <cmath>

#include "animtree.h"
#include "me_trace.h"
#include "natives_engine.h"
#include "particle_source.h"
#include "world.h"

namespace amr {
namespace {

// UE3 world units per physics metre, SDK skin width and the default
// wake counter (PC 0x00abfcc7, 0x00bda1b8). Keep world positions relative
// to the mesh at handoff for sub-centimetre precision on the large roofs.
constexpr float kUnits = 50.f;
constexpr float kSkinWidth = .025f * kUnits;
constexpr float kWakeSeconds = .4f;
constexpr int kPasses = 8;
// The masses here come from volumes in world units. The PC measures them in physics metres before it raises them to .75:
// 1 / (50^3)^.75. Only an impulse needs the difference.
constexpr float kMass = 1.f / 6647.8705f;

Vec3 add(Vec3 a, Vec3 b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
Vec3 mul(Vec3 a, float s) { return {a.x*s, a.y*s, a.z*s}; }
float dot(Vec3 a, Vec3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
float square(Vec3 a) { return dot(a, a); }
Vec3 unit(Vec3 a) { return mul(a, 1.f / std::sqrt(std::max(square(a), 1.e-12f))); }
Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x};
}
Quat inverse(Quat q) { return {-q.x, -q.y, -q.z, q.w}; }
Vec3 angle_delta(Quat q) { return mul({q.x, q.y, q.z}, q.w < 0.f ? -2.f : 2.f); }

bool mesh_frame(World& w, Object* component, const SkelMesh& mesh, BoneXform& frame) {
    const auto* r = mesh.rot_origin;
    Mat4 m;
    if (!animtree_mesh_matrix(w, component, mesh.mesh_origin, {r[0],r[1],r[2]}, m)) return false;
    const Vec3 x{m.m[0],m.m[1],m.m[2]}, y{m.m[4],m.m[5],m.m[6]}, z{m.m[8],m.m[9],m.m[10]};
    // The prologue's physics bodies are authored at unit pawn scale.
    if (std::abs(square(x)-1) > .001f || std::abs(square(y)-1) > .001f || std::abs(square(z)-1) > .001f)
        return false;
    frame = {quat_from_axes(x,y), {m.m[12],m.m[13],m.m[14]}};
    return true;
}

bool same_name(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](unsigned char x, unsigned char y) {
        return std::tolower(x) == std::tolower(y);
    });
}

float half_tangent(float degrees) {
    return std::tan(std::clamp(degrees, 0.f, 179.99f) * .00872664626f);
}

}  // namespace

bool MeRagdoll::Body::read(Object* setup) {
    auto* material = apt::property(setup, "PhysMaterial").object();
    auto value = [&](const char* name, float fallback) {
        return apt::property(material, name).as<float>(PropKind::Float, fallback);
    };
    friction = value("Friction", .7f);
    restitution = value("Restitution", .3f);
    linear_damping = value("LinearDamping", .01f);
    angular_damping = value("AngularDamping", 0.f);
    const bool sensitive = apt::property(setup, "SleepFamily").as<uint8_t>(PropKind::Byte) == 1;
    sleep_energy = (sensitive ? .01f : .5f) * kUnits * kUnits;
    auto geom = apt::property(setup, "AggGeom");
    float volume = 0, inertia = 0;
    for (bool box : {true, false}) {
        auto elements = geom.field(box ? "BoxElems" : "SphylElems");
        for (int i = 0; i < elements.array().num; ++i) {
            auto el = elements.element(i);
            if (el.field("bNoRBCollision").flag()) continue;
            auto matrix = el.field("TM");
            auto axis = [&](const char* key) { return matrix.field(key).as<Vec3>(PropKind::Struct); };
            auto size = [&](const char* key) { return el.field(key).as<float>(PropKind::Float); };
            Shape s;
            s.center = axis("WPlane");
            float v, moment;
            if (box) {
                s.x = mul(axis("XPlane"), .5f * size("X"));
                s.y = mul(axis("YPlane"), .5f * size("Y"));
                s.z = mul(axis("ZPlane"), .5f * size("Z"));
                v = size("X") * size("Y") * size("Z");
                moment = (square(s.x) + square(s.y) + square(s.z)) * (2.f / 9.f);
            } else {
                s.radius = size("Radius");
                s.z = mul(axis("ZPlane"), .5f * size("Length"));
                const float length = size("Length"), r = s.radius;
                const float caps = 4.f * r / 3.f;
                v = 3.14159265f * r * r * (length + caps);
                if (!(v > 0)) return false;
                const float tube = r*r / 3.f + length*length / 18.f;
                const float ends = .4f*r*r + length*length / 6.f + length*r / 4.f;
                moment = (length * tube + caps * ends) / (length + caps);
            }
            if (!(v > 0)) return false;
            center = add(center, mul(s.center, v));
            volume += v;
            inertia += v * moment;
            inertia += (2.f / 3.f) * v * square(s.center);
            shapes.push_back(s);
        }
    }
    if (shapes.empty()) return false;
    center = mul(center, 1.f / volume);
    for (auto& shape : shapes) shape.center = sub(shape.center, center);
    const float scale = apt::property(setup, "MassScale").as<float>(PropKind::Float, 1.f);
    // PC 0x00bda90c: mass scales *after* raising the shape mass to
    // .75, with a cap that matters for every body of the SWAT rig.
    // Common unit conversions cancel. Use the mean moment of inertia
    // about the combined centre to keep joint projection scalar on ARM.
    const float mass = volume * std::max(.0001f, value("Density", 1.f));
    inverse_mass = 1.f / (std::clamp(scale, .01f, 100.f) * std::pow(mass, .75f));
    inverse_inertia = inverse_mass / std::max(1.f, inertia / volume - (2.f / 3.f) * square(center));
    return true;
}

bool MeRagdoll::start(World& w, Object* component, const SkelMesh& mesh,
                       const std::vector<BoneXform>& local) {
    *this = {};
    if (!component || !component->outer || mesh.bones.size() != local.size()) return false;
    auto* asset = w.get_object(component, "PhysicsAsset");
    if (!asset) return false;
    const auto setups = apt::property(asset, "BodySetup");
    const auto joints = apt::property(asset, "ConstraintSetup");
    const int count = setups.array().num;
    BoneXform frame;
    if (count < 2 || size_t(count) > local.size() || joints.array().num != count - 1 ||
        !mesh_frame(w, component, mesh, frame)) return false;

    origin_ = frame.pos;
    const Vec3 velocity = w.get_vec(component->outer, "Velocity");
    by_bone_.assign(local.size(), -1);
    composed_.resize(local.size());
    for (size_t i = 0; i < local.size(); ++i) {
        const int parent = mesh.bones[i].parent;
        composed_[i] = parent >= 0 && size_t(parent) < i
            ? xform_mul(composed_[parent], local[i]) : local[i];
    }
    std::vector<Name> ids;
    bodies_.reserve(count);
    for (int i = 0; i < count; ++i) {
        auto* setup = setups.element(i).object();
        if (!setup) return false;
        const Name name = w.get_name(setup, "BoneName");
        const auto key = names().str(name);
        size_t bone = 0;
        while (bone < mesh.bones.size() && mesh.bones[bone].name != key) ++bone;
        if (bone == mesh.bones.size() || by_bone_[bone] >= 0) return false;
        by_bone_[bone] = i;
        ids.push_back(name);
        auto& body = bodies_.emplace_back();
        if (!body.read(setup)) return false;
        body.rotation = quat_normalize(quat_mul(frame.rot, composed_[bone].rot));
        body.position = quat_rotate(frame.rot, xform_point(composed_[bone], body.center));
        // SetAllBodiesFixed(false) inherits the owning actor's velocity,
        // not the last displacement of a hand or the animated root.
        body.velocity = velocity;
    }
    auto index = [&](Name key) { return int(std::find(ids.begin(), ids.end(), key) - ids.begin()); };
    for (int i = 0; i < joints.array().num; ++i) {
        auto* setup = joints.element(i).object();
        if (!setup) return false;
        Joint j{};
        j.child = index(w.get_name(setup, "ConstraintBone1"));
        j.parent = index(w.get_name(setup, "ConstraintBone2"));
        if (j.child == j.parent || j.child == count || j.parent == count) return false;
        // Pos1/Pos2 are in physics units. AggGeom dimensions and skeleton
        // translations are in world units. The PC conversion is 0.02.
        j.a = sub(mul(w.get_vec(setup, "Pos1"), kUnits), bodies_[j.child].center);
        j.b = sub(mul(w.get_vec(setup, "Pos2"), kUnits), bodies_[j.parent].center);
        j.frame_a = quat_from_axes(w.get_vec(setup, "PriAxis1"), w.get_vec(setup, "SecAxis1"));
        j.frame_b = quat_from_axes(w.get_vec(setup, "PriAxis2"), w.get_vec(setup, "SecAxis2"));
        const bool swing = w.get_bool(setup, "bSwingLimited");
        const bool twist = w.get_bool(setup, "bTwistLimited");
        j.limits = {half_tangent(twist ? w.get_float(setup, "TwistLimitAngle") : 180.f),
                    half_tangent(swing ? w.get_float(setup, "Swing1LimitAngle") : 180.f),
                    half_tangent(swing ? w.get_float(setup, "Swing2LimitAngle") : 180.f)};
        joints_.push_back(j);
    }
    active_ = true;
    return true;
}

float MeRagdoll::body_mass(size_t body) const { return kMass / bodies_[body].inverse_mass; }

// UPrimitiveComponent::AddImpulse (PC 00D459E0) with the body of 00D46450. Impulse and lever lose the same factor .02 on
// the way to the physics, so world units stay in the formula.
void MeRagdoll::add_impulse(const SkelMesh& mesh, const std::string& bone, Vec3 point, Vec3 impulse,
                            bool velocity_change) {
    if (!active_) return;
    int index = -1;
    for (size_t i = 0; i < by_bone_.size() && index < 0; ++i)
        if (by_bone_[i] >= 0 && (bone.empty() || same_name(mesh.bones[i].name, bone))) index = by_bone_[i];
    if (index < 0) return;
    auto& body = bodies_[index];
    body.velocity = add(body.velocity, velocity_change ? impulse : mul(impulse, body.inverse_mass / kMass));
    if (!velocity_change && square(point) > 0) {
        const Vec3 lever = sub(sub(point, origin_), body.position);
        body.angular = add(body.angular, mul(cross(lever, impulse), body.inverse_inertia / kMass));
    }
    asleep_ = false;
    quiet_time_ = 0;
}

// Probe the streamed level per rigid body, including both sides of a
// step. Keep the last tangent plane while resting on the same patch.
void MeRagdoll::Body::support(Object* pawn, Vec3 origin) {
    Vec3 d = sub(position, probe);
    if (sampled && d.x*d.x + d.y*d.y < 64.f && std::abs(d.z) < 48.f) return;
    sampled = true;
    probe = position;
    Vec3 start = add(origin, position), end = start;
    start.z += 24.f;
    end.z -= 96.f;
    SweepHit hit{};
    // Forced complex bypasses BodySetup, including streets made of boxes.
    // Use the ordinary world groups so triangle floors also remain eligible.
    if (me_trace::world_ray(pawn, start, end, 0x86, hit) && std::abs(hit.normal.z) > .1f) {
        floor = sub(hit.location, origin);
        normal = hit.normal.z < 0.f ? mul(hit.normal, -1) : hit.normal;
    } else {
        normal = {};
    }
}

void MeRagdoll::Body::rotate(Vec3 d) {
    rotation = quat_normalize(quat_mul({.5f*d.x, .5f*d.y, .5f*d.z, 1.f}, rotation));
}

void MeRagdoll::Body::contact() {
    if (!normal.z) return;
    const Vec3 n = quat_rotate(inverse(rotation), normal);
    const auto low = [&](Vec3 axis) {
        const float k = dot(axis, n);
        return std::abs(k) < .02f ? Vec3{} : (k > 0 ? mul(axis, -1) : axis);
    };
    float depth = 0;
    Vec3 lever{};
    for (const auto& shape : shapes) {
        Vec3 p = add(shape.center, low(shape.z));
        if (shape.radius > 0) p = sub(p, mul(n, shape.radius));
        else p = add(p, add(low(shape.x), low(shape.y)));
        const float separation = dot(sub(position, floor), normal) + dot(p, n);
        // Keep the contact skin around the shapes when projecting.
        if (kSkinWidth - separation > depth) {
            depth = kSkinWidth - separation;
            lever = p;
        }
    }
    if (!depth) return;
    touching = true;
    Vec3 axis = cross(quat_rotate(rotation, lever), normal);
    float amount = depth / (inverse_mass + inverse_inertia * square(axis));
    position = add(position, mul(normal, amount * inverse_mass));
    rotate(mul(axis, amount * inverse_inertia));
}

void MeRagdoll::Joint::project(Body& first, Body& second) const {
    // Limit rotation in the two authored joint frames, not the mesh axes.
    // Split twist about the primary axis from the elliptical swing cone.
    Quat qa = quat_mul(first.rotation, frame_a), qb = quat_mul(second.rotation, frame_b);
    Quat q = quat_mul(inverse(qb), qa);
    if (q.w < 0) q = {-q.x,-q.y,-q.z,-q.w};
    const Quat twist = quat_normalize({q.x,0,0,q.w});
    const Quat swing = quat_mul(q, inverse(twist));
    float tx = twist.x / std::max(twist.w, .00001f);
    float sy = swing.y / std::max(swing.w, .00001f);
    float sz = swing.z / std::max(swing.w, .00001f);
    tx = std::clamp(tx, -limits.x, limits.x);
    if (limits.y <= 0) sy = 0;
    if (limits.z <= 0) sz = 0;
    const float y = limits.y > 0 ? sy / limits.y : 0;
    const float z = limits.z > 0 ? sz / limits.z : 0;
    const float ellipse = y*y + z*z;
    if (ellipse > 1.f) {
        const float scale = 1.f / std::sqrt(ellipse);
        sy *= scale;
        sz *= scale;
    }
    const Quat target = quat_normalize(quat_mul({0,sy,sz,1}, {tx,0,0,1}));
    auto error = angle_delta(quat_mul(quat_mul(qb, target), inverse(qa)));
    const float fraction = first.inverse_inertia / (first.inverse_inertia + second.inverse_inertia);
    first.rotate(mul(error, fraction));
    second.rotate(mul(error, fraction - 1.f));

    // The local anchor positions have to coincide even when one body
    // (e.g. the upper arm) has an unmodeled ancestor in the skeleton.
    const Vec3 ra = quat_rotate(first.rotation, a), rb = quat_rotate(second.rotation, b);
    const Vec3 gap = sub(add(second.position, rb), add(first.position, ra));
    const float length_sq = square(gap);
    if (length_sq < 1.e-7f) return;
    const Vec3 angular_a = cross(ra, gap), angular_b = cross(rb, gap);
    const float delta = 1.f / (first.inverse_mass + second.inverse_mass +
        (first.inverse_inertia * square(angular_a) + second.inverse_inertia * square(angular_b)) / length_sq);
    first.position = add(first.position, mul(gap, delta * first.inverse_mass));
    second.position = sub(second.position, mul(gap, delta * second.inverse_mass));
    first.rotate(mul(angular_a, delta * first.inverse_inertia));
    second.rotate(mul(angular_b, -delta * second.inverse_inertia));
}

void MeRagdoll::step(Object* pawn, float gravity, float dt) {
    for (auto& body : bodies_) {
        body.previous = body.position;
        body.previous_rotation = body.rotation;
        body.velocity.z += gravity * dt;
        body.velocity = mul(body.velocity, std::max(0.f, 1.f - body.linear_damping * dt));
        body.angular = mul(body.angular, std::max(0.f, 1.f - body.angular_damping * dt));
        body.position = add(body.position, mul(body.velocity, dt));
        body.rotate(mul(body.angular, dt));
        body.touching = false;
        body.support(pawn, origin_);
    }
    for (int pass = 0; pass < kPasses; ++pass) {
        for (size_t i = 0; i < joints_.size(); ++i) {
            const Joint& j = joints_[pass & 1 ? i : joints_.size()-1-i];
            j.project(bodies_[j.child], bodies_[j.parent]);
        }
        for (auto& body : bodies_) body.contact();
    }
    bool stable = true, supported = false;
    for (auto& body : bodies_) {
        const float incoming = dot(body.velocity, body.normal);
        // Correct initial overlaps without turning a joint or floor
        // correction at handoff into an artificial launch impulse.
        if (!initial_) {
            body.velocity = mul(sub(body.position, body.previous), 1.f / dt);
            body.angular = mul(angle_delta(quat_mul(body.rotation, inverse(body.previous_rotation))), 1.f / dt);
        }
        if (body.touching) {
            const float vn = dot(body.velocity, body.normal);
            const Vec3 tangent = sub(body.velocity, mul(body.normal, vn));
            const float speed = std::sqrt(square(tangent));
            const float impulse = std::max(-incoming, std::abs(gravity * dt));
            const float friction = std::min(speed, impulse * body.friction);
            body.velocity = mul(tangent, (speed - friction) / std::max(speed, .0001f));
            // No restitution for a resting contact or initial penetration.
            if (!initial_ && -incoming > 2.f * std::abs(gravity * dt))
                body.velocity = add(body.velocity, mul(body.normal, -incoming * body.restitution));
            body.angular = mul(body.angular, .75f);
            supported = true;
        }
        // Translational + rotational kinetic energy per unit mass. Let
        // the constraint island sleep together, never a free-falling limb.
        const float energy = .5f * (square(body.velocity) +
                                    square(body.angular) * body.inverse_mass / body.inverse_inertia);
        if (energy > body.sleep_energy) stable = false;
    }
    initial_ = false;
    quiet_time_ = stable && supported ? quiet_time_ + dt : 0;
    asleep_ = quiet_time_ >= kWakeSeconds;
}

void MeRagdoll::advance(World& w, Object* component, const SkelMesh& mesh, float dt,
                         std::vector<BoneXform>& local) {
    if (!active_ || dt <= 0 || local.size() != by_bone_.size() || local.size() != mesh.bones.size()) return;
    if (!asleep_) {
        const float gravity = actor_gravity_z(w, component->outer);
        constexpr float step_time = 1.f / 60.f;
        pending_ += std::min(dt, .1f);
        while (pending_ + 1.e-6f >= step_time && !asleep_) {
            step(component->outer, gravity, step_time);
            pending_ -= step_time;
        }
    }
    BoneXform frame;
    if (!mesh_frame(w, component, mesh, frame)) return;
    const Vec3 off = sub(frame.pos, origin_);
    const Quat inv = inverse(frame.rot);
    for (size_t i = 0; i < local.size(); ++i) {
        const int parent = mesh.bones[i].parent;
        const BoneXform base = parent >= 0 && size_t(parent) < i ? composed_[parent] : BoneXform{};
        if (by_bone_[i] >= 0) {
            const auto& body = bodies_[by_bone_[i]];
            const auto bone = sub(body.position, quat_rotate(body.rotation, body.center));
            const Quat q = inverse(base.rot);
            local[i].pos = quat_rotate(q, sub(quat_rotate(inv, sub(bone, off)), base.pos));
            local[i].rot = quat_normalize(quat_mul(q, quat_mul(inv, body.rotation)));
        }
        composed_[i] = xform_mul(base, local[i]);
    }
}

}  // namespace amr
