#pragma once

#include <unordered_map>
#include <vector>

#include "skelmesh.h"

namespace amr {
class World;

// Actors that the physics library of the PC moves (PHYS_RigidBody), one body each: a thrown grenade, a dropped weapon,
// a dead rat that a blast throws, a loose door that she barges.
// The scene steps once a frame, after the actors. A body that sleeps costs one test.
class MeRigidBodies {
public:
    // One body of an actor. Lengths are in metres, as in the library: the last bits of a place depend on it.
    struct Body {
        struct Shape {
            Vec3 center{}, x{}, y{}, z{};  // half axes of a box, half segment (z) of a capsule, nothing for a ball
            float radius = 0;
        };
        std::vector<Shape> shapes;  // about the centre of mass, in the axes of the bone
        Quat rotation{0, 0, 0, 1};  // of the bone
        Vec3 position{};            // of the centre of mass
        Vec3 velocity{}, angular{};
        Vec3 pushed{}, twisted{};   // the part of both that an impulse gave since the last step: nothing bounces with it
        Vec3 center{};              // centre of mass seen from the bone
        float inertia[9]{};         // inverse, for a mass of one
        float mass = 1;             // only an impulse asks for it: one body on a still world
        float reach = 0;            // from the centre of mass to the farthest point
        float friction = .7f, restitution = .3f, linear_damping = .01f, angular_damping = 0;
        float sleep_energy = .5f, quiet = 0;
        bool asleep = false, struck = false;

        // Without a physics asset (`setup` null) the body is the box of the drawn mesh.
        bool read(Object* setup, float scale, Vec3 drawn_middle, Vec3 drawn_half);
        // A surface that the body may meet: a point on it and its normal, towards the body.
        struct Plane {
            Vec3 at{}, normal{};
            const Vec3* arm = nullptr;  // the one point of the body that touches, seen from the centre of mass; all corners without
            float skin = 0;             // a shape of the world has one too: the touch starts that much earlier
        };
        void step(float gravity, float dt, const std::vector<Plane>& planes);
        Vec3 bone() const;
        // The box around the shapes in the world, as the PC bounds a mesh with a physics asset (0x00d1fb60, 0x00bd7de0).
        void bounds(Vec3* middle, Vec3* half) const;
        // An impulse in world units, at a place in world units.
        void push(Vec3 impulse, Vec3 at, bool speed);
    };

    // The body of a component, made at the pose the component has now. Null for an actor that does not move this way.
    // `whole` is the KAsset of the component, taken as one stiff box: its joints are not simulated. Or the KActor.
    Body* of(World& world, Object* component, Object* whole = nullptr);
    Body* find(Object* component);
    void place(World& world, Object* component, const Vec3* at, const Rot3* rotation);
    void step(World& world, float dt);
    bool drives(World& world, const Object* actor);
    size_t size() const { return bodies_.size(); }
    // The dropped weapons: the actor, its component, its body. In no order.
    template <class Fn> void pickups(Fn&& fn) const {
        for (const auto& [component, entry] : bodies_)
            if (entry.before_scene) fn(entry.actor, component, entry.body);
    }
    size_t rays() const { return rays_; }

private:
    struct Entry {
        Object* actor = nullptr;
        Body body;
        Quat drawn{};  // from the axes of the drawn mesh to those of the bone
        bool before_scene = false;  // a pickup ticks before the scene, so its place is one frame behind
        bool moving = true;
        bool prop = false;  // a KActor: the actor turns with its body, and each corner meets what is around it
    };
    void write(World& world, Object* component, Entry& entry);
    void touch(Entry& entry, std::vector<Vec3>& arms);
    std::unordered_map<Object*, Entry> bodies_;
    std::vector<Body::Plane> planes_;
    std::vector<Object*> order_;
    size_t rays_ = 0;
};

// What a blast gives to a body: AddRadialImpulse, 0x00d44fb0. The place of the centre of mass and the answer are in
// metres, `origin` and `radius` in world units. Nothing beyond the radius.
Vec3 me_radial_impulse(Vec3 origin, float radius, float strength, bool fades, Vec3 centre);

}  // namespace amr
