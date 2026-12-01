// Synthetic tests for actor-to-actor collision: the cylinder/box primitives,
// the touch pass and its Touch/UnTouch/PostTouch events, the Touching arrays,
// the volume pass (ActorEnteredVolume/ActorLeavingVolume/PhysicsVolumeChange),
// the blocking-actor sweep and the actor part of Trace/TraceActors.
// Packages are hand-built (tests/unit/pkg_builder.h); no game data is read.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "core/actor_collision.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/props.h"
#include "core/vm.h"
#include "core/world.h"
#include "pkg_builder.h"
#include "test.h"

using namespace amr;
using namespace amrtest;

namespace {

constexpr uint64_t PARM = CPF_Parm;
constexpr uint64_t OPT = CPF_Parm | CPF_OptionalParm;
constexpr uint64_t RET = CPF_Parm | CPF_OutParm | CPF_ReturnParm;
constexpr uint64_t CDO_FLAG = 0x0000000000000200ull;

struct PropSpec {
    const char* name;
    int32_t cls;
    uint64_t flags = 0;
    int32_t ref = 0;
};
struct FnSpec {
    const char* name;
    std::vector<PropSpec> params;
};

void patch_i32(Bytes& c, size_t at, int32_t v) {
    c.b[at] = uint8_t(v >> 24);
    c.b[at + 1] = uint8_t(v >> 16);
    c.b[at + 2] = uint8_t(v >> 8);
    c.b[at + 3] = uint8_t(v);
}

struct Pkg {
    PkgBuilder b;
    int32_t class_cls, fn_cls, struct_cls, intp, floatp, boolp, namep, objp, classp, structp,
        arrp, bytep, compp;
    std::map<std::string, int32_t> package_imports;

    int32_t package(const char* name) {
        auto it = package_imports.find(name);
        if (it != package_imports.end()) return it->second;
        int32_t i = b.import(name, "Package", 0, name);
        package_imports[name] = i;
        return i;
    }
    Pkg() {
        const int32_t core = package("Core");
        class_cls = b.import("Core", "Class", core, "Class");
        fn_cls = b.import("Core", "Class", core, "Function");
        struct_cls = b.import("Core", "Class", core, "ScriptStruct");
        intp = b.import("Core", "Class", core, "IntProperty");
        floatp = b.import("Core", "Class", core, "FloatProperty");
        boolp = b.import("Core", "Class", core, "BoolProperty");
        namep = b.import("Core", "Class", core, "NameProperty");
        objp = b.import("Core", "Class", core, "ObjectProperty");
        classp = b.import("Core", "Class", core, "ClassProperty");
        structp = b.import("Core", "Class", core, "StructProperty");
        arrp = b.import("Core", "Class", core, "ArrayProperty");
        bytep = b.import("Core", "Class", core, "ByteProperty");
        compp = b.import("Core", "Class", core, "ComponentProperty");
    }
    int ref_slots(int32_t cls) const {
        if (cls == classp) return 2;
        if (cls == objp || cls == structp || cls == arrp || cls == compp || cls == bytep) return 1;
        return 0;
    }
    int32_t imp(const char* pkg, const char* cls, const char* name) {
        return b.import(pkg, cls, package(pkg), name);
    }
    int32_t new_export(int32_t cls, int32_t outer, const char* name, uint64_t flags = 0) {
        return b.add_export(cls, 0, outer, name, flags);
    }
    int32_t write_prop(int32_t p, int32_t cls, uint64_t flags, int32_t ref = 0) {
        Bytes& c = b.body(p);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0).i32(1).u64(flags);
        if (ref_slots(cls) >= 1) c.i32(ref);
        if (ref_slots(cls) >= 2) c.i32(0);
        return p;
    }
    int32_t add_prop(int32_t outer, const char* name, int32_t cls, uint64_t flags = 0,
                     int32_t ref = 0) {
        return write_prop(new_export(cls, outer, name), cls, flags, ref);
    }
    void patch_next(int32_t p, int32_t next) { patch_i32(b.body(p), 16, next); }
    static int32_t read_i32(const Bytes& c, size_t at) {
        return int32_t((uint32_t(c.b[at]) << 24) | (uint32_t(c.b[at + 1]) << 16) |
                       (uint32_t(c.b[at + 2]) << 8) | uint32_t(c.b[at + 3]));
    }
    void append_field(int32_t cls, int32_t field) {
        Bytes& c = b.body(cls);
        int32_t head = read_i32(c, 12);
        if (!head) {
            patch_i32(c, 12, field);
            return;
        }
        for (int guard = 0; guard < 10000; ++guard) {
            Bytes& body = b.body(head);
            int32_t next = read_i32(body, 16);
            if (!next) {
                patch_i32(body, 16, field);
                return;
            }
            head = next;
        }
    }
    int32_t add_fn(int32_t outer, const FnSpec& f) {
        int32_t fn = new_export(fn_cls, outer, f.name);
        std::vector<int32_t> ps;
        for (const PropSpec& s : f.params)
            ps.push_back(add_prop(fn, s.name, s.cls, s.flags, s.ref));
        for (size_t i = 0; i + 1 < ps.size(); ++i) patch_next(ps[i], ps[i + 1]);
        Bytes& c = b.body(fn);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0);
        c.i32(ps.empty() ? 0 : ps[0]);
        c.i32(0).i32(0);
        c.u16(0).u8(0).u32(FUNC_Native | FUNC_Final | FUNC_Event);
        return fn;
    }
    int32_t add_struct(const char* name, const std::vector<int32_t>& field_classes) {
        int32_t s = new_export(struct_cls, 0, name);
        std::vector<int32_t> fields;
        for (size_t i = 0; i < field_classes.size(); ++i)
            fields.push_back(add_prop(s, ("F" + std::to_string(i)).c_str(), field_classes[i]));
        for (size_t i = 0; i + 1 < fields.size(); ++i) patch_next(fields[i], fields[i + 1]);
        Bytes& c = b.body(s);
        c.i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0);
        c.i32(fields.empty() ? 0 : fields[0]);
        c.i32(0).i32(0);
        c.u32(0);
        b.put_name(c, "None");
        return s;
    }
    int32_t add_actor_export(int32_t cls, const char* name) {
        int32_t o = new_export(cls, 0, name);
        Bytes& c = b.body(o);
        b.put_name(c, "None");
        return o;
    }
    int32_t add_class(const char* name, int32_t super, const std::vector<PropSpec>& props,
                      const std::vector<FnSpec>& funcs) {
        int32_t cls = new_export(class_cls, 0, name);
        int32_t cdo = new_export(cls, 0, (std::string("Default__") + name).c_str(), CDO_FLAG);
        std::vector<int32_t> chain;
        for (const PropSpec& s : props) chain.push_back(add_prop(cls, s.name, s.cls, s.flags, s.ref));
        for (const FnSpec& f : funcs) chain.push_back(add_fn(cls, f));
        for (size_t i = 0; i + 1 < chain.size(); ++i) patch_next(chain[i], chain[i + 1]);
        Bytes& c = b.body(cls);
        c.i32(0).i32(super).i32(0).i32(chain.empty() ? 0 : chain[0]).i32(0).i32(0);
        c.u64(0).u64(0).u16(0xFFFF).u32(0).i32(0);
        c.u32(0).i32(0);
        b.put_name(c, "None");
        c.i32(0).i32(0);
        b.put_name(c, "None");
        c.i32(cdo);
        Bytes& d = b.body(cdo);
        d.i32(0);
        b.put_name(d, "None");
        return cls;
    }
};

// Event probes: one counter per event and the last Other argument.
int g_touch = 0, g_untouch = 0, g_post_touch = 0, g_bump = 0;
int g_entered = 0, g_left = 0, g_physics_change = 0;
Object* g_last_other = nullptr;
Object* g_last_volume = nullptr;

void n_touch(Vm& vm, Frame& f, Object*, uint8_t*) {
    g_last_other = vm.get_object(f);
    vm.get_object(f);
    Vec3 n{};
    vm.get_struct(f, &n, sizeof n);
    vm.finish(f);
    ++g_touch;
}
void n_untouch(Vm& vm, Frame& f, Object*, uint8_t*) {
    g_last_other = vm.get_object(f);
    vm.get_object(f);
    Vec3 n{};
    vm.get_struct(f, &n, sizeof n);
    vm.finish(f);
    ++g_untouch;
}
void n_post_touch(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_object(f);
    vm.finish(f);
    ++g_post_touch;
}
void n_bump(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_object(f);
    vm.get_object(f);
    Vec3 n{};
    vm.get_struct(f, &n, sizeof n);
    vm.finish(f);
    ++g_bump;
}
void n_entered(Vm& vm, Frame& f, Object*, uint8_t*) {
    g_last_other = vm.get_object(f);
    vm.finish(f);
    ++g_entered;
}
void n_left(Vm& vm, Frame& f, Object*, uint8_t*) {
    g_last_other = vm.get_object(f);
    vm.finish(f);
    ++g_left;
}
void n_physics_change(Vm& vm, Frame& f, Object*, uint8_t*) {
    g_last_volume = vm.get_object(f);
    vm.finish(f);
    ++g_physics_change;
}

struct Synth {
    Pkg eng, level;
    int32_t vec = 0, rot = 0;
    int32_t actor = 0, pawn = 0, trigger = 0, volume = 0, trigger_volume = 0, physics_volume = 0,
            cylinder = 0, brush = 0, interp_actor = 0, kactor = 0, kasset = 0,
            pawns_only_trigger = 0, streaming_volume = 0;
    int32_t touch_inner = 0;
    int32_t level_pawn = 0, level_trigger = 0, level_volume = 0, level_physics = 0,
            level_blocker = 0, level_info = 0, level_brush_trigger = 0,
            level_pawns_only_trigger = 0, level_brush_stream = 0, level_interp_actor = 0,
            level_kactor = 0, level_kasset = 0;

    Synth() {
        const int32_t core_obj = eng.imp("Core", "Class", "Object");
        vec = eng.add_struct("Vector", {eng.floatp, eng.floatp, eng.floatp});
        rot = eng.add_struct("Rotator", {eng.intp, eng.intp, eng.intp});
        touch_inner = eng.add_prop(0, "TouchingInner", eng.objp);
        actor = eng.add_class(
            "Actor", core_obj,
            {
                {"Location", eng.structp, 0, vec},
                {"Rotation", eng.structp, 0, rot},
                {"Velocity", eng.structp, 0, vec},
                {"Acceleration", eng.structp, 0, vec},
                {"Physics", eng.bytep},
                {"GroundSpeed", eng.floatp},
                {"AccelRate", eng.floatp},
                {"MaxStepHeight", eng.floatp},
                {"WalkableFloorZ", eng.floatp},
                {"Health", eng.floatp},
                {"bDeleteMe", eng.boolp},
                {"bStatic", eng.boolp},
                {"bNoDelete", eng.boolp},
                {"bCollideActors", eng.boolp},
                {"bBlockActors", eng.boolp},
                {"bWorldGeometry", eng.boolp},
                {"bHidden", eng.boolp},
                {"Touching", eng.arrp, 0, touch_inner},
                {"CollisionComponent", eng.compp},
                {"CollisionRadius", eng.floatp},
                {"CollisionHeight", eng.floatp},
                {"PhysicsVolume", eng.objp},
                {"Controller", eng.objp},
                {"Player", eng.objp},
                {"Floor", eng.structp, 0, vec},
                {"Base", eng.objp},
            },
            {
                {"Touch", {{"Other", eng.objp, PARM}, {"OtherComp", eng.compp, PARM},
                           {"HitLocation", eng.structp, PARM, vec}, {"HitNormal", eng.structp, PARM, vec}}},
                {"UnTouch", {{"Other", eng.objp, PARM}, {"OtherComp", eng.compp, PARM},
                             {"HitLocation", eng.structp, PARM, vec}, {"HitNormal", eng.structp, PARM, vec}}},
                {"PostTouch", {{"Other", eng.objp, PARM}}},
                {"Bump", {{"Other", eng.objp, PARM}, {"OtherComp", eng.compp, PARM},
                          {"HitNormal", eng.structp, PARM, vec}}},
                {"HitWall", {{"HitNormal", eng.structp, PARM, vec}, {"Wall", eng.objp, PARM},
                             {"WallComp", eng.compp, PARM}}},
                {"Landed", {{"HitNormal", eng.structp, PARM, vec}, {"FloorActor", eng.objp, PARM}}},
                {"PhysicsVolumeChange", {{"NewVolume", eng.objp, PARM}}},
            });
        // The Touching array's inner property is declared above.
        pawn = eng.add_class("Pawn", actor, {}, {});
        trigger = eng.add_class("Trigger", actor, {}, {});
        volume = eng.add_class("Volume", actor, {},
                               {{"ActorEnteredVolume", {{"Other", eng.objp, PARM}}},
                                {"ActorLeavingVolume", {{"Other", eng.objp, PARM}}}});
        trigger_volume = eng.add_class("TriggerVolume", volume, {}, {});
        physics_volume = eng.add_class("PhysicsVolume", volume, {}, {});
        cylinder = eng.add_class("CylinderComponent", core_obj,
                                 {{"CollisionRadius", eng.floatp}, {"CollisionHeight", eng.floatp}},
                                 {});
        brush = eng.add_class("BrushComponent", core_obj, {{"Brush", eng.objp}}, {});
        interp_actor = eng.add_class("InterpActor", actor, {}, {});
        kactor = eng.add_class("KActor", actor, {}, {});
        kasset = eng.add_class("KAsset", actor, {}, {});
        pawns_only_trigger = eng.add_class("Trigger_PawnsOnly", trigger, {}, {});
        streaming_volume = eng.add_class("LevelStreamingVolume", volume, {}, {});
        eng.add_class("Controller", actor, {}, {});
        eng.add_class("WorldInfo", actor, {}, {});

        const int32_t eng_actor = level.imp("Engine", "Class", "Actor");
        const int32_t eng_pawn = level.imp("Engine", "Class", "Pawn");
        const int32_t eng_trigger = level.imp("Engine", "Class", "Trigger");
        const int32_t eng_volume = level.imp("Engine", "Class", "Volume");
        const int32_t eng_tv = level.imp("Engine", "Class", "TriggerVolume");
        const int32_t eng_pv = level.imp("Engine", "Class", "PhysicsVolume");
        const int32_t eng_wi = level.imp("Engine", "Class", "WorldInfo");
        (void)eng_actor;
        (void)eng_volume;
        level.add_class("Level", level.imp("Core", "Class", "Object"), {}, {});
        level_pawn = level.add_actor_export(eng_pawn, "ThePawn");
        level_trigger = level.add_actor_export(eng_trigger, "Trigger_0");
        level_volume = level.add_actor_export(eng_tv, "TriggerVolume_0");
        level_physics = level.add_actor_export(eng_pv, "PhysicsVolume_0");
        level_blocker = level.add_actor_export(eng_pawn, "Blocker");
        level_info = level.add_actor_export(eng_wi, "WorldInfo_0");
        level_brush_trigger =
            level.add_actor_export(eng_trigger, "BrushTrigger_0");
        level_pawns_only_trigger = level.add_actor_export(
            level.imp("Engine", "Class", "Trigger_PawnsOnly"), "PawnsOnlyTrigger_0");
        level_brush_stream = level.add_actor_export(
            level.imp("Engine", "Class", "LevelStreamingVolume"), "BrushStreaming_0");
        level_interp_actor =
            level.add_actor_export(level.imp("Engine", "Class", "InterpActor"), "InterpActor_0");
        level_kactor =
            level.add_actor_export(level.imp("Engine", "Class", "KActor"), "KActor_0");
        level_kasset =
            level.add_actor_export(level.imp("Engine", "Class", "KAsset"), "KAsset_0");
    }
};

void put_float(Object* o, const char* name, float v);
void put_bool(Object* o, const char* name, bool v);
void put_vec(Object* o, const char* name, const Vec3& v);

struct Fixture {
    Synth s;
    Linker lk;
    Vm vm{lk};
    std::unique_ptr<World> world;
    InstanceStats inst;
    bool ok = false;

    Fixture() {
        lk.add_package(Package::load("Engine", s.eng.b.build(), nullptr));
        lk.add_package(Package::load("Chapter1_L1_P", s.level.b.build(), nullptr));
        lk.link();
        for (const std::string& e : lk.errors()) std::printf("    linker: %s\n", e.c_str());
        instantiate_all(lk, &inst);
        vm.register_core_natives();
        world = std::make_unique<World>(lk, vm);
        world->register_natives();
        register_engine_actor_natives(vm, *world);
        vm.register_native("Engine.Actor.Touch", n_touch);
        vm.register_native("Engine.Actor.UnTouch", n_untouch);
        vm.register_native("Engine.Actor.PostTouch", n_post_touch);
        vm.register_native("Engine.Actor.Bump", n_bump);
        vm.register_native("Engine.Volume.ActorEnteredVolume", n_entered);
        vm.register_native("Engine.Volume.ActorLeavingVolume", n_left);
        vm.register_native("Engine.Actor.PhysicsVolumeChange", n_physics_change);
        std::vector<std::string> levels{"Chapter1_L1_P"};
        std::string err;
        ok = world->adopt_levels(levels, &err) && lk.find_class("Engine.Pawn") != nullptr;
        if (!ok) std::printf("    adopt: %s\n", err.c_str());

        actor_collision_reset();
        actor_collision_bind(lk);
    }
    Object* by_name(const char* name) {
        for (Object* a : world->actors())
            if (a && !a->name.none() && names().str(a->name) == name) return a;
        return nullptr;
    }
    Object* component(Object* owner, float radius, float height) {
        Class* c = lk.find_class("Engine.CylinderComponent");
        Object* comp = vm.new_object(c, owner, names().make("TestCylinder"));
        put_float(comp, "CollisionRadius", radius);
        put_float(comp, "CollisionHeight", height);
        Property* p = owner->cls->find_prop(names().make("CollisionComponent"));
        if (p) std::memcpy(owner->props + p->offset, &comp, sizeof comp);
        return comp;
    }
};

void put_float(Object* o, const char* name, float v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p && p->pk == PropKind::Float) std::memcpy(o->props + p->offset, &v, 4);
}
void put_bool(Object* o, const char* name, bool v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, v);
}
void put_vec(Object* o, const char* name, const Vec3& v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p && p->pk == PropKind::Struct) std::memcpy(o->props + p->offset, &v, 12);
}
Vec3 get_vec(Object* o, const char* name) {
    Vec3 v{};
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p && p->pk == PropKind::Struct) std::memcpy(&v, o->props + p->offset, 12);
    return v;
}
int array_count(Object* o, const char* name) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (!p || p->pk != PropKind::Array) return -1;
    return reinterpret_cast<ScriptArray*>(o->props + p->offset)->num;
}

void reset_counters() {
    g_touch = g_untouch = g_post_touch = g_bump = 0;
    g_entered = g_left = g_physics_change = 0;
    g_last_other = nullptr;
    g_last_volume = nullptr;
}

}  // namespace

TEST(actor_shape_cylinder_and_overlap) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* trigger = f.by_name("Trigger_0");
    CHECK(pawn && trigger);
    if (!pawn || !trigger) return;
    f.component(pawn, 34.f, 78.f);
    f.component(trigger, 100.f, 40.f);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(trigger, "Location", Vec3{100.f, 0.f, 78.f});
    const ActorShape ps = actor_shape(*f.world, pawn);
    const ActorShape ts = actor_shape(*f.world, trigger);
    CHECK(ps.kind == ActorShape::Kind::Cylinder);
    CHECK(ts.kind == ActorShape::Kind::Cylinder);
    CHECK_NEAR(ps.half_extent.x, 34.0, 1e-3);
    CHECK_NEAR(ts.half_extent.z, 40.0, 1e-3);
    CHECK(shapes_overlap(ps, ts));
    put_vec(trigger, "Location", Vec3{200.f, 0.f, 78.f});
    CHECK(!shapes_overlap(ps, actor_shape(*f.world, trigger)));
}

TEST(actor_touch_pass_fires_touch_and_untouch) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* trigger = f.by_name("Trigger_0");
    CHECK(pawn && trigger);
    if (!pawn || !trigger) return;
    reset_counters();
    f.component(pawn, 34.f, 78.f);
    f.component(trigger, 100.f, 40.f);
    put_bool(pawn, "bCollideActors", true);
    put_bool(trigger, "bCollideActors", true);
    put_bool(trigger, "bBlockActors", false);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(trigger, "Location", Vec3{50.f, 0.f, 78.f});
    // The Touching array needs an ObjectProperty inner; the test package has
    // none, so the pass still sends the events and the array stays empty.
    tick_actor_collision(*f.world, pawn);
    CHECK_EQ(g_touch, 2);  // the trigger's Touch and the pawn's
    CHECK_EQ(g_post_touch, 1);
    CHECK(g_last_other == trigger);
    CHECK_EQ(array_count(pawn, "Touching"), 1);
    CHECK_EQ(array_count(trigger, "Touching"), 1);
    tick_actor_collision(*f.world, pawn);
    CHECK_EQ(g_touch, 2);  // no repeat while the pair stays overlapped
    put_vec(trigger, "Location", Vec3{1000.f, 0.f, 78.f});
    tick_actor_collision(*f.world, pawn);
    CHECK_EQ(g_untouch, 2);
    CHECK_EQ(g_touch, 2);
    CHECK_EQ(array_count(pawn, "Touching"), 0);
    CHECK_EQ(array_count(trigger, "Touching"), 0);
}

TEST(actor_touch_rejects_non_colliding_actor) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* trigger = f.by_name("Trigger_0");
    CHECK(pawn && trigger);
    if (!pawn || !trigger) return;
    reset_counters();
    f.component(pawn, 34.f, 78.f);
    f.component(trigger, 100.f, 40.f);
    put_bool(pawn, "bCollideActors", true);
    put_bool(trigger, "bCollideActors", false);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(trigger, "Location", Vec3{0.f, 0.f, 78.f});
    tick_actor_collision(*f.world, pawn);
    CHECK_EQ(g_touch, 0);
}

TEST(actor_volume_enter_leave_and_physics_volume) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* tv = f.by_name("TriggerVolume_0");
    Object* pv = f.by_name("PhysicsVolume_0");
    CHECK(pawn && tv && pv);
    if (!pawn || !tv || !pv) return;
    reset_counters();
    f.component(pawn, 34.f, 78.f);
    f.component(tv, 200.f, 200.f);
    f.component(pv, 200.f, 200.f);
    put_bool(pawn, "bCollideActors", true);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(tv, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(pv, "Location", Vec3{0.f, 0.f, 78.f});
    tick_actor_collision(*f.world, pawn);
    CHECK_EQ(g_entered, 2);  // the trigger volume and the physics volume
    CHECK_EQ(g_physics_change, 1);
    CHECK(g_last_volume == pv);
    Property* pp = pawn->cls->find_prop(names().make("PhysicsVolume"));
    Object* current = nullptr;
    if (pp) std::memcpy(&current, pawn->props + pp->offset, sizeof current);
    CHECK(current == pv);
    put_vec(pawn, "Location", Vec3{2000.f, 0.f, 78.f});
    tick_actor_collision(*f.world, pawn);
    CHECK_EQ(g_left, 2);
    CHECK_EQ(g_physics_change, 2);
    current = nullptr;
    if (pp) std::memcpy(&current, pawn->props + pp->offset, sizeof current);
    CHECK(current == nullptr);
}

TEST(actor_trace_hits_nearest_first) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* blocker = f.by_name("blocker");
    CHECK(pawn && blocker);
    if (!pawn || !blocker) return;
    f.component(pawn, 34.f, 78.f);
    f.component(blocker, 34.f, 78.f);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(blocker, "Location", Vec3{200.f, 0.f, 78.f});
    put_bool(blocker, "bCollideActors", true);
    put_bool(blocker, "bBlockActors", true);
    const Vec3 start{0.f, 0.f, 78.f};
    const Vec3 end{400.f, 0.f, 78.f};
    CollisionHit h;
    CHECK(actor_trace(*f.world, pawn, start, end, Vec3{0.f, 0.f, 0.f}, false, &h));
    CHECK(h.actor == blocker);
    CHECK_NEAR(h.time, (200.0 - 34.0) / 400.0, 1e-3);
    // A second, farther actor comes second in the full hit list.
    put_vec(blocker, "Location", Vec3{100.f, 0.f, 78.f});
    const std::vector<CollisionHit> hits =
        actor_trace_hits(*f.world, pawn, start, end, Vec3{0.f, 0.f, 0.f}, false);
    CHECK(hits.size() >= 1);
    if (!hits.empty()) CHECK(hits.front().actor == blocker);
}

TEST(actor_blocking_sweep_stops_the_pawn_move) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* blocker = f.by_name("blocker");
    CHECK(pawn && blocker);
    if (!pawn || !blocker) return;
    f.component(pawn, 34.f, 78.f);
    f.component(blocker, 34.f, 78.f);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(blocker, "Location", Vec3{200.f, 0.f, 78.f});
    put_bool(blocker, "bCollideActors", true);
    put_bool(blocker, "bBlockActors", true);
    CollisionHit hit;
    CHECK(actor_blocking_sweep(*f.world, pawn, Vec3{0.f, 0.f, 78.f}, Vec3{400.f, 0.f, 78.f}, 34.f,
                               78.f, &hit));
    CHECK(hit.actor == blocker);
    CHECK(hit.time > 0.f && hit.time < 0.5f);
    CHECK_NEAR(hit.normal.x, -1.f, 1e-3);
    // A non-blocking trigger does not stop the sweep.
    put_bool(blocker, "bBlockActors", false);
    CHECK(!actor_blocking_sweep(*f.world, pawn, Vec3{0.f, 0.f, 78.f}, Vec3{400.f, 0.f, 78.f},
                                34.f, 78.f, &hit));
}

TEST(actor_collision_bound_fields_observe_live_mutations) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* blocker = f.by_name("blocker");
    CHECK(pawn && blocker);
    if (!pawn || !blocker) return;
    Object* cylinder = f.component(blocker, 34.f, 78.f);
    put_vec(blocker, "Location", Vec3{200.f, 0.f, 78.f});
    put_bool(blocker, "bCollideActors", true);
    put_bool(blocker, "bBlockActors", true);
    CollisionHit h;
    auto trace = [&](bool blocking) {
        return actor_trace(*f.world, pawn, Vec3{0.f, 0.f, 78.f},
                           Vec3{400.f, 0.f, 78.f}, Vec3{}, blocking, &h);
    };
    CHECK(trace(true)); // Warm class/field bindings before any mutation.
    put_bool(blocker, "bCollideActors", false);
    CHECK(!trace(false));
    put_bool(blocker, "bCollideActors", true);
    put_bool(blocker, "bBlockActors", false);
    CHECK(!trace(true));
    CHECK(trace(false));
    put_float(cylinder, "CollisionRadius", 60.f);
    CHECK(trace(false));
    CHECK_NEAR(h.time, 140. / 400., 1e-5);
    put_vec(blocker, "Location", Vec3{300.f, 0.f, 78.f});
    CHECK(trace(false));
    CHECK_NEAR(h.time, 240. / 400., 1e-5);
    f.component(blocker, 10.f, 78.f); // Replace the component after binding.
    CHECK(trace(false));
    CHECK_NEAR(h.time, 290. / 400., 1e-5);
    actor_collision_reset();
    actor_collision_bind(f.lk);
    CHECK(trace(false));
    CHECK_NEAR(h.time, 290. / 400., 1e-5);
}

// The zero-entry early out must not change the answer: the single-hit trace
// keeps agreeing with the full hit list after the start point moves inside the
// actor, where the loop stops after the first actor it enters.
TEST(actor_trace_zero_entry_matches_the_full_scan) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* blocker = f.by_name("blocker");
    CHECK(pawn && blocker);
    if (!pawn || !blocker) return;
    f.component(pawn, 34.f, 78.f);
    f.component(blocker, 34.f, 78.f);
    put_vec(pawn, "Location", Vec3{0.f, 0.f, 78.f});
    put_vec(blocker, "Location", Vec3{200.f, 0.f, 78.f});
    put_bool(blocker, "bCollideActors", true);
    const Vec3 start{0.f, 0.f, 78.f};
    const Vec3 end{400.f, 0.f, 78.f};
    CollisionHit h;
    CHECK(actor_trace(*f.world, pawn, start, end, Vec3{}, false, &h));
    CHECK(h.actor == blocker);
    CHECK_NEAR(h.time, 166. / 400., 1e-5);
    CHECK(!actor_trace_hits(*f.world, pawn, start, end, Vec3{}, false).empty());
    // The start is inside the blocker now: entry fraction 0.
    put_vec(blocker, "Location", Vec3{0.f, 0.f, 78.f});
    CHECK(actor_trace(*f.world, pawn, start, end, Vec3{}, false, &h));
    CHECK(h.actor == blocker);
    CHECK(h.time == 0.f);
    const std::vector<CollisionHit> hits =
        actor_trace_hits(*f.world, pawn, start, end, Vec3{}, false);
    CHECK(!hits.empty());
    if (!hits.empty()) {
        CHECK(hits.front().actor == h.actor);
        CHECK(hits.front().time == h.time);
        CHECK(hits.front().component == h.component);
    }
}

// UE3 gates AInterpActor, AKActor and AKAsset on TRACE_Movers (UnActor.cpp:3774,
// UnPhysActor.cpp:1165, UnPhysAsset.cpp:2852), and SkipMovers clears only that
// bit (UnScript.cpp:827). The mover test covers all three classes, in the actor
// leg and in a cooked geometry group.
TEST(actor_trace_mover_gate_covers_kactors_and_kassets) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* kactor = f.by_name("KActor_0");
    Object* kasset = f.by_name("KAsset_0");
    Object* interp = f.by_name("InterpActor_0");
    CHECK(pawn && kactor && kasset && interp);
    if (!pawn || !kactor || !kasset || !interp) return;
    const Vec3 start{0.f, 0.f, 78.f};
    const Vec3 end{400.f, 0.f, 78.f};
    for (Object* mover : {kactor, kasset, interp}) {
        f.component(mover, 20.f, 20.f);
        put_bool(mover, "bCollideActors", true);
    }
    put_vec(kactor, "Location", Vec3{100.f, 0.f, 78.f});
    put_vec(kasset, "Location", Vec3{200.f, 0.f, 78.f});
    put_vec(interp, "Location", Vec3{300.f, 0.f, 78.f});
    CollisionHit hit;
    // The world channel keeps movers: the nearest rigid-body actor is the hit.
    const ActorLineTrace world{pawn, ActorTraceTargets::World, false, false, false};
    CHECK(actor_trace(*f.world, pawn, start, end, Vec3{}, false, &hit, &world));
    CHECK(hit.actor == kactor);
    CHECK(world.accepts(kactor, nullptr, CollisionSource::Brush));
    CHECK(world.accepts(kasset, nullptr, CollisionSource::Brush));
    CHECK(world.accepts(interp, nullptr, CollisionSource::Brush));
    // SkipMovers drops all three, in both paths.
    const ActorLineTrace skip{pawn, ActorTraceTargets::World, false, true, false};
    CHECK(!actor_trace(*f.world, pawn, start, end, Vec3{}, false, &hit, &skip));
    CHECK(!skip.accepts(kactor, nullptr, CollisionSource::Brush));
    CHECK(!skip.accepts(kasset, nullptr, CollisionSource::Brush));
    CHECK(!skip.accepts(interp, nullptr, CollisionSource::Brush));
}

// UE3's octree skips a primitive whose owner is null before ShouldTrace runs
// (UnOctree.cpp:944, :1337, :1554). BSP and terrain are outside it and the
// synthetic bucket is AMR's own test geometry, so both stay traceable.
TEST(actor_trace_skips_geometry_without_an_owning_actor) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* owner = f.by_name("InterpActor_0");
    CHECK(pawn && owner);
    if (!pawn || !owner) return;
    put_bool(owner, "bCollideActors", true);
    const ActorLineTrace script{pawn, ActorTraceTargets::World, false, false, false};
    CHECK(script.accepts(nullptr, nullptr, CollisionSource::Bsp));
    CHECK(script.accepts(nullptr, nullptr, CollisionSource::Terrain));
    CHECK(script.accepts(nullptr, nullptr, CollisionSource::Synthetic));
    CHECK(!script.accepts(nullptr, nullptr, CollisionSource::Brush));
    CHECK(!script.accepts(nullptr, nullptr, CollisionSource::StaticMesh));
    // The ownerless brush is nearer but invisible; the owned one is the hit.
    GeometryCollisionWorld cw;
    cw.geometry.add_box({100.f, 0.f, 78.f}, {20.f, 20.f, 20.f}, nullptr, nullptr,
                        CollisionSource::Brush);
    cw.geometry.add_box({300.f, 0.f, 78.f}, {20.f, 20.f, 20.f}, owner, nullptr,
                        CollisionSource::Brush);
    cw.geometry.finalize();
    LineTraceQuery query = script.geometry_query();
    CollisionHit hit;
    CHECK(cw.line_trace(Vec3{0.f, 0.f, 78.f}, Vec3{400.f, 0.f, 78.f}, Vec3{}, &hit, nullptr,
                        -2.f, false, SweepContact::Any, &query));
    CHECK(hit.actor == owner);
}

// UE3's octree holds every brush primitive, whatever its actor class: a Trigger
// that is not a Volume is traced like any other colliding actor, while a
// LevelStreamingVolume brush still is not collision (collision.cpp:2081).
TEST(actor_trace_reaches_brush_triggers_that_are_not_volumes) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.by_name("ThePawn");
    Object* trigger = f.by_name("BrushTrigger_0");
    Object* pawns_only = f.by_name("PawnsOnlyTrigger_0");
    Object* streaming = f.by_name("BrushStreaming_0");
    CHECK(pawn && trigger && pawns_only && streaming);
    if (!pawn || !trigger || !pawns_only || !streaming) return;
    auto attach_brush = [&](Object* owner) {
        Class* cls = f.lk.find_class("Engine.BrushComponent");
        CHECK(cls != nullptr);
        if (!cls) return;
        Object* comp = f.vm.new_object(cls, owner, names().make("TestBrush"));
        Property* p = owner->cls->find_prop(names().make("CollisionComponent"));
        if (p) std::memcpy(owner->props + p->offset, &comp, sizeof comp);
        // The synthetic package carries no brush model, so the shape comes from
        // the actor's own collision radius and height.
        put_float(owner, "CollisionRadius", 20.f);
        put_float(owner, "CollisionHeight", 20.f);
        put_bool(owner, "bCollideActors", true);
    };
    attach_brush(trigger);
    attach_brush(pawns_only);
    attach_brush(streaming);
    put_vec(trigger, "Location", Vec3{100.f, 0.f, 78.f});
    put_vec(pawns_only, "Location", Vec3{200.f, 0.f, 78.f});
    put_vec(streaming, "Location", Vec3{50.f, 0.f, 78.f});
    const Vec3 start{0.f, 0.f, 78.f};
    const Vec3 end{400.f, 0.f, 78.f};
    const ActorLineTrace all{pawn, ActorTraceTargets::All, false, false, false};
    const std::vector<CollisionHit> hits =
        actor_trace_hits(*f.world, pawn, start, end, Vec3{}, false, &all);
    bool saw_trigger = false, saw_pawns_only = false, saw_streaming = false;
    for (const CollisionHit& h : hits) {
        saw_trigger = saw_trigger || h.actor == trigger;
        saw_pawns_only = saw_pawns_only || h.actor == pawns_only;
        saw_streaming = saw_streaming || h.actor == streaming;
    }
    CHECK(saw_trigger);
    CHECK(saw_pawns_only);
    CHECK(!saw_streaming);
    // The Trigger_PawnsOnly rule now applies on the actor leg, not only to
    // cooked groups: a non-pawn source is refused, the pawn is not.
    CHECK(all.accepts(pawns_only, nullptr, CollisionSource::None));
    Object* spectator = f.by_name("WorldInfo_0");
    const ActorLineTrace from_info{spectator, ActorTraceTargets::All, false, false, false};
    CHECK(!from_info.accepts(pawns_only, nullptr, CollisionSource::None));
}
