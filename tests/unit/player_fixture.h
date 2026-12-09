// The synthetic Engine package, level and world that the player and pawn
// movement tests share. Include it from one test translation unit per binary.
#pragma once

#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <unistd.h>

#include "core/instance.h"
#include "core/level_collision.h"
#include "core/linker.h"
#include "core/movement.h"
#include "core/natives_engine.h"
#include "core/player.h"
#include "core/props.h"
#include "core/script.h"
#include "core/vm.h"
#include "core/world.h"
#include "pkg_builder.h"
#include "test.h"

using namespace amr;
using namespace amrtest;

namespace {

constexpr uint64_t PARM = CPF_Parm;
constexpr uint64_t OPT = CPF_Parm | CPF_OptionalParm;
constexpr uint64_t OUT = CPF_Parm | CPF_OutParm;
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
    int32_t class_cls, fn_cls, struct_cls, enum_cls;
    int32_t intp, floatp, boolp, namep, strp, objp, classp, structp, arrp, bytep, compp;
    std::map<std::string, int32_t> package_imports;

    int32_t package(const char* name) {
        auto it = package_imports.find(name);
        if (it != package_imports.end()) return it->second;
        int32_t i = b.import(name, "Package", 0, name);
        package_imports[name] = i;
        return i;
    }
    Pkg() {
        class_cls = b.import("Core", "Class", package("Core"), "Class");
        const int32_t core = package("Core");
        fn_cls = b.import("Core", "Class", core, "Function");
        struct_cls = b.import("Core", "Class", core, "ScriptStruct");
        enum_cls = b.import("Core", "Class", core, "Enum");
        intp = b.import("Core", "Class", core, "IntProperty");
        floatp = b.import("Core", "Class", core, "FloatProperty");
        boolp = b.import("Core", "Class", core, "BoolProperty");
        namep = b.import("Core", "Class", core, "NameProperty");
        strp = b.import("Core", "Class", core, "StrProperty");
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
        for (size_t i = 0; i < field_classes.size(); ++i) {
            const std::string fn = "F" + std::to_string(i);
            fields.push_back(add_prop(s, fn.c_str(), field_classes[i]));
        }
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
    // A level actor: an ordinary export whose body is an empty tagged list.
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

struct Synth {
    Pkg eng, level;
    int32_t vec = 0, rot = 0;
    int32_t object_cls, actor, pawn, world_info, local_player, player_input, camera, controller,
        player_controller;
    int32_t level_cls, level_pawn, level_world_info;

    Synth() {
        const int32_t core_obj = eng.imp("Core", "Class", "Object");
        vec = eng.add_struct("Vector", {eng.floatp, eng.floatp, eng.floatp});
        rot = eng.add_struct("Rotator", {eng.intp, eng.intp, eng.intp});
        object_cls = eng.add_class("TestObject", core_obj,
                                   {{"Outer", eng.objp}},
                                   {});
        actor = eng.add_class(
            "Actor", object_cls,
            {
                {"Location", eng.structp, 0, vec},
                {"Rotation", eng.structp, 0, rot},
                {"Velocity", eng.structp, 0, vec},
                {"Acceleration", eng.structp, 0, vec},
                {"RotationRate", eng.structp, 0, rot},
                {"DesiredRotation", eng.structp, 0, rot},
                {"Physics", eng.bytep},
                {"GroundSpeed", eng.floatp},
                {"AccelRate", eng.floatp},
                {"bCollideActors", eng.boolp},
                {"bCollideWorld", eng.boolp},
                {"bBlockActors", eng.boolp},
                {"bProjTarget", eng.boolp},
                {"CollisionRadius", eng.floatp},
                {"CollisionHeight", eng.floatp},
                {"Owner", eng.objp},
                {"bDeleteMe", eng.boolp},
                {"bStatic", eng.boolp},
                {"bScriptInitialized", eng.boolp},
                {"bRouteBeginPlayEvenIfStatic", eng.boolp},
                {"bNoDelete", eng.boolp},
                {"bDesiredRotationSet", eng.boolp},
                {"bLockDesiredRotation", eng.boolp},
                {"bUnlockWhenReached", eng.boolp},
                {"RemoteViewPitch", eng.bytep},
                {"SpecialMove", eng.bytep},
                {"Floor", eng.structp, 0, vec},
                {"Base", eng.objp},
                {"PhysicsVolume", eng.objp},
                {"CollisionComponent", eng.compp},
                {"MaxStepHeight", eng.floatp},
                {"WalkableFloorZ", eng.floatp},
                {"EyeHeight", eng.floatp},
            },
            {{"PreBeginPlay", {}}, {"PostBeginPlay", {}}, {"SetInitialState", {}},
             {"Tick", {{"DeltaTime", eng.floatp, PARM}}},
             {"Landed", {{"HitNormal", eng.structp, PARM, vec}, {"FloorActor", eng.objp, PARM}}},
             {"HitWall",
              {{"HitNormal", eng.structp, PARM, vec},
               {"Wall", eng.objp, PARM},
               {"WallComp", eng.compp, PARM}}},
             {"Bump",
              {{"Other", eng.objp, PARM},
               {"OtherComp", eng.compp, PARM},
               {"HitNormal", eng.structp, PARM, vec}}},
             {"Trace",
              {{"HitLocation", eng.structp, OUT, vec},
               {"HitNormal", eng.structp, OUT, vec},
               {"TraceEnd", eng.structp, PARM, vec},
               {"TraceStart", eng.structp, OPT, vec},
               {"bTraceActors", eng.boolp, OPT},
               {"Extent", eng.structp, OPT, vec},
               {"HitInfo", eng.structp, OPT | CPF_OutParm, vec},
               {"ExtraTraceFlags", eng.intp, OPT},
               {"ReturnValue", eng.objp, RET}}},
             {"FastTrace",
              {{"TraceEnd", eng.structp, PARM, vec},
               {"TraceStart", eng.structp, OPT, vec},
               {"BoxExtent", eng.structp, OPT, vec},
               {"bTraceBullet", eng.boolp, OPT},
               {"ReturnValue", eng.boolp, RET}}},
             {"TraceComponent",
              {{"HitLocation", eng.structp, OUT, vec},
               {"HitNormal", eng.structp, OUT, vec},
               {"InComponent", eng.compp, PARM},
               {"TraceEnd", eng.structp, PARM, vec},
               {"TraceStart", eng.structp, OPT, vec},
               {"Extent", eng.structp, OPT, vec},
               {"HitInfo", eng.structp, OPT | CPF_OutParm, vec},
               {"bComplexCollision", eng.boolp, OPT},
               {"ReturnValue", eng.boolp, RET}}}});
        pawn = eng.add_class("Pawn", actor, {},
                             {{"SetRemoteViewPitch",
                               {{"NewRemoteViewPitch", eng.intp, PARM}}},
                              {"IsDoingASpecialMove", {{"ReturnValue", eng.boolp, RET}}},
                              {"IsDoingSpecialMove",
                               {{"AMove", eng.bytep, PARM}, {"ReturnValue", eng.boolp, RET}}}});
        world_info = eng.add_class("WorldInfo", actor, {}, {});
        controller = eng.add_class("Controller", actor, {}, {});
        local_player = eng.add_class(
            "LocalPlayer", core_obj,
            {{"Actor", eng.objp}, {"CurrentNetSpeed", eng.intp},
             {"ConfiguredLanSpeed", eng.intp}, {"ControllerId", eng.intp}},
            {});
        player_input = eng.add_class(
            "PlayerInput", core_obj,
            {{"aBaseX", eng.floatp}, {"aBaseY", eng.floatp}, {"aBaseZ", eng.floatp},
             {"aForward", eng.floatp}, {"aStrafe", eng.floatp}, {"aUp", eng.floatp},
             {"aTurn", eng.floatp}, {"aLookUp", eng.floatp}, {"aMouseX", eng.floatp},
             {"aMouseY", eng.floatp}},
            {});
        {
            const int32_t pk_arr = eng.new_export(eng.arrp, player_input, "PressedKeys");
            const int32_t pk_inner = eng.add_prop(pk_arr, "PressedKeys", eng.namep);
            eng.write_prop(pk_arr, eng.arrp, 0, pk_inner);
            eng.append_field(player_input, pk_arr);
        }
        camera = eng.add_class("Camera", actor, {}, {});
        player_controller = eng.add_class(
            "PlayerController", controller,
            {{"Player", eng.objp}, {"PlayerInput", eng.objp}, {"PlayerCamera", eng.objp},
             {"InputClass", eng.classp}, {"CameraClass", eng.classp}, {"Pawn", eng.objp}},
            {{"InitInputSystem", {}},
             {"SpawnPlayerCamera", {}},
             {"StartContextAction", {}},
             {"PlayerTick", {{"DeltaTime", eng.floatp, PARM}}},
             {"IsLocalPlayerController", {{"ReturnValue", eng.boolp, RET}}}});

        // A tiny level package with the pawn and a WorldInfo actor.
        const int32_t eng_actor = level.imp("Engine", "Class", "Actor");
        const int32_t eng_pawn = level.imp("Engine", "Class", "Pawn");
        const int32_t eng_wi = level.imp("Engine", "Class", "WorldInfo");
        (void)eng_actor;
        level_cls = level.add_class("Level", level.imp("Core", "Class", "Object"), {}, {});
        level_pawn = level.add_actor_export(eng_pawn, "ThePawn");
        level_world_info = level.add_actor_export(eng_wi, "WorldInfo_0");
    }
};

std::vector<std::string> g_order;
Object* g_input = nullptr;
float g_player_dt = 0.f;
float g_axis_seen = -1.f;

void n_init_input(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    g_order.push_back("init_input");
    Class* cls = vm.linker().find_class("Engine.PlayerInput");
    Object* input = vm.new_object(cls, self, names().make("TestInput"));
    Property* p = self->cls->find_prop(names().make("PlayerInput"));
    if (p) std::memcpy(self->props + p->offset, &input, sizeof input);
    g_input = input;
}
void n_spawn_camera(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    g_order.push_back("camera");
    Class* cls = vm.linker().find_class("Engine.Camera");
    Object* cam = vm.new_object(cls, self, names().make("TestCamera"));
    Property* p = self->cls->find_prop(names().make("PlayerCamera"));
    if (p) std::memcpy(self->props + p->offset, &cam, sizeof cam);
}
void n_player_tick(Vm& vm, Frame& f, Object*, uint8_t*) {
    g_player_dt = vm.get_float(f);
    vm.finish(f);
    g_order.push_back("player_tick");
    if (g_input) {
        Property* p = g_input->cls->find_prop(names().make("aBaseY"));
        if (p) std::memcpy(&g_axis_seen, g_input->props + p->offset, 4);
    }
}
void n_actor_tick(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_float(f);
    vm.finish(f);
    g_order.push_back("actor_tick");
}

// Movement events the collision tests observe. The parameter readers consume
// the buffer in declaration order (HitNormal then the actors), as a script call
// would read its arguments.
int g_landed = 0;
int g_hit_wall = 0;
int g_bump = 0;
Vec3 g_landed_normal{};
Vec3 g_wall_normal{};
Object* g_landed_actor = nullptr;
Object* g_wall_actor = nullptr;

void n_landed(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_struct(f, &g_landed_normal, sizeof g_landed_normal);
    g_landed_actor = vm.get_object(f);
    vm.finish(f);
    ++g_landed;
}
void n_hit_wall(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_struct(f, &g_wall_normal, sizeof g_wall_normal);
    g_wall_actor = vm.get_object(f);
    vm.get_object(f);  // WallComp
    vm.finish(f);
    ++g_hit_wall;
}
void n_bump(Vm& vm, Frame& f, Object*, uint8_t*) {
    vm.get_object(f);  // Other
    vm.get_object(f);  // OtherComp
    Vec3 n{};
    vm.get_struct(f, &n, sizeof n);
    vm.finish(f);
    ++g_bump;
}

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
        vm.register_native("Engine.Actor.Tick", n_actor_tick);
        vm.register_native("Engine.Actor.Landed", n_landed);
        vm.register_native("Engine.Actor.HitWall", n_hit_wall);
        vm.register_native("Engine.Actor.Bump", n_bump);
        vm.register_native("Engine.PlayerController.InitInputSystem", n_init_input);
        vm.register_native("Engine.PlayerController.SpawnPlayerCamera", n_spawn_camera);
        vm.register_native("Engine.PlayerController.PlayerTick", n_player_tick);
        std::vector<std::string> levels{"Chapter1_L1_P"};
        std::string err;
        ok = world->adopt_levels(levels, &err) && lk.find_class("Engine.Pawn") != nullptr;
        if (!ok) std::printf("    adopt: %s\n", err.c_str());
    }
    Object* make(const char* path) {
        Class* c = lk.find_class(path);
        return c ? vm.new_object(c, nullptr, names().make(std::string("Test_") + path)) : nullptr;
    }
    Object* level_pawn_obj() {
        for (Object* a : world->actors())
            if (a->cls && a->cls->path() == "Engine.Pawn") return a;
        return nullptr;
    }
};

int32_t int_prop(Object* o, const char* name) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    int32_t v = -1;
    if (p) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
void put_int_prop(Object* o, const char* name, int32_t v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p) std::memcpy(o->props + p->offset, &v, 4);
}
void put_byte_prop(Object* o, const char* name, uint8_t v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p) o->props[p->offset] = v;
}
uint8_t byte_prop(Object* o, const char* name) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    return p ? o->props[p->offset] : 0;
}
void put_float_prop(Object* o, const char* name, float v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p) std::memcpy(o->props + p->offset, &v, 4);
}
float float_prop(Object* o, const char* name) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    float v = 0;
    if (p) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}
void put_vec_prop(Object* o, const char* name, Vec3 v) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (p) std::memcpy(o->props + p->offset, &v, sizeof v);
}
Vec3 vec_prop(Object* o, const char* name) {
    Property* p = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    Vec3 v{};
    if (p) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

int32_t int_parm(Function* fn, const char* name) {
    Property* p = fn->find_prop(names().make(name));
    return p ? p->offset : -1;
}

void reset_pawn(Object* pawn, const Vec3& loc, uint8_t physics) {
    put_vec_prop(pawn, "Location", loc);
    put_vec_prop(pawn, "Velocity", Vec3{0.f, 0.f, 0.f});
    put_vec_prop(pawn, "Acceleration", Vec3{0.f, 0.f, 0.f});
    put_float_prop(pawn, "GroundSpeed", 585.f);
    put_float_prop(pawn, "AccelRate", 2048.f);
    put_float_prop(pawn, "MaxStepHeight", 35.f);
    put_float_prop(pawn, "WalkableFloorZ", 0.7f);
    put_byte_prop(pawn, "Physics", physics);
}

}  // namespace
