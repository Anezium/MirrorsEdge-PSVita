// Loose props of the levels: who gets a body, what wakes it, what it says when it touches, and what it costs asleep.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>

#include "core/animtree.h"
#include "core/me_factories.h"
#include "core/me_level_factories.h"
#include "core/me_placement.h"
#include "core/me_rigid_body.h"
#include "core/movement.h"
#include "core/me_trace.h"
#include "core/particle_source.h"
#include "core/scene_binding.h"
#include "core/streaming.h"
#include "me_one_map.h"
#include "test.h"
#include "vita/me_sp01_vita.h"

using namespace amr;
using namespace amr::vita;

namespace {

constexpr float kTick = 1.f / 30;

// Where the package of a level is: a folder of a few chapters can lack it.
std::string folder_of(const std::string& level) {
    const char *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *root = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    for (const std::string& folder : {std::string(plain ? plain : ""), root ? std::string(root) + "/plain" : std::string()})
        if (!folder.empty() && std::filesystem::exists(folder + "/" + level + ".upk")) return folder;
    return {};
}

// A level alone, with a wide floor where the test wants one.
struct Loose {
    MeNativeState state;
    Map map;
    World& w = *map.world;
    MeRigidBodies& bodies = state.rigid_bodies;
    GeometryCollisionWorld ground;
    CollisionWorld* before = collision_world();

    explicit Loose(const std::string& name) : map(name, std::getenv("ME_SP01_DATA"), folder_of(name.substr(0, name.find(',')))) {
        map.rt.vm->me_state = &state;
        set_collision_world(&ground);
    }
    ~Loose() {
        map.rt.vm->me_state = nullptr;
        set_collision_world(before);
    }

    void floor(Vec3 under) {
        ground.geometry.add_box({under.x, under.y, under.z - 50}, {4000, 4000, 50});
        ground.geometry.finalize();
    }
    Object* find(const std::string& path) {
        for (auto* o : w.linker().objects())
            if (o && o->path() == path) return o;
        return nullptr;
    }
    Object* placed(const char* level, const char* name) { return find(std::string(level) + ".TheWorld.PersistentLevel." + name); }
    Object* part(Object* prop) { return w.get_object(prop, w.prop_of(prop, "StaticMeshComponent") ? "StaticMeshComponent" : "SkeletalMeshComponent"); }
    void call(Object* on, const char* what, const std::function<void(const std::string&, uint8_t*)>& fill = {}) {
        CHECK(w.event_parms(on, what, [&](Function* fn, uint8_t* args) {
            if (fill) for (auto* p : fn->own_props) if (p->prop_flags & CPF_Parm) fill(names().str(p->name), args + p->offset);
        }));
    }
    float speed(Object* component) {
        const auto* body = bodies.find(component);
        return body ? std::sqrt(body->velocity.x * body->velocity.x + body->velocity.y * body->velocity.y + body->velocity.z * body->velocity.z) : 0;
    }
};

bool has(const char* level) {
    if (std::getenv("ME_SP01_DATA") && !folder_of(level).empty()) return true;
    amrtest::skip("requires ME_SP01_DATA, and ME_CAMPAIGN_PLAIN or ME_CAMPAIGN_DATA_ROOT with %s", level);
    return false;
}

}  // namespace

// The loose door of the office. It has no body until something asks. Awake it falls and comes to rest, and then the scene
// has nothing left to walk and sends no ray.
TEST(me_loose_prop_asleep_costs_nothing) {
    if (!has("Escape_Off")) return;
    Loose game("Escape_Off");
    auto& w = game.w;
    auto* door = game.placed("Escape_Off", "KActor_4");
    CHECK(door != nullptr);
    if (!door) return;
    auto* part = game.part(door);
    const Vec3 stood = w.get_vec(door, "Location");
    game.floor({stood.x, stood.y, stood.z - 120});
    CHECK_EQ(int(w.get_byte(door, "Physics")), 10);
    w.set_vec(door, "InitialLocation", stood);  // what its PostBeginPlay keeps
    w.set_rot(door, "InitialRotation", w.get_rot(door, "Rotation"));
    CHECK_EQ(game.bodies.size(), size_t(0));
    game.bodies.step(w, kTick);
    CHECK_EQ(w.get_vec(door, "Location").z, stood.z);
    game.call(part, "WakeRigidBody");
    CHECK_EQ(game.bodies.awake(), size_t(1));
    int ticks = 0;
    for (; ticks < 600 && game.bodies.awake(); ++ticks) game.bodies.step(w, kTick);
    const Vec3 lies = w.get_vec(door, "Location"), rests = w.get_vec(door, "Velocity");
    std::printf("    rests after %d ticks, %.1f lower\n", ticks, double(stood.z - lies.z));
    CHECK(ticks > 5 && ticks < 600);
    CHECK(lies.z < stood.z - 20);
    CHECK(rests.x == 0 && rests.y == 0 && rests.z == 0);
    CHECK_EQ(game.bodies.size(), size_t(1));
    game.bodies.step(w, kTick);
    CHECK_EQ(game.bodies.rays(), size_t(0));
    CHECK_EQ(game.bodies.awake(), size_t(0));
    // A checkpoint puts it back exactly where the level has it, asleep.
    const Rot3 first = w.get_rot(door, "InitialRotation");
    game.call(door, "Reset");
    for (int i = 0; i < 3; ++i) game.bodies.step(w, kTick);
    const Rot3 back = w.get_rot(door, "Rotation");
    CHECK_EQ(w.get_vec(door, "Location").z, stood.z);
    CHECK(back.pitch == first.pitch && back.yaw == first.yaw && back.roll == first.roll);
    CHECK_EQ(game.bodies.awake(), size_t(0));
    // A blow wakes it again, a new kind of movement takes its body away.
    game.call(part, "AddImpulse", [](const std::string& name, uint8_t* at) {
        const Vec3 up{0, 0, 90000};
        if (name == "Impulse") std::memcpy(at, &up, sizeof up);
    });
    CHECK_EQ(game.bodies.awake(), size_t(1));
    game.bodies.step(w, kTick);
    CHECK(w.get_vec(door, "Location").z > stood.z);
    actor_set_physics(w, door, 0);
    CHECK_EQ(game.bodies.size(), size_t(0));
    const Vec3 left = w.get_vec(door, "Location");
    for (int i = 0; i < 5; ++i) game.bodies.step(w, kTick);
    CHECK_EQ(w.get_vec(door, "Location").z, left.z);
    CHECK_EQ(game.bodies.awake(), size_t(0));
}

// AddRadialImpulse (0x00d44fb0): a change of speed is the same for every body, a push is divided by its mass.
TEST(me_loose_prop_a_blast_asks_the_mass) {
    if (!has("Escape_Off")) return;
    Loose game("Escape_Off");
    auto& w = game.w;
    auto* door = game.placed("Escape_Off", "KActor_4");
    CHECK(door != nullptr);
    if (!door) return;
    auto* part = game.part(door);
    const Vec3 at = w.get_vec(door, "Location");
    const auto blast = [&](bool speed, float reach) {
        game.bodies.remove(door);
        game.call(part, "AddRadialImpulse", [&](const std::string& name, uint8_t* to) {
            const Vec3 origin{at.x - 100, at.y, at.z};
            const float much = 500;
            if (name == "Origin") std::memcpy(to, &origin, sizeof origin);
            if (name == "Radius") std::memcpy(to, &reach, sizeof reach);
            if (name == "Strength") std::memcpy(to, &much, sizeof much);
            if (name == "bVelChange") { const uint32_t yes = speed; std::memcpy(to, &yes, sizeof yes); }
        });
        return game.speed(part);
    };
    const float speed = blast(true, 1000), push = blast(false, 1000);
    const auto* body = game.bodies.find(part);
    CHECK(body != nullptr);
    if (!body) return;
    std::printf("    speed %.4f, pushed %.4f, mass %.3f\n", double(speed), double(push), double(body->mass));
    CHECK_NEAR(speed, 10.f, .001f);  // 500 units a second in metres
    CHECK_NEAR(push * body->mass, speed, .001f);
    CHECK(body->mass > 1.01f || body->mass < .99f);
    CHECK_EQ(game.bodies.awake(), size_t(1));
    CHECK_EQ(blast(true, 10), 0.f);  // out of reach: it sleeps on
    CHECK_EQ(game.bodies.awake(), size_t(0));
}

// What the first touch of the falling door does. 0x00ea6840 and 0x00ea4670: the level hears a contact that closes faster than
// the event asks. 0x00ea8a10: its material wants a hit of .4 to be heard, and .2 seconds between two.
TEST(me_loose_prop_tells_its_level_how_fast_it_hits) {
    if (!has("Escape_Off")) return;
    CHECK(!me_script_hears(0, 1e6f) && !me_script_hears(100, 99.99f) && me_script_hears(100, 100));
    for (const bool deaf : {false, true}) {
        Loose game("Escape_Off");
        auto& w = game.w;
        std::string why;
        CHECK(w.kismet()->initialize({"Escape_Off"}, &why));
        auto* door = game.placed("Escape_Off", "KActor_4");
        const auto* kind = w.linker().find_class("Engine.SeqEvent_RigidBodyCollision");
        Object* event = nullptr;
        for (auto* o : w.linker().objects())
            if (o && o->props && kind && o->is_a(kind) && w.get_object(o, "Originator") == door) event = o;
        CHECK(door && event);
        if (!door || !event) return;
        w.begin_play();
        int32_t often = 0;  // the event of this door is spent after one hit
        std::memcpy(event->props + w.prop_of(event, "MaxTriggerCount")->offset, &often, 4);
        auto* part = game.part(door);
        CHECK(w.get_bool(part, "bNotifyRigidBodyCollision"));
        if (deaf) w.set_float(event, "MinCollisionVelocity", 5000);
        const Vec3 stood = w.get_vec(door, "Location");
        game.floor({stood.x, stood.y, stood.z - 200});
        const auto told = [&] {
            int32_t count = 0;
            std::memcpy(&count, event->props + w.prop_of(event, "TriggerCount")->offset, 4);
            return count;
        };
        w.set_float(door, "LastImpactTime", -1);
        game.call(part, "WakeRigidBody");
        int ticks = 0, before = 0;
        for (; ticks < 60 && w.get_float(door, "LastImpactTime") == -1.f; ++ticks) {
            before = told();
            game.bodies.step(w, kTick);
        }
        std::printf("    touches in tick %d, level told %d\n", ticks, int(told()));
        CHECK(ticks > 5 && ticks < 60);
        CHECK_EQ(before, 0);                      // not while it falls
        CHECK_EQ(told() > 0, !deaf);
        CHECK_EQ(w.get_float(door, "LastImpactTime"), float(w.time()));
        const int heard = told();  // more than the event asks, not as much
        w.set_float(event, "MinCollisionVelocity", 200);
        w.kismet()->notify_rigid_collision(door, nullptr, 200, stood);
        CHECK_EQ(told(), heard);
        w.kismet()->notify_rigid_collision(door, nullptr, 200.01f, stood);
        CHECK_EQ(told(), heard + 1);
    }
}

// A prop on a joint would fall, for joints are not simulated: the hook of the crane stays, the box beside it moves.
TEST(me_loose_prop_on_a_joint_stays) {
    if (!has("Cranes_Plaza_Spt")) return;
    Loose game("Cranes_Plaza_Spt");
    auto& w = game.w;
    int held = 0, loose = 0;
    const auto *props = w.linker().find_class("Engine.KActor"), *joints = w.linker().find_class("Engine.RB_ConstraintActor");
    size_t cursor = 0;
    while (auto* prop = w.next_actor_of_class(props, &cursor)) {
        if (w.get_byte(prop, "Physics") != 10) continue;
        bool joined = false;
        size_t next = 0;
        while (auto* joint = w.next_actor_of_class(joints, &next)) joined |= w.get_object(joint, "ConstraintActor1") == prop || w.get_object(joint, "ConstraintActor2") == prop;
        const Vec3 at = w.get_vec(prop, "Location");
        game.call(game.part(prop), "WakeRigidBody");
        for (int i = 0; i < 5; ++i) game.bodies.step(w, kTick);
        CHECK_EQ(w.get_vec(prop, "Location").z == at.z, joined);
        ++(joined ? held : loose);
    }
    std::printf("    %d on a joint, %d loose\n", held, loose);
    CHECK(held > 0 && loose > 0);
}

// ActorFactoryPhysicsAsset, 0x00ee2390: the level throws a second dead rat (Stormdrain_StdP_Spt, after the sound of a trigger).
TEST(me_loose_prop_a_factory_throws_a_rat) {
    if (!has("Stormdrain_StdP_Spt")) return;
    Loose game("Stormdrain_StdP_Spt");
    auto& w = game.w;
    std::string why;
    CHECK(w.kismet()->initialize({"Stormdrain_StdP_Spt"}, &why));
    Object *op = nullptr, *factory = nullptr;
    const auto* kind = w.linker().find_class("Engine.ActorFactoryPhysicsAsset");
    for (auto* o : w.linker().objects()) {
        if (!o || !o->props || !o->cls || o->cls->path() != "Engine.SeqAct_ActorFactory") continue;
        if (auto* f = w.get_object(o, "Factory"); f && kind && f->is_a(kind)) op = o, factory = f;
    }
    CHECK(op && factory);
    if (!op || !factory) return;
    const auto* assets = w.linker().find_class("Engine.KAsset");
    const auto rats = [&] {
        std::vector<Object*> out;
        size_t cursor = 0;
        while (auto* a = w.next_actor_of_class(assets, &cursor))
            if (w.get_object(game.part(a), "PhysicsAsset") == w.get_object(factory, "PhysicsAsset")) out.push_back(a);
        return out;
    };
    const auto old = rats();
    const Vec3 start{2141.4f, -21318.5f, -5352.f};
    game.floor({start.x, start.y, start.z - 60});
    CHECK(w.kismet()->activate_input(op, 0));
    Object* rat = nullptr;
    for (int i = 0; i < 30 && !rat; ++i) {
        w.kismet()->tick(kTick);
        for (auto* a : rats())
            if (std::find(old.begin(), old.end(), a) == old.end()) rat = a;
    }
    CHECK(rat != nullptr);
    if (!rat) return;
    auto* part = game.part(rat);
    const Vec3 at = w.get_vec(rat, "Location"), speed = w.get_vec(rat, "Velocity");
    std::printf("    %s at %.1f %.1f %.1f, speed %.0f %.0f %.0f\n", rat->cls->path().c_str(), double(at.x), double(at.y), double(at.z), double(speed.x), double(speed.y), double(speed.z));
    CHECK_NEAR(at.x, start.x, 1.f);
    CHECK_NEAR(at.y, start.y, 1.f);
    CHECK_NEAR(at.z, start.z, 1.f);
    CHECK(speed.x == 400.f && speed.y == -100.f && speed.z == -200.f);
    CHECK(w.get_object(part, "SkeletalMesh") == w.get_object(factory, "SkeletalMesh") && w.get_object(part, "SkeletalMesh"));
    CHECK(w.get_object(rat, "ReplicatedMesh") == w.get_object(factory, "SkeletalMesh"));
    CHECK(!w.get_bool(rat, "bDamageAppliesImpulse"));
    CHECK_EQ(game.bodies.awake(), size_t(1));
    game.bodies.step(w, kTick);
    const Vec3 next = w.get_vec(rat, "Location");
    CHECK_NEAR(next.x - at.x, 400 * kTick, .5f);
    CHECK_NEAR(next.y - at.y, -100 * kTick, .5f);
    int ticks = 1;
    for (; ticks < 600 && game.bodies.awake(); ++ticks) game.bodies.step(w, kTick);
    const Vec3 lies = w.get_vec(rat, "Location");
    std::printf("    rests after %d ticks at %.1f %.1f %.1f\n", ticks, double(lies.x), double(lies.y), double(lies.z));
    CHECK(ticks < 600);
    CHECK(lies.x > at.x + 20);
    CHECK(lies.z > start.z - 75 && lies.z < start.z);
}

// 0x00ee1ea0. A cover plate of the subway that was hit: the level takes the hanging one away and a factory makes the one that falls.
TEST(me_loose_prop_a_broken_plate_falls) {
    if (!has("Subway_Train_Spt")) return;
    Loose game("Subway_Train_Spt");
    auto& w = game.w;
    std::string why;
    CHECK(w.kismet()->initialize({"Subway_Train_Spt"}, &why));
    const auto node = [&](int number) {
        for (auto* o : w.linker().objects())
            if (o && o->package && o->package->name() == "Subway_Train_Spt" && o->export_index + 1 == number) return o;
        return static_cast<Object*>(nullptr);
    };
    Object *take_away = node(6337), *hangs = node(2554), *place = node(2706), *factory = node(3);
    CHECK(take_away && hangs && place && factory);
    if (!take_away || !hangs || !place || !factory) return;
    const auto* kind = w.linker().find_class("Engine.KActorSpawnable");
    const auto plate = [&] {
        size_t cursor = 0;
        return w.next_actor_of_class(kind, &cursor);
    };
    const Vec3 at = w.get_vec(place, "Location");
    game.floor({at.x, at.y, at.z - 300});
    CHECK(!plate() && w.is_live(hangs));
    CHECK(w.kismet()->activate_input(take_away, 0));
    for (int i = 0; i < 20; ++i) w.kismet()->tick(kTick);  // SpawnDelay is half a second
    auto* made = plate();
    CHECK(made && w.get_bool(hangs, "bHidden") && !w.get_bool(hangs, "bCollideActors"));  // bNoDelete: OnDestroy shuts it down
    if (!made) return;
    CHECK(w.get_object(game.part(made), "StaticMesh") == w.get_object(factory, "StaticMesh") && w.get_object(factory, "StaticMesh"));
    CHECK_NEAR(w.get_vec(made, "DrawScale3D").z, 1.4f, 1e-6f);
    CHECK_NEAR(w.get_vec(made, "Location").z, at.z, 1.f);
    CHECK_EQ(game.bodies.awake(), size_t(1));  // bStartAwake, without any speed
    int ticks = 0;
    for (; ticks < 600 && game.bodies.awake(); ++ticks) game.bodies.step(w, kTick);
    const Vec3 lies = w.get_vec(made, "Location");
    std::printf("    a plate fell from %.1f to %.1f and rests after %d ticks\n", double(at.z), double(lies.z), ticks);
    CHECK(ticks < 600 && lies.z < at.z - 100 && lies.z > at.z - 330);
}

// The end of 0x00efa9e0. Another kind of cover plate: the level shows a loose one that stands ready, and gives it physics 10. That alone wakes it.
TEST(me_loose_prop_wakes_when_it_gets_its_physics) {
    struct Plate { const char* level; int take_away, falls; };
    for (const Plate plate : {Plate{"Subway_Train_Spt", 6336, 2704}, Plate{"Scraper_Roof_Spt", 2387, 1028}, Plate{"Scraper_Roof_Spt", 2388, 1023}}) {
        if (!has(plate.level)) return;
        Loose game(plate.level);
        auto& w = game.w;
        instance_me_meshes(w);  // as the start of a level: two of these plates have the mesh of their prefab
        std::string why;
        CHECK(w.kismet()->initialize({plate.level}, &why));
        Object *take_away = nullptr, *falls = nullptr;
        for (auto* o : w.linker().objects()) {
            if (!o || !o->package || o->package->name() != plate.level) continue;
            if (o->export_index + 1 == plate.take_away) take_away = o;
            if (o->export_index + 1 == plate.falls) falls = o;
        }
        CHECK(take_away && falls);
        if (!take_away || !falls) return;
        const Vec3 at = w.get_vec(falls, "Location");
        game.floor({at.x, at.y, at.z - 300});
        CHECK(w.get_bool(falls, "bHidden") && w.get_byte(falls, "Physics") != 10);
        for (int i = 0; i < 5; ++i) game.bodies.step(w, kTick);
        CHECK_EQ(game.bodies.size(), size_t(0));
        CHECK(w.kismet()->activate_input(take_away, 0));
        for (int i = 0; i < 3; ++i) w.kismet()->tick(kTick);
        CHECK(!w.get_bool(falls, "bHidden"));
        CHECK_EQ(int(w.get_byte(falls, "Physics")), 10);
        CHECK_EQ(game.bodies.awake(), size_t(1));
        int ticks = 0;
        for (; ticks < 600 && game.bodies.awake(); ++ticks) game.bodies.step(w, kTick);
        const Vec3 lies = w.get_vec(falls, "Location");
        std::printf("    %s: from %.1f to %.1f, rests after %d ticks\n", plate.level, double(at.z), double(lies.z), ticks);
        CHECK(ticks < 600 && lies.z < at.z - 100 && lies.z > at.z - 330);
    }
}

// The speed of a factory is that of its place when it says so, and a constant spin comes with it.
TEST(me_loose_prop_a_factory_gives_speed_and_spin) {
    if (!has("Factory_Roof-Lbay_Spt") || !has("Boat_Deck_Spt")) return;
    const auto make = [](const char* map, int number, const Rot3& turn, Vec3& speed, Vec3& spin, Vec3& scale) {
        Loose game(map);
        auto& w = game.w;
        Object *factory = nullptr, *made = nullptr;
        for (auto* o : w.linker().objects())
            if (o && o->package && o->package->name() == map && o->export_index + 1 == number) factory = o;
        CHECK(factory && me_factory_create(*game.map.rt.vm, factory, {0, 0, 500}, turn, made) && made);
        if (!made) return;
        speed = w.get_vec(made, "Velocity");
        scale = w.get_vec(made, "DrawScale3D");
        auto* body = game.bodies.of(w, game.part(made), made);
        CHECK(body && !body->asleep);
        if (body) spin = body->angular;
        CHECK_EQ(w.get_bool(made, "bDamageAppliesImpulse"), w.get_bool(factory, "bDamageAppliesImpulse"));
    };
    Vec3 speed{}, spin{}, scale{};
    make("Factory_Roof-Lbay_Spt", 1, {0, 16384, 0}, speed, spin, scale);
    std::printf("    weight: speed %.0f %.0f %.0f, spin %.2f %.2f %.2f\n", double(speed.x), double(speed.y), double(speed.z), double(spin.x), double(spin.y), double(spin.z));
    CHECK(speed.x == 0 && speed.y == 0 && speed.z == -200);
    CHECK(spin.x != 0 || spin.y != 0 || spin.z != 0);
    make("Boat_Deck_Spt", 140, {0, 16384, 0}, speed, spin, scale);  // (-40, 40, 5), a quarter turn
    CHECK_NEAR(speed.x, -40.f, .01f);
    CHECK_NEAR(speed.y, -40.f, .01f);
    CHECK_NEAR(speed.z, 5.f, .01f);
    CHECK_NEAR(scale.x, .9f, 1e-6f);
}

// The level itself asks: the weights of the lift in chapter 6, and the wreck of a vent in chapter 7, which it takes away after 5 seconds.
TEST(me_loose_prop_the_level_drops_weights_and_wreck) {
    if (!has("Factory_Roof-Lbay_Spt") || !has("Boat_Deck_Spt")) return;
    const auto run = [](const char* map, std::vector<int> actions, int seconds) {
        Loose game(map);
        auto& w = game.w;
        std::string why;
        CHECK(w.kismet()->initialize({map}, &why));
        const auto* kind = w.linker().find_class("Engine.KActorSpawnable");
        const auto made = [&] {
            size_t cursor = 0, n = 0;
            while (auto* a = w.next_actor_of_class(kind, &cursor)) n += w.is_live(a);
            return n;
        };
        CHECK_EQ(made(), size_t(0));
        for (int number : actions)
            for (auto* o : w.linker().objects())
                if (o && o->package && o->package->name() == map && o->export_index + 1 == number) CHECK(w.kismet()->activate_input(o, 0));
        for (int i = 0; i < 15; ++i) w.kismet()->tick(kTick);
        const size_t first = made();
        CHECK_EQ(game.bodies.awake(), first);
        for (int i = 0; i < seconds * 30; ++i) w.kismet()->tick(kTick);
        std::printf("    %s: %zu made, %zu left after %d s\n", map, first, made(), seconds);
        return std::make_pair(first, made());
    };
    CHECK(run("Factory_Roof-Lbay_Spt", {1671, 1672}, 1) == std::make_pair(size_t(2), size_t(2)));
    CHECK(run("Boat_Deck_Spt", {6676, 6677, 6678}, 6) == std::make_pair(size_t(3), size_t(0)));
}

// What a factory makes stands in the persistent level and no package holds it. The picture has its mesh once, as for the cars of
// the traffic: every piece is drawn where it lies, and nothing is left when the level takes it away.
TEST(me_loose_prop_is_drawn_where_it_lies) {
    if (!has("Boat_p") || !has("Boat_Deck_Spt")) return;
    Loose game("Boat_p,Boat_Deck_Spt");
    auto& w = game.w;
    std::string why;
    CHECK(w.kismet()->initialize({"Boat_Deck_Spt"}, &why));
    std::vector<Object*> actions;
    std::vector<SceneBinding> rows;  // as the cook writes them
    for (auto* o : w.linker().objects()) {
        if (!o || !o->package || o->package->name() != "Boat_Deck_Spt" || o->export_index < 6675 || o->export_index > 6677) continue;
        actions.push_back(o);
        auto *factory = w.get_object(o, "Factory"), *place = me_factory_place(o);
        CHECK(factory && place && me_made_class(factory));
        if (!factory || !place) return;
        SceneBinding b;
        b.actor = SceneBinding::any_actor;
        b.component = w.get_object(factory, "StaticMesh")->path();
        b.level = place->outer->path();
        for (int k = 0; k < 4; ++k) b.baked_actor[5 * k] = 1.f;
        b.baked_actor[12] = 100.f;
        if (std::none_of(rows.begin(), rows.end(), [&](const SceneBinding& r) { return r.component == b.component; })) rows.push_back(b);
    }
    CHECK_EQ(actions.size(), size_t(3));
    StreamingState stream;  // the persistent level has no row there
    stream.loaded(stream.add_level("Boat_Deck_Spt", ""), true);
    SceneBindingPlan plan(rows);
    const auto* kind = w.linker().find_class("Engine.KActorSpawnable");
    int shown = 0, wrong = 0, ticks = 0;
    const auto look = [&](const std::vector<SceneBindingState>& states) {
        std::vector<Vec3> drawn;
        for (size_t i = 0; i < rows.size(); ++i)
            for (uint32_t k = 0; k < states[i].count; ++k) {
                const auto& s = states[states[i].first + k];
                float at[16];
                scene_matrix_multiply(s.delta, rows[i].baked_actor, at);
                if (s.visible) drawn.push_back({at[12], at[13], at[14]});
            }
        size_t cursor = 0;
        int lost = 0;
        while (auto* a = w.next_actor_of_class(kind, &cursor)) {
            if (!w.is_live(a) || w.get_bool(a, "bHidden")) continue;
            const Vec3 p = w.get_vec(a, "Location");
            const auto it = std::find_if(drawn.begin(), drawn.end(), [&](const Vec3& d) { return std::hypot(d.x - p.x, d.y - p.y, d.z - p.z) < .1f; });
            if (it == drawn.end()) ++lost;
            else drawn.erase(it), ++shown;
        }
        wrong += lost || !drawn.empty();
    };
    for (auto* action : actions) CHECK(w.kismet()->activate_input(action, 0));
    for (; ticks < 6 * 30 + 15; ++ticks) {
        w.kismet()->tick(kTick);
        game.bodies.step(w, kTick);
        look(plan.sync(w, &stream));
        look(sync_scene_bindings(rows, w, &stream));
    }
    size_t left = 0;
    for (const auto& s : plan.sync(w, &stream)) left += s.visible && !s.count;
    std::printf("    %zu meshes, drawn %d times in %d ticks, %d wrong, %zu left\n", rows.size(), shown, ticks, wrong, left);
    CHECK(shown > 600);  // three pieces for five seconds, looked at twice
    CHECK_EQ(wrong, 0);
    CHECK_EQ(left, size_t(0));
}

// 0x00ee1a00: a StaticMeshActor is bStatic, so the one action of the levels that asks for it in play (chapter 4) gets nothing on the PC either.
TEST(me_loose_prop_a_still_mesh_is_not_made_in_play) {
    if (!has("Subway_Train_Spt")) return;
    Loose game("Subway_Train_Spt");
    auto& w = game.w;
    std::string why;
    CHECK(w.kismet()->initialize({"Subway_Train_Spt"}, &why));
    Object* action = nullptr;
    for (auto* o : w.linker().objects())
        if (o && o->package && o->package->name() == "Subway_Train_Spt" && o->export_index + 1 == 6261) action = o;
    auto* factory = action ? w.get_object(action, "Factory") : nullptr;
    CHECK(factory && factory->cls->path() == "Engine.ActorFactoryStaticMesh");
    if (!factory) return;
    const auto still = [&] {
        size_t cursor = 0, n = 0;
        while (w.next_actor_of_class(w.linker().find_class("Engine.StaticMeshActor"), &cursor)) ++n;
        return n;
    };
    const size_t before = still();
    CHECK(w.kismet()->activate_input(action, 0));
    for (int i = 0; i < 30; ++i) w.kismet()->tick(kTick);
    CHECK_EQ(still(), before);
    Object* made = action;
    CHECK(me_factory_create(*game.map.rt.vm, factory, {}, {}, made) && !made);  // known, and refused
}

// A blast of the level (0x00d4a100) asks the collision tree, not a list of classes: a thrown grenade flies away as well.
TEST(me_loose_prop_a_blast_of_the_level_reaches_a_grenade) {
    if (!has("Escape_Intro_Spt")) return;
    Loose game("Escape_Intro_Spt");
    auto& w = game.w;
    auto* blast = game.placed("Escape_Intro_Spt", "RB_RadialImpulseActor_0");
    auto* kind = w.linker().find_class("TdGame.TdProj_FlashbangGrenade");
    auto* source = blast ? w.get_object(blast, "ImpulseComponent") : nullptr;
    CHECK(source && kind);
    if (!source || !kind) return;
    const Vec3 origin = w.get_vec(blast, "Location");
    const auto speed_after = [&](bool in_tree, float away) {
        std::string why;
        auto* grenade = w.spawn(kind, nullptr, Name{}, {origin.x + away, origin.y, origin.z}, {}, nullptr, &why);
        CHECK(grenade != nullptr);
        if (!grenade) { std::printf("    %s\n", why.c_str()); return -1.f; }
        const Vec3 way{1, 0, 0};
        w.set_float(grenade, "Speed", 0);
        game.call(grenade, "Init", [&](const std::string& name, uint8_t* to) { if (name == "Direction") std::memcpy(to, &way, sizeof way); });
        auto* part = game.bodies.part(grenade);
        CHECK(part != nullptr);
        if (!part) return -1.f;
        auto* body = game.bodies.find(part);
        body->velocity = {};
        w.set_bool(part, "CollideActors", in_tree);
        game.call(source, "FireImpulse", [&](const std::string& name, uint8_t* to) { if (name == "Origin") std::memcpy(to, &origin, sizeof origin); });
        const float speed = game.speed(part);
        w.destroy(grenade);
        return speed;
    };
    const float much = w.get_float(source, "ImpulseStrength"), wide = w.get_float(source, "ImpulseRadius");
    CHECK(w.get_bool(source, "bVelChange"));
    const float near = speed_after(true, 100), far = speed_after(true, wide + 50), outside = speed_after(false, 100);
    std::printf("    %.3f metres a second from %.0f units, beyond the radius %.3f, out of the tree %.3f\n", double(near), double(much), double(far), double(outside));
    CHECK_NEAR(near, much / 50, .01f);
    CHECK_EQ(far, 0.f);
    CHECK_EQ(outside, 0.f);
}

// The rat of the factory is in the picture: the cook knows it by the factory, the game by its mesh.
TEST(me_loose_prop_what_a_factory_makes_is_drawn) {
    const char *data = std::getenv("ME_CAMPAIGN_DATA_ROOT"), *stage = std::getenv("ME_STORY_STAGE"), *table = std::getenv("ME_STORY_TABLE");
    if (!data || !stage || !table || !std::filesystem::exists(std::string(stage) + "/sp02/characters/cast.list")) {
        amrtest::skip("needs ME_CAMPAIGN_DATA_ROOT, ME_STORY_STAGE with the characters of SP02 and ME_STORY_TABLE");
        return;
    }
    std::ifstream input(table);
    campaign::add_chapters(input);
    Sp01VitaSession session;
    Sp01VitaOptions opt;
    opt.chapter = "SP02";
    opt.language = "FRA";
    opt.root = data;
    opt.stage = std::string(stage) + "/sp02";
    std::string why;
    if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why) || !session.resume_checkpoint("Gate_3", why)) {
        std::printf("    %s\n", why.c_str());
        CHECK(false);
        return;
    }
    auto& w = session.story().scene.world;
    auto* pc = w.local_player()->controller();
    const auto play = [&](int ticks) {
        PadSample pad{};
        pad.dt = kTick;
        for (int i = 0; i < ticks; ++i) CHECK(session.tick_pad(pad));
    };
    play(60);
    Object* op = nullptr;
    const auto* kind = w.linker().find_class("Engine.ActorFactoryPhysicsAsset");
    for (auto* o : w.linker().objects())
        if (o && o->props && o->cls && o->cls->path() == "Engine.SeqAct_ActorFactory")
            if (auto* f = w.get_object(o, "Factory"); f && f->is_a(kind)) op = o;
    CHECK(op != nullptr);
    if (!op) return;
    // She stands on the ledge where it falls and looks at it.
    auto* pawn = w.get_object(pc, "Pawn");
    const Vec3 stand{2240, -21150, -5370};
    const Rot3 look{-2000, -13000, 0};
    CHECK(session.load_characters(why));
    CHECK(w.kismet()->activate_input(op, 0));
    Object* rat = nullptr;
    int drawn = 0, vertices = 0;
    auto& cast = session.characters();
    for (int i = 0; i < 90; ++i) {
        w.set_vec(pawn, "Location", stand);
        w.set_vec(pawn, "Velocity", {});
        w.set_rot(pc, "Rotation", look);
        play(1);
        const auto* assets = w.linker().find_class("Engine.KAsset");
        size_t cursor = 0;
        while (auto* a = w.next_actor_of_class(assets, &cursor))
            if (a->export_index < 0) rat = a;
        if (!rat) continue;
        CHECK(session.capture_characters(why));
        for (size_t row = Sp01VitaCharacters::kFirstProp; row < Sp01VitaCharacters::kMaxDraws; ++row)
            if (cast.prop_component(row) == w.get_object(rat, "SkeletalMeshComponent")) {
                ++drawn;
                const auto& mesh = cast.npcs[size_t(cast.draw_mesh(row))];
                vertices = std::max(vertices, int(mesh.vertices.size()));
            }
    }
    for (const auto& line : cast.undrawn()) std::printf("    not drawn: %s\n", line.c_str());
    if (!why.empty()) std::printf("    %s\n", why.c_str());
    std::printf("    made %d, drawn on %d ticks with %d vertices\n", rat != nullptr, drawn, vertices);
    CHECK(rat != nullptr);
    CHECK(drawn > 30);
    for (const auto& line : cast.undrawn()) CHECK(line.find("SK_Rat") == std::string::npos);
}

// 0x00d4dd80. A volume that lets every line through stops a loose thing when it has BlockRigidBody, and the channels of the two agree.
TEST(me_loose_prop_stops_at_a_volume) {
    if (!has("Escape_Off")) return;
    enum Way { AsPlaced, NoBody, NoChannel, Ways };
    for (int way = 0; way < Ways; ++way) {
        Loose game("Escape_Off");
        auto& w = game.w;
        std::string why;
        CHECK(game.ground.geometry.build_level(w.linker(), "Escape_Off", &why));
        auto* door = game.placed("Escape_Off", "KActor_4");
        CHECK(door != nullptr);
        if (!door) return;
        // A volume with a free way to one of its sides.
        const auto* kind = w.linker().find_class("Engine.BlockingVolume");
        Object *volume = nullptr, *brush = nullptr;
        Vec3 start{}, side{}, face{};
        size_t cursor = 0;
        while (auto* o = volume ? nullptr : w.next_actor_of_class(kind, &cursor)) {
            auto* component = w.get_object(o, "BrushComponent");
            const auto shape = actor_shape(w, o);
            if (o->cls != kind || !component || !shape.valid() || !w.get_bool(component, "BlockRigidBody")) continue;
            const bool lines = w.get_bool(component, "BlockZeroExtent");
            w.set_bool(component, "BlockZeroExtent", false);
            for (const Vec3 to : {Vec3{1, 0, 0}, Vec3{-1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, -1, 0}}) {
                const Vec3 c = shape.location, h = shape.half_extent;
                const float far = std::fabs(to.x) * h.x + std::fabs(to.y) * h.y + 250;
                const Vec3 from{c.x - to.x * far, c.y - to.y * far, c.z}, end{from.x + to.x * 800, from.y + to.y * 800, c.z};
                SweepHit body{}, line{};
                if (!me_trace::body_ray(door, game.part(door), from, end, body) || body.component != component || body.time <= 0) continue;
                if (me_trace::world_ray(door, from, end, 0x86, line)) continue;
                volume = o; brush = component; start = from; side = to; face = body.location;
                break;
            }
            if (!volume) w.set_bool(component, "BlockZeroExtent", lines);
        }
        CHECK(volume != nullptr);
        if (!volume) return;
        auto* part = game.part(door);
        if (way == NoBody) w.set_bool(brush, "BlockRigidBody", false);
        if (way == NoChannel) w.set_byte(brush, "RBChannel", 15);
        w.set_vec(door, "Location", start);
        w.set_vec(door, "Velocity", {side.x * 1500, side.y * 1500, 0});
        game.call(part, "WakeRigidBody");
        CHECK_EQ(game.bodies.awake(), size_t(1));
        const auto along = [&](Vec3 v) { return (v.x - face.x) * side.x + (v.y - face.y) * side.y; };
        float farthest = along(start);
        for (int i = 0; i < 12; ++i) {
            game.bodies.step(w, kTick);
            farthest = std::max(farthest, along(w.get_vec(door, "Location")));
        }
        std::printf("    way %d, %s: the door starts %.0f before its side and comes to %.0f\n", way, volume->path().c_str(), double(-along(start)), double(farthest));
        CHECK_EQ(farthest < 5, way == AsPlaced);
    }
}

// MEASURE: the volumes that stop bodies but not lines, and the loose things and the armed people near them.
TEST(me_debug_body_volumes) {
    for (const char* level : {"Edge_Pt2_Spt", "Escape_Off", "Subway_Ren", "Subway_Tunnel_Spt", "Cranes_Plaza_Spt"}) {
        if (!has(level)) return;
        Loose game(level);
        auto& w = game.w;
        std::string why;
        CHECK(game.ground.geometry.build_level(w.linker(), level, &why));
        const auto* kind = w.linker().find_class("Engine.BlockingVolume");
        const auto* loose = w.linker().find_class("Engine.KActor");
        std::vector<std::pair<std::string, Vec3>> things;
        for (auto* o : w.linker().objects()) {
            if (!o || !o->package || o->package->name() != level || !o->cls || !o->is_a(w.actor_class()) || (o->flags & RF_ArchetypeObject)) continue;
            const std::string cls = o->cls->path();
            if (o->is_a(loose) || cls.find("KAsset") != std::string::npos || cls.find("Pickup") != std::string::npos || cls.find("SpawnMarker") != std::string::npos ||
                cls.find("SpawnPoint") != std::string::npos || cls.find("BotPawn") != std::string::npos) things.push_back({cls + " " + names().str(o->name), w.get_vec(o, "Location")});
        }
        int all = 0, body = 0, body_only = 0, near = 0;
        size_t cursor = 0;
        while (auto* o = w.next_actor_of_class(kind, &cursor)) {
            auto* component = w.get_object(o, "BrushComponent");
            if (!component) continue;
            ++all;
            Vec3 a{}, b{};
            const auto shape = actor_shape(w, o);
            const bool there = shape.valid(), stops = w.get_bool(component, "BlockRigidBody"), lines = w.get_bool(component, "BlockZeroExtent");
            if (all == 1) std::printf("    %s first volume channel %d\n", level, int(w.get_byte(component, "RBChannel")));
            body += stops;
            body_only += stops && !lines;
            a = {shape.location.x - shape.half_extent.x, shape.location.y - shape.half_extent.y, shape.location.z - shape.half_extent.z};
            b = {shape.location.x + shape.half_extent.x, shape.location.y + shape.half_extent.y, shape.location.z + shape.half_extent.z};
            if (stops && !lines) std::printf("      %s there %d: %.0f %.0f %.0f to %.0f %.0f %.0f, blocks %d %d\n", names().str(o->name).c_str(), there, double(a.x), double(a.y), double(a.z), double(b.x), double(b.y), double(b.z), w.get_bool(o, "bBlockActors"), w.get_bool(component, "BlockNonZeroExtent"));
            if (!stops || lines || !there) continue;
            bool any = false;
            for (const auto& [name, at] : things) {
                const auto away = [](float v, float lo, float hi) { return std::max({lo - v, v - hi, 0.f}); };
                const float x = away(at.x, a.x, b.x), y = away(at.y, a.y, b.y), z = away(at.z, a.z, b.z), far = std::sqrt(x * x + y * y + z * z);
                if (far > 500) continue;
                any = true;
                std::printf("      %s %.0f from %s at %.0f %.0f %.0f\n", names().str(o->name).c_str(), double(far), name.c_str(), double(at.x), double(at.y), double(at.z));
            }
            near += any;
        }
        std::printf("    %s: %d volumes, %d stop bodies, %d of them no lines, %zu loose things or places of people, %d volumes within 500\n", level, all, body, body_only, things.size(), near);
    }
}

// MEASURE: what the pile and the glass do when they are awake, on the ground of their own level.
TEST(me_debug_awake_groups) {
    struct Group { const char* level; int node; std::vector<int> who; };
    for (const Group& group : {Group{"Stormdrain_boss_Spt", 5872, {2704, 2705, 2706, 2707, 2708, 2709, 2710, 2711}}, Group{"Mall_Mall_Lw", 4332, {1997, 1998, 1999, 2000}}}) {
        if (!has(group.level)) return;
        Loose game(group.level);
        auto& w = game.w;
        instance_me_meshes(w);
        std::string why;
        CHECK(w.kismet()->initialize({group.level}, &why));
        const bool built = game.ground.geometry.build_level(w.linker(), group.level, &why);
        std::printf("    %s built %d %s\n", group.level, built, why.c_str());
        std::map<int, Object*> at;
        for (auto* o : w.linker().objects())
            if (o && o->package && o->package->name() == group.level) at[o->export_index + 1] = o;
        std::map<int, Vec3> stood;
        for (int n : group.who) if (at[n] && at[n]->is_a(w.actor_class())) {
            stood[n] = w.get_vec(at[n], "Location");
            std::printf("    %d %s %.0f %.0f %.0f physics %d hidden %d\n", n, at[n]->path().c_str(), double(stood[n].x), double(stood[n].y), double(stood[n].z), int(w.get_byte(at[n], "Physics")), w.get_bool(at[n], "bHidden"));
        }
        CHECK(w.kismet()->activate_input(at[group.node], 0));
        for (int i = 0; i < 3; ++i) w.kismet()->tick(kTick);
        std::printf("    awake %zu\n", game.bodies.awake());
        size_t rays = 0;
        int ticks = 0;
        for (; ticks < 1200 && game.bodies.awake(); ++ticks) { game.bodies.step(w, kTick); rays = std::max(rays, game.bodies.rays());
            if (ticks % 100 == 99) for (const auto& [n, o] : at) if (o && o->is_a(w.actor_class()) && game.bodies.part(o)) if (const auto* body = game.bodies.find(game.bodies.part(o)); !body->asleep)
                std::printf("    tick %d: %d %s awake, speed %.3f spin %.3f, %zu rays\n", ticks, n, names().str(o->name).c_str(), double(game.speed(game.bodies.part(o))), double(std::sqrt(body->angular.x * body->angular.x + body->angular.y * body->angular.y + body->angular.z * body->angular.z)), game.bodies.rays()); }
        std::printf("    %d ticks, still awake %zu, at most %zu rays a tick\n", ticks, game.bodies.awake(), rays);
        for (const auto& [n, was] : stood) { const Vec3 now = w.get_vec(at[n], "Location");
            std::printf("    %d moved %.1f %.1f %.1f\n", n, double(now.x - was.x), double(now.y - was.y), double(now.z - was.z)); }
    }
}
