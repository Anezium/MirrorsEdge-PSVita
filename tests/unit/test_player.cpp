// Synthetic tests for the local player, the player tick order and the pawn
// movement natives. The packages declare only what these paths read: Engine's
// Actor/Pawn/Controller/LocalPlayer/PlayerInput/Camera classes, the two events
// LocalPlayer calls on the controller, and a tiny level that holds the pawn.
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

}  // namespace

TEST(player_creates_local_player_and_input) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pc = f.make("Engine.PlayerController");
    CHECK(pc != nullptr);
    if (!pc) return;
    pc->outer = f.world->world_info() ? f.world->world_info()->outer : nullptr;
    LocalPlayer player(*f.world, f.vm);
    std::string why;
    CHECK(player.create(pc, &why));
    CHECK(why.empty());
    CHECK(player.object() != nullptr);
    CHECK(player.controller() == pc);
    CHECK(player.player_input() != nullptr);
    CHECK(player.player_camera() != nullptr);
    CHECK(g_order.size() == 2 && g_order[0] == "init_input" && g_order[1] == "camera");
    CHECK(int_prop(player.object(), "CurrentNetSpeed") > 0);
    CHECK(int_prop(player.object(), "ControllerId") == 0);
    Object* pc_player = nullptr;
    Property* pp = pc->cls->find_prop(names().make("Player"));
    if (pp) std::memcpy(&pc_player, pc->props + pp->offset, sizeof pc_player);
    CHECK(pc_player == player.object());

    // A second create is refused; the PlayerInput outlives the first call.
    g_order.clear();
    CHECK(!player.create(pc, &why));
}

TEST(player_axes_and_tick) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pc = f.make("Engine.PlayerController");
    LocalPlayer player(*f.world, f.vm);
    std::string why;
    CHECK(player.create(pc, &why));
    if (!player.player_input()) return;
    player.begin_frame();
    player.set_axis("aBaseY", 1.f);
    player.set_axis("aTurn", -0.5f);
    CHECK_NEAR(player.axis("aBaseY"), 1.f, 1e-6);
    CHECK_NEAR(player.axis("aTurn"), -0.5f, 1e-6);
    g_axis_seen = -1.f;
    g_player_dt = 0.f;
    player.tick(0.25f);
    CHECK_NEAR(g_player_dt, 0.25f, 1e-6);
    CHECK_NEAR(g_axis_seen, 1.f, 1e-6);
    CHECK_EQ(player.ticks(), 1);
    player.set_axis("not_an_axis", 1.f);
    CHECK_EQ(player.axis("not_an_axis"), 0.f);
    // begin_frame zeroes the accumulators the script PlayerInput adds into.
    player.begin_frame();
    CHECK_EQ(player.axis("aBaseY"), 0.f);
    CHECK_EQ(player.axis("aTurn"), 0.f);
}

TEST(world_tick_runs_actor_then_pawn_then_player) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    put_byte_prop(pawn, "Physics", PHYS_Walking);
    put_float_prop(pawn, "GroundSpeed", 400.f);
    put_float_prop(pawn, "AccelRate", 2048.f);
    put_vec_prop(pawn, "Acceleration", Vec3{2048.f, 0.f, 0.f});
    put_vec_prop(pawn, "Location", Vec3{0.f, 0.f, 10.f});
    put_vec_prop(pawn, "Velocity", Vec3{0.f, 0.f, 0.f});

    Object* pc = f.make("Engine.PlayerController");
    LocalPlayer player(*f.world, f.vm);
    std::string why;
    CHECK(player.create(pc, &why));
    f.world->set_local_player(&player);
    g_order.clear();
    f.world->tick(0.1f);
    // The adopted actors tick before the player; the pawn's physics runs in the
    // actor list before PlayerTick.
    bool actor_before_player = false;
    for (size_t i = 0; i < g_order.size(); ++i) {
        if (g_order[i] == "actor_tick") actor_before_player = true;
        if (g_order[i] == "player_tick") CHECK(actor_before_player);
    }
    CHECK(!g_order.empty() && g_order.back() == "player_tick");
    CHECK_NEAR(vec_prop(pawn, "Velocity").x, 204.8f, 0.5f);
    CHECK(vec_prop(pawn, "Location").z == 10.f);
}

TEST(movement_natives_walk_and_desired_rotation) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    put_byte_prop(pawn, "Physics", PHYS_Walking);
    put_float_prop(pawn, "GroundSpeed", 400.f);
    put_float_prop(pawn, "AccelRate", 2048.f);
    put_vec_prop(pawn, "Location", Vec3{0.f, 0.f, 100.f});
    put_vec_prop(pawn, "Velocity", Vec3{0.f, 0.f, 0.f});
    put_vec_prop(pawn, "Acceleration", Vec3{2048.f, 0.f, 0.f});
    float moved = 0.f;
    for (int i = 0; i < 10; ++i) moved += tick_pawn(*f.world, pawn, 0.1f);
    const Vec3 v = vec_prop(pawn, "Velocity");
    CHECK_NEAR(v.x, 400.f, 0.5f);
    CHECK_NEAR(v.z, 0.f, 1e-6);
    CHECK_NEAR(vec_prop(pawn, "Location").z, 100.f, 1e-6);
    CHECK(moved > 0.f);
    // Stopping decelerates with the physics volume's GroundFriction until the
    // velocity reaches zero.
    put_vec_prop(pawn, "Acceleration", Vec3{0.f, 0.f, 0.f});
    for (int i = 0; i < 30; ++i) tick_pawn(*f.world, pawn, 0.1f);
    CHECK_NEAR(vec_prop(pawn, "Velocity").x, 0.f, 0.01f);
    CHECK_NEAR(vec_prop(pawn, "Location").z, 100.f, 1e-6);

    // DesiredRotation: 20000 units/s = 2000 units in 0.1 s.
    put_byte_prop(pawn, "Physics", PHYS_Walking);
    Rot3 start{0, 1000, 0}, rate{0, 20000, 0};
    Property* r = pawn->cls->find_prop(names().make("Rotation"));
    Property* rr = pawn->cls->find_prop(names().make("RotationRate"));
    Property* dr = pawn->cls->find_prop(names().make("DesiredRotation"));
    Property* set = pawn->cls->find_prop(names().make("bDesiredRotationSet"));
    std::memcpy(pawn->props + r->offset, &start, 12);
    std::memcpy(pawn->props + rr->offset, &rate, 12);
    Rot3 want{0, 5000, 0};
    std::memcpy(pawn->props + dr->offset, &want, 12);
    bool_set(set, pawn->props + set->offset, true);
    tick_desired_rotation(*f.world, pawn, 0.1f);
    Rot3 now{};
    std::memcpy(&now, pawn->props + r->offset, 12);
    CHECK_EQ(now.yaw, 3000);
    CHECK(bool_get(set, pawn->props + set->offset));
    want.yaw = 3000;
    std::memcpy(pawn->props + dr->offset, &want, 12);
    tick_desired_rotation(*f.world, pawn, 0.1f);
    CHECK(!bool_get(set, pawn->props + set->offset));
}

TEST(pawn_natives_remote_view_and_special_move) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    Function* set = static_cast<Function*>(f.lk.find("Engine.Pawn.SetRemoteViewPitch"));
    Function* doing = static_cast<Function*>(f.lk.find("Engine.Pawn.IsDoingASpecialMove"));
    CHECK(set != nullptr && doing != nullptr);
    if (!set || !doing) return;
    std::vector<uint8_t> buf(size_t(std::max(set->props_size, 16)), 0);
    int32_t pitch = 32768;
    std::memcpy(buf.data() + int_parm(set, "NewRemoteViewPitch"), &pitch, 4);
    f.vm.call(pawn, set, buf.data());
    CHECK_EQ(byte_prop(pawn, "RemoteViewPitch"), 128u);

    put_byte_prop(pawn, "SpecialMove", 0);
    std::vector<uint8_t> b2(size_t(std::max(doing->props_size, 16)), 0);
    f.vm.call(pawn, doing, b2.data());
    CHECK(!bool_get(doing->return_prop, b2.data() + doing->return_prop->offset));
    put_byte_prop(pawn, "SpecialMove", 3);
    std::vector<uint8_t> b3(size_t(std::max(doing->props_size, 16)), 0);
    f.vm.call(pawn, doing, b3.data());
    CHECK(bool_get(doing->return_prop, b3.data() + doing->return_prop->offset));
}

// ---------------------------------------------------------------------------
// Pawn physics over synthetic collision geometry: step up, wall slide, fall
// and Landed, the walkable slope limit and the initial floor placement.
// ---------------------------------------------------------------------------
namespace {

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

TEST(movement_collision_step_up) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    GeometryCollisionWorld cw;
    cw.geometry.add_box(Vec3{0.f, 0.f, -10.f}, Vec3{2000.f, 1000.f, 10.f});  // floor top 0
    cw.geometry.add_box(Vec3{590.f, 0.f, 10.f}, Vec3{500.f, 1000.f, 10.f});  // step top 20
    cw.geometry.finalize();
    set_collision_world(&cw);
    reset_pawn(pawn, Vec3{0.f, 0.f, 78.f}, PHYS_Walking);
    put_vec_prop(pawn, "Acceleration", Vec3{400.f, 0.f, 0.f});
    for (int i = 0; i < 10; ++i) tick_pawn(*f.world, pawn, 0.1f);
    const Vec3 loc = vec_prop(pawn, "Location");
    CHECK(loc.x > 180.f);
    CHECK_NEAR(loc.z, 98.f, 1.5f);  // 78 + the 20-unit step
    CHECK(pawn_movement_info(pawn).on_floor);
    CHECK_NEAR(pawn_movement_info(pawn).floor_normal.z, 1.f, 1e-3);
    set_collision_world(nullptr);
}

TEST(movement_collision_wall_slide) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    GeometryCollisionWorld cw;
    cw.geometry.add_box(Vec3{0.f, 0.f, -10.f}, Vec3{2000.f, 2000.f, 10.f});  // floor top 0
    cw.geometry.add_box(Vec3{200.f, 0.f, 100.f}, Vec3{10.f, 2000.f, 100.f}); // wall x 190..210
    cw.geometry.finalize();
    set_collision_world(&cw);
    g_hit_wall = 0;
    g_wall_normal = Vec3{0.f, 0.f, 0.f};
    reset_pawn(pawn, Vec3{0.f, 0.f, 78.f}, PHYS_Walking);
    put_vec_prop(pawn, "Acceleration", Vec3{2048.f, 2048.f, 0.f});
    for (int i = 0; i < 20; ++i) tick_pawn(*f.world, pawn, 0.1f);
    const Vec3 loc = vec_prop(pawn, "Location");
    // Stopped at the wall (its -X face is at 190; the inscribed box's half
    // width is 34/sqrt(2) = 24.04) and still moving along +Y.
    CHECK_NEAR(loc.x, 166.f, 2.f);
    CHECK(loc.y > 300.f);
    CHECK(g_hit_wall > 0);
    CHECK(g_wall_normal.x < -0.9f);
    CHECK(pawn_movement_info(pawn).on_floor);
    set_collision_world(nullptr);
}

namespace {

template <typename CheckWorld>
void with_cooked_pawn_world(Fixture& f, CollisionGeometry& geometry, CheckWorld check) {
    geometry.finalize();
    char path[] = "/tmp/amr-pawn-wall-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    const std::vector<uint8_t> key{1, 2, 3, 4, 5, 6, 7, 8};
    for (unsigned format : {1u, 3u}) {
        std::string error;
        const bool saved = format == 1
            ? geometry.save_level_cooked(path, f.lk, key, {}, &error)
            : geometry.save_level_instanced(path, f.lk, key, {}, &error);
        CHECK(saved);
        if (!saved) continue;
        auto loaded = std::make_unique<CollisionGeometry>();
        const bool read = loaded->load_level_cooked(path, f.lk, key, {}, &error, format);
        CHECK(read);
        if (!read) continue;
        CHECK_EQ(loaded->is_instanced(), format == 3);
        LevelCollisionWorld cw;
        CHECK(cw.adopt("fixture", std::move(loaded)));
        set_collision_world(&cw);
        check(cw);
        set_collision_world(nullptr);
    }
    std::remove(path);
}

constexpr float kPawnHalfWidth = kDefaultCollisionRadius * 0.70710678f;

}  // namespace

TEST(movement_collision_floor_contact_keeps_later_wall_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;

    constexpr float floor_z = 116704.f;
    constexpr float wall_y = 2380.f;
    const Vec3 extent{kPawnHalfWidth, kPawnHalfWidth, kDefaultCollisionHalfHeight};
    for (float rise : {floor_z - std::nextafter(floor_z, 0.f), 0.5f, 20.f, 100.f}) {
        CollisionGeometry geometry;
        geometry.add_triangle({34336.f, 2336.f, floor_z}, {33952.f, 2688.f, floor_z - rise},
                              {33952.f, 2336.f, floor_z});
        geometry.add_box({34138.f, wall_y - 10.f, floor_z + 150.f}, {100.f, 10.f, 150.f});
        with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld& cw) {
            Vec3 start{34138.f, 2406.f, floor_z + kDefaultCollisionHalfHeight};
            if (rise >= 0.5f) {
                reset_pawn(pawn, start, PHYS_Walking);
                CHECK(place_pawn_on_floor(*f.world, pawn));
                start = vec_prop(pawn, "Location");
            } else {
                const Vec3 end{start.x, start.y - 20.f, start.z};
                const auto contact = cw.trace(start, end, extent, nullptr, -2.f, true);
                CHECK(contact.hit);
                CHECK_EQ(contact.time, 0.f);
                CHECK_EQ(contact.triangle, 0);
            }
            const float exact_z = start.z;
            for (float z : {exact_z, std::nextafter(exact_z, 0.f)}) {
                start.z = z;
                reset_pawn(pawn, start, PHYS_Walking);
                put_vec_prop(pawn, "Acceleration", Vec3{0.f, -2048.f, 0.f});
                tick_pawn(*f.world, pawn, 0.1f);
                CHECK_NEAR(vec_prop(pawn, "Location").y, wall_y + kPawnHalfWidth, 1e-3f);
                CHECK(pawn_movement_info(pawn).wall_hits > 0);
                CHECK(pawn_movement_info(pawn).on_floor);
                CHECK_EQ(byte_prop(pawn, "Physics"), unsigned(PHYS_Walking));
            }
        });
    }
}

TEST(movement_collision_fall_past_flush_ledge_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    CollisionGeometry geometry;
    geometry.add_box({-100.f, 0.f, -100.f}, {100.f, 200.f, 100.f});
    with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld&) {
        reset_pawn(pawn, {kPawnHalfWidth, 0.f, kDefaultCollisionHalfHeight}, PHYS_Falling);
        put_vec_prop(pawn, "Velocity", Vec3{0.f, 0.f, -200.f});
        float z = kDefaultCollisionHalfHeight;
        for (int tick = 0; tick < 3; ++tick) {
            tick_pawn(*f.world, pawn, 0.1f);
            CHECK_EQ(byte_prop(pawn, "Physics"), unsigned(PHYS_Falling));
            CHECK(!pawn_movement_info(pawn).on_floor);
            const float next_z = vec_prop(pawn, "Location").z;
            CHECK(next_z < z);
            z = next_z;
        }
    });
}

TEST(movement_collision_grazes_jamb_and_floor_seam_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    CollisionGeometry doorway;
    doorway.add_box({0.f, 0.f, -10.f}, {500.f, 500.f, 10.f});
    doorway.add_triangle({-200.f, 0.f, 0.f}, {0.f, 0.f, 200.f}, {0.f, 0.f, 0.f});
    doorway.add_triangle({-200.f, 0.f, 0.f}, {-200.f, 0.f, 200.f}, {0.f, 0.f, 200.f});

    CollisionGeometry seam;
    seam.add_triangle({-200.f, 0.f, 0.f}, {200.f, 0.f, 0.f}, {200.f, 200.f, 0.f});
    seam.add_triangle({-200.f, 0.f, 0.f}, {200.f, 200.f, 0.f}, {-200.f, 200.f, 0.f});
    seam.add_triangle({-200.f, -10.f, 0.f}, {200.f, -10.f, 0.f}, {0.f, 0.f, -1e-6f});
    // The ceiling prevents stepping over the seam from masking a false wall hit.
    seam.add_box({0.f, 0.f, 170.f}, {300.f, 300.f, 10.f});

    for (auto* geometry : {&doorway, &seam}) {
        const Vec3 start = geometry == &doorway
            ? Vec3{kPawnHalfWidth, kPawnHalfWidth + 10.f, kDefaultCollisionHalfHeight}
            : Vec3{0.f, kPawnHalfWidth + 5.f, kDefaultCollisionHalfHeight};
        with_cooked_pawn_world(f, *geometry, [&](LevelCollisionWorld&) {
            reset_pawn(pawn, start, PHYS_Walking);
            put_vec_prop(pawn, "Acceleration", Vec3{0.f, -2048.f, 0.f});
            tick_pawn(*f.world, pawn, 0.1f);
            CHECK_NEAR(vec_prop(pawn, "Location").y, start.y - 20.48f, 1e-3f);
            CHECK_EQ(pawn_movement_info(pawn).wall_hits, 0);
            CHECK(pawn_movement_info(pawn).on_floor);
        });
    }
}

TEST(movement_collision_grazes_penetrated_ceiling_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    constexpr float ceiling = 116900.f;
    CollisionGeometry geometry;
    geometry.add_triangle({34336.f, 2336.f, ceiling}, {33952.f, 2336.f, ceiling},
                          {33952.f, 2688.f, std::nextafter(ceiling, INFINITY)});
    with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld& cw) {
        const Vec3 start{34138.f, 2406.f,
                         std::nextafter(ceiling - kDefaultCollisionHalfHeight, INFINITY)};
        SweepHit hit;
        CHECK(!cw.sweep_cylinder(start, {start.x, start.y - 20.f, start.z},
                                kDefaultCollisionRadius, kDefaultCollisionHalfHeight, &hit));
    });
}

TEST(movement_collision_steps_up_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    CollisionGeometry geometry;
    geometry.add_box({0.f, 0.f, -10.f}, {500.f, 500.f, 10.f});
    geometry.add_box({150.f, 0.f, 10.f}, {100.f, 100.f, 10.f});
    with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld&) {
        reset_pawn(pawn, {20.f, 0.f, kDefaultCollisionHalfHeight}, PHYS_Walking);
        put_vec_prop(pawn, "Acceleration", Vec3{2048.f, 0.f, 0.f});
        for (int tick = 0; tick < 4; ++tick) tick_pawn(*f.world, pawn, 0.1f);
        const Vec3 after = vec_prop(pawn, "Location");
        CHECK(after.x > 50.f);
        CHECK_NEAR(after.z, kDefaultCollisionHalfHeight + 20.f, 1e-3f);
        CHECK(pawn_movement_info(pawn).on_floor);
    });
}

TEST(movement_collision_corner_blocks_entry_and_allows_escape_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    CollisionGeometry geometry;
    geometry.add_box({100.f, 100.f, -10.f}, {300.f, 300.f, 10.f});
    geometry.add_box({100.f, -10.f, 100.f}, {300.f, 10.f, 120.f});
    geometry.add_box({-10.f, 100.f, 100.f}, {10.f, 300.f, 120.f});
    with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld&) {
        reset_pawn(pawn, {60.f, 60.f, kDefaultCollisionHalfHeight}, PHYS_Walking);
        put_vec_prop(pawn, "Acceleration", Vec3{-2048.f, -2048.f, 0.f});
        for (int tick = 0; tick < 10; ++tick) tick_pawn(*f.world, pawn, 0.1f);
        const Vec3 corner = vec_prop(pawn, "Location");
        CHECK_NEAR(corner.x, kPawnHalfWidth, 1e-3f);
        CHECK_NEAR(corner.y, kPawnHalfWidth, 1e-3f);
        put_vec_prop(pawn, "Acceleration", Vec3{2048.f, 2048.f, 0.f});
        for (int tick = 0; tick < 4; ++tick) tick_pawn(*f.world, pawn, 0.1f);
        const Vec3 escaped = vec_prop(pawn, "Location");
        CHECK(escaped.x > 60.f && escaped.y > 60.f);
        CHECK(pawn_movement_info(pawn).on_floor);
    });
}

TEST(movement_collision_small_uphill_move_at_large_coordinates_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    CollisionGeometry ramp;
    constexpr float origin = -100000.f;
    ramp.add_triangle({origin - 200.f, origin + 200.f, origin},
                      {origin + 200.f, origin - 200.f, origin + 200.f},
                      {origin + 200.f, origin + 200.f, origin});
    ramp.add_triangle({origin - 200.f, origin + 200.f, origin},
                      {origin - 200.f, origin - 200.f, origin + 200.f},
                      {origin + 200.f, origin - 200.f, origin + 200.f});
    with_cooked_pawn_world(f, ramp, [&](LevelCollisionWorld&) {
        reset_pawn(pawn, {origin, origin, origin + 200.f}, PHYS_Walking);
        CHECK(place_pawn_on_floor(*f.world, pawn));
        const auto start = vec_prop(pawn, "Location");
        put_vec_prop(pawn, "Acceleration", Vec3{-88.f, -180.f, 0.f});
        for (int tick = 0; tick < 15; ++tick) tick_pawn(*f.world, pawn, 1.f / 30.f);
        const auto end = vec_prop(pawn, "Location");
        CHECK(end.y < start.y - 10.f);
        CHECK(end.z > start.z + 5.f);
        CHECK_EQ(pawn_movement_info(pawn).wall_hits, 0);
        CHECK(pawn_movement_info(pawn).on_floor);
    });
}

TEST(movement_collision_small_slide_along_angled_wall_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    const Vec3 origin{-143937.f, -70605.f, -134665.f};
    constexpr float tx = 0.11770f, ty = 0.99305f;
    const float x = origin.x - kPawnHalfWidth - 5.f;
    const float y = origin.y;
    const Vec3 bottom_left{x - tx * 500.f, y - ty * 500.f, origin.z - 200.f};
    const Vec3 bottom_right{x + tx * 500.f, y + ty * 500.f, origin.z - 200.f};
    const Vec3 top_right{bottom_right.x, bottom_right.y, origin.z + 200.f};
    const Vec3 top_left{bottom_left.x, bottom_left.y, origin.z + 200.f};
    CollisionGeometry geometry;
    geometry.add_box({origin.x, origin.y, origin.z - kDefaultCollisionHalfHeight - 10.f},
                     {500.f, 500.f, 10.f});
    geometry.add_triangle(bottom_left, bottom_right, top_right);
    geometry.add_triangle(bottom_left, top_right, top_left);
    with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld&) {
        reset_pawn(pawn, origin, PHYS_Walking);
        put_vec_prop(pawn, "Acceleration", Vec3{-1500.f, 1400.f, 0.f});
        for (int tick = 0; tick < 30; ++tick) tick_pawn(*f.world, pawn, 1.f / 30.f);
        const Vec3 end = vec_prop(pawn, "Location");
        CHECK(end.y > origin.y + 250.f);
        CHECK(end.x > origin.x);
        CHECK(pawn_movement_info(pawn).wall_hits > 0);
    });
}

TEST(movement_collision_shallow_entry_keeps_thin_and_solid_walls_in_alc1_and_alc3) {
    Fixture f;
    Object* pawn = f.ok ? f.level_pawn_obj() : nullptr;
    CHECK(pawn != nullptr);
    if (!pawn) return;
    for (bool solid : {false, true}) {
        CollisionGeometry geometry;
        geometry.add_box({0.f, 0.f, -10.f}, {5000.f, 5000.f, 10.f});
        if (solid) {
            geometry.add_box({-50.f, 0.f, 100.f}, {50.f, 4000.f, 100.f});
        } else {
            geometry.add_triangle({0.f, -4000.f, 0.f}, {0.f, 4000.f, 0.f}, {0.f, 4000.f, 300.f});
            geometry.add_triangle({0.f, -4000.f, 0.f}, {0.f, 4000.f, 300.f}, {0.f, -4000.f, 300.f});
        }
        with_cooked_pawn_world(f, geometry, [&](LevelCollisionWorld&) {
            const Vec3 start{kPawnHalfWidth + 0.01f, -1000.f, kDefaultCollisionHalfHeight};
            reset_pawn(pawn, start, PHYS_Walking);
            put_vec_prop(pawn, "Velocity", Vec3{-0.38f, 400.f, 0.f});
            put_vec_prop(pawn, "Acceleration", Vec3{-3.8f, 4000.f, 0.f});
            for (int tick = 0; tick < 30; ++tick) {
                tick_pawn(*f.world, pawn, 0.1f);
                CHECK_NEAR(vec_prop(pawn, "Location").x, kPawnHalfWidth, 1e-4f);
                CHECK(pawn_movement_info(pawn).wall_hits > 0);
            }
            CHECK(vec_prop(pawn, "Location").y > start.y + 500.f);
        });
    }
}

TEST(movement_collision_grazes_plane_through_origin_in_alc1_and_alc3) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    CollisionGeometry jamb;
    const float x = -kPawnHalfWidth;
    jamb.add_triangle({x - 200.f, 0.f, 0.f}, {x, 0.f, 200.f}, {x, 0.f, 0.f});
    jamb.add_triangle({x - 200.f, 0.f, 0.f}, {x - 200.f, 0.f, 200.f}, {x, 0.f, 200.f});
    with_cooked_pawn_world(f, jamb, [&](LevelCollisionWorld& cw) {
        for (float dx : {-1e-7f, -1e-6f, -0.01f}) {
            SweepHit hit;
            CHECK_EQ(cw.sweep_cylinder({dx, kPawnHalfWidth + 10.f, kDefaultCollisionHalfHeight},
                                       {dx, kPawnHalfWidth - 10.f, kDefaultCollisionHalfHeight},
                                       kDefaultCollisionRadius, kDefaultCollisionHalfHeight, &hit),
                     dx == -0.01f);
        }
    });
}

TEST(movement_collision_fall_and_land) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    GeometryCollisionWorld cw;
    cw.geometry.add_box(Vec3{0.f, 0.f, -10.f}, Vec3{1000.f, 1000.f, 10.f});  // floor top 0
    cw.geometry.finalize();
    set_collision_world(&cw);
    g_landed = 0;
    g_landed_normal = Vec3{0.f, 0.f, 0.f};
    reset_pawn(pawn, Vec3{0.f, 0.f, 500.f}, PHYS_Falling);
    int ticks = 0;
    while (byte_prop(pawn, "Physics") == PHYS_Falling && ticks < 100) {
        tick_pawn(*f.world, pawn, 0.1f);
        ++ticks;
    }
    const Vec3 loc = vec_prop(pawn, "Location");
    CHECK(ticks > 5 && ticks < 30);
    CHECK_NEAR(loc.z, 78.f, 0.5f);
    CHECK_EQ(byte_prop(pawn, "Physics"), unsigned(PHYS_Walking));
    CHECK_EQ(g_landed, 1);
    CHECK_NEAR(g_landed_normal.z, 1.f, 1e-3);
    CHECK_NEAR(vec_prop(pawn, "Velocity").z, 0.f, 1e-3);
    CHECK(pawn_movement_info(pawn).landings == 1);
    set_collision_world(nullptr);
}

TEST(movement_collision_walkable_slope) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    GeometryCollisionWorld cw;
    // z = 0.577x (30 degrees), normal (-0.5, 0, 0.866): above WalkableFloorZ.
    cw.geometry.add_triangle(Vec3{0.f, -500.f, 0.f}, Vec3{2000.f, 0.f, 1154.7f},
                             Vec3{0.f, 500.f, 0.f});
    cw.geometry.finalize();
    set_collision_world(&cw);
    reset_pawn(pawn, Vec3{500.f, 0.f, 500.f}, PHYS_Walking);
    // The initial placement accepts the walkable slope and puts the box on it.
    CHECK(place_pawn_on_floor(*f.world, pawn));
    const Vec3 loc = vec_prop(pawn, "Location");
    CHECK(loc.z < 500.f);
    CHECK(loc.z > 280.f);  // the ramp at x=500 is z=288.7
    CHECK(pawn_movement_info(pawn).on_floor);
    CHECK(pawn_movement_info(pawn).floor_normal.z > 0.8f);
    CHECK_EQ(byte_prop(pawn, "Physics"), unsigned(PHYS_Walking));
    // A small horizontal move up the slope keeps the pawn grounded and raises
    // its centre with the surface (the floor pass follows the ramp).
    put_vec_prop(pawn, "Velocity", Vec3{100.f, 0.f, 0.f});
    put_vec_prop(pawn, "Acceleration", Vec3{100.f, 0.f, 0.f});
    for (int i = 0; i < 5; ++i) tick_pawn(*f.world, pawn, 0.1f);
    const Vec3 after = vec_prop(pawn, "Location");
    CHECK(after.x > loc.x + 20.f);
    CHECK(after.z > loc.z);
    CHECK(pawn_movement_info(pawn).on_floor);
    set_collision_world(nullptr);
}

TEST(movement_collision_steep_slope_falls) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    GeometryCollisionWorld cw;
    // z = 2x, normal (-2, 0, 1)/sqrt(5): Z 0.447, below WalkableFloorZ.
    cw.geometry.add_triangle(Vec3{0.f, -500.f, 0.f}, Vec3{500.f, 0.f, 1000.f},
                             Vec3{0.f, 500.f, 0.f});
    cw.geometry.finalize();
    set_collision_world(&cw);
    reset_pawn(pawn, Vec3{-50.f, 0.f, 78.f}, PHYS_Walking);
    put_vec_prop(pawn, "Velocity", Vec3{300.f, 0.f, 0.f});
    put_vec_prop(pawn, "Acceleration", Vec3{300.f, 0.f, 0.f});
    for (int i = 0; i < 6; ++i) tick_pawn(*f.world, pawn, 0.1f);
    const Vec3 loc = vec_prop(pawn, "Location");
    CHECK_EQ(byte_prop(pawn, "Physics"), unsigned(PHYS_Falling));
    CHECK(loc.z < 80.f);  // it did not walk up the 63-degree slope
    CHECK(!pawn_movement_info(pawn).on_floor);
    set_collision_world(nullptr);
}

TEST(movement_collision_place_on_floor) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    GeometryCollisionWorld cw;
    cw.geometry.add_box(Vec3{0.f, 0.f, -10.f}, Vec3{1000.f, 1000.f, 10.f});  // floor top 0
    cw.geometry.finalize();
    set_collision_world(&cw);
    reset_pawn(pawn, Vec3{0.f, 0.f, 96.f}, PHYS_Walking);
    CHECK(place_pawn_on_floor(*f.world, pawn));
    CHECK_NEAR(vec_prop(pawn, "Location").z, 78.f, 0.5f);
    CHECK_NEAR(vec_prop(pawn, "Floor").z, 0.f, 0.5f);
    CHECK(pawn_movement_info(pawn).on_floor);
    set_collision_world(nullptr);
}

TEST(movement_collision_trace_natives) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pawn = f.level_pawn_obj();
    CHECK(pawn != nullptr);
    if (!pawn) return;
    Object actor;
    Object component;
    Class component_class;
    Property collision_enable;
    collision_enable.name = names().make("CollideActors");
    collision_enable.pk = PropKind::Bool;
    collision_enable.bool_mask = 4;
    collision_enable.elem_size = 4;
    component_class.own_props = {&collision_enable};
    uint32_t component_flags = 4;
    component.cls = &component_class;
    component.props = reinterpret_cast<uint8_t*>(&component_flags);
    GeometryCollisionWorld cw;
    cw.geometry.add_box(Vec3{0.f, 0.f, -10.f}, Vec3{100.f, 100.f, 10.f}, &actor, &component);
    cw.geometry.finalize();
    set_collision_world(&cw);

    auto find = [](Function* fn, const char* n) { return fn->find_prop(names().make(n)); };
    auto put_vec = [&](Function* fn, uint8_t* p, const char* n, const Vec3& v) {
        if (Property* pr = find(fn, n))
            if (pr->pk == PropKind::Struct) std::memcpy(p + pr->offset, &v, 12);
    };
    auto put_obj = [&](Function* fn, uint8_t* p, const char* n, Object* o) {
        if (Property* pr = find(fn, n))
            if (pr->pk == PropKind::Object || pr->pk == PropKind::Component)
                std::memcpy(p + pr->offset, &o, sizeof o);
    };
    auto put_bool = [&](Function* fn, uint8_t* p, const char* n, bool v) {
        if (Property* pr = find(fn, n))
            if (pr->pk == PropKind::Bool) bool_set(pr, p + pr->offset, v);
    };
    auto put_int = [&](Function* fn, uint8_t* p, const char* n, int32_t v) {
        if (Property* pr = find(fn, n))
            if (pr->pk == PropKind::Int) std::memcpy(p + pr->offset, &v, 4);
    };

    // Engine.Actor.Trace down onto the box top: hit at z=0, normal +Z, the
    // box's actor as the return.
    Vec3 hit_loc{}, hit_norm{};
    Object* hit_actor = nullptr;
    CHECK(f.world->event_parms(
        pawn, "Trace",
        [&](Function* fn, uint8_t* p) {
            put_vec(fn, p, "TraceEnd", Vec3{0.f, 0.f, -100.f});
            put_vec(fn, p, "TraceStart", Vec3{0.f, 0.f, 100.f});
            put_bool(fn, p, "bTraceActors", true);
            put_vec(fn, p, "Extent", Vec3{0.f, 0.f, 0.f});
            put_int(fn, p, "ExtraTraceFlags", 0);
        },
        [&](Function* fn, const uint8_t* p) {
            if (Property* pr = find(fn, "HitLocation")) std::memcpy(&hit_loc, p + pr->offset, 12);
            if (Property* pr = find(fn, "HitNormal")) std::memcpy(&hit_norm, p + pr->offset, 12);
            if (Property* pr = find(fn, "ReturnValue"))
                std::memcpy(&hit_actor, p + pr->offset, sizeof hit_actor);
        }));
    CHECK_NEAR(hit_loc.z, 0.f, 0.01f);
    CHECK_NEAR(hit_norm.z, 1.f, 0.01f);
    CHECK(hit_actor == &actor);

    // FastTrace: blocked downward, clear upward.
    bool clear = true;
    auto fast = [&](const Vec3& start, const Vec3& end) {
        CHECK(f.world->event_parms(
            pawn, "FastTrace",
            [&](Function* fn, uint8_t* p) {
                put_vec(fn, p, "TraceEnd", end);
                put_vec(fn, p, "TraceStart", start);
                put_vec(fn, p, "BoxExtent", Vec3{0.f, 0.f, 0.f});
                put_bool(fn, p, "bTraceBullet", false);
            },
            [&](Function* fn, const uint8_t* p) {
                if (Property* pr = find(fn, "ReturnValue")) clear = bool_get(pr, p + pr->offset);
            }));
        return clear;
    };
    CHECK(!fast(Vec3{0.f, 0.f, 100.f}, Vec3{0.f, 0.f, -100.f}));
    CHECK(fast(Vec3{0.f, 0.f, 100.f}, Vec3{0.f, 0.f, 200.f}));

    // Disable world participation live: FastTrace now misses, while the
    // explicit TraceComponent primitive query still hits the supplied mesh.
    component_flags = 0;
    CHECK(fast(Vec3{0.f, 0.f, 100.f}, Vec3{0.f, 0.f, -100.f}));
    // TraceComponent: only the named component's triangles block.
    bool component_hit = false;
    Object* other = &actor;  // a component that owns no triangle here
    CHECK(f.world->event_parms(
        pawn, "TraceComponent",
        [&](Function* fn, uint8_t* p) {
            put_obj(fn, p, "InComponent", &component);
            put_vec(fn, p, "TraceEnd", Vec3{0.f, 0.f, -100.f});
            put_vec(fn, p, "TraceStart", Vec3{0.f, 0.f, 100.f});
            put_vec(fn, p, "Extent", Vec3{0.f, 0.f, 0.f});
            put_bool(fn, p, "bComplexCollision", false);
        },
        [&](Function* fn, const uint8_t* p) {
            if (Property* pr = find(fn, "ReturnValue"))
                component_hit = bool_get(pr, p + pr->offset);
        }));
    CHECK(component_hit);
    component_hit = true;
    CHECK(f.world->event_parms(
        pawn, "TraceComponent",
        [&](Function* fn, uint8_t* p) {
            put_obj(fn, p, "InComponent", other == &actor ? &component : &actor);
            // A different component: swap to an object with no triangles.
            put_obj(fn, p, "InComponent", &actor);
            put_vec(fn, p, "TraceEnd", Vec3{0.f, 0.f, -100.f});
            put_vec(fn, p, "TraceStart", Vec3{0.f, 0.f, 100.f});
            put_vec(fn, p, "Extent", Vec3{0.f, 0.f, 0.f});
            put_bool(fn, p, "bComplexCollision", false);
        },
        [&](Function* fn, const uint8_t* p) {
            if (Property* pr = find(fn, "ReturnValue"))
                component_hit = bool_get(pr, p + pr->offset);
        }) == false || component_hit == false);
    CHECK(!component_hit);
    component_hit = true;
    CHECK(f.world->event_parms(
        pawn, "TraceComponent",
        [&](Function* fn, uint8_t* p) {
            put_obj(fn, p, "InComponent", nullptr);
            put_vec(fn, p, "TraceEnd", Vec3{0.f, 0.f, -100.f});
            put_vec(fn, p, "TraceStart", Vec3{0.f, 0.f, 100.f});
        },
        [&](Function* fn, const uint8_t* p) {
            if (Property* pr = find(fn, "ReturnValue"))
                component_hit = bool_get(pr, p + pr->offset);
        }));
    CHECK(!component_hit);
    component_flags = 4;
    CHECK(!fast(Vec3{0.f, 0.f, 100.f}, Vec3{0.f, 0.f, -100.f}));
    set_collision_world(nullptr);
}

// The context adapter must consume one press, not one event per held frame.
TEST(player_context_button_edges_and_failed_script) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    LocalPlayer player(*f.world, f.vm);
    CHECK(!player.set_context_button(true).accepted);
    std::string why;
    CHECK(player.create(f.make("Engine.PlayerController"), &why));
    static int calls;
    calls = 0;
    f.vm.register_native("Engine.PlayerController.StartContextAction",
        [](Vm& vm, Frame& frame, Object*, uint8_t*) { vm.finish(frame); ++calls; });
    auto first = player.set_context_button(true);
    CHECK(first.accepted && first.changed && first.pressed && first.dispatched && first.script_ok);
    CHECK(!first.context_started); // returning successfully is not an interaction
    player.begin_frame();
    for (int i = 0; i < 20; ++i) {
        auto held = player.set_context_button(true);
        CHECK(held.accepted && !held.changed && !held.dispatched);
    }
    CHECK_EQ(calls, 1);
    auto released = player.set_context_button(false);
    CHECK(released.accepted && released.changed && !released.pressed && !released.dispatched);
    CHECK(!player.set_context_button(false).changed);
    CHECK(player.set_context_button(true).script_ok);
    CHECK_EQ(calls, 2);
    player.set_context_button(false);
    f.vm.register_native("Engine.PlayerController.StartContextAction",
        [](Vm& vm, Frame& frame, Object*, uint8_t*) {
            vm.finish(frame); ++calls; throw VmError{"context test failure"};
        });
    auto failed = player.set_context_button(true);
    CHECK(failed.accepted && failed.dispatched && !failed.script_ok);
    CHECK(!player.set_context_button(true).dispatched);
    CHECK_EQ(calls, 3);
    player.set_context_button(false);
    CHECK(player.set_context_button(true).dispatched);
    CHECK_EQ(calls, 4);
}

TEST(player_device_sample_replays_axes_and_button_edges) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Object* pc = f.make("Engine.PlayerController");
    LocalPlayer player(*f.world, f.vm);
    std::string why;
    CHECK(player.create(pc, &why));
    static int calls;
    calls = 0;
    f.vm.register_native("Engine.PlayerController.StartContextAction",
        [](Vm& vm, Frame& frame, Object*, uint8_t*) { vm.finish(frame); ++calls; });
    LocalInputSample input;
    input.axes = {.5f, -.25f, .75f, -.5f, .25f, 7.f, -3.f};
    input.context_down = true;
    player.begin_frame();
    CHECK(player.apply_input(input).dispatched);
    CHECK(player.sample_input().axes == input.axes);
    CHECK(player.sample_input().context_down);
    player.begin_frame();
    CHECK(!player.apply_input(input).changed);
    CHECK_EQ(calls, 1);
    input.context_down = false;
    player.begin_frame();
    auto released = player.apply_input(input);
    CHECK(released.changed && !released.dispatched);
    CHECK(!player.sample_input().context_down);
    CHECK_EQ(calls, 1);
}

TEST(native_walking_braking_stops_exactly_and_substeps) {
    // Original sub_82676888: 30-ms steps, double friction and weighted
    // average. Independent scalar evaluation for 400 uu/s at 1/30 s.
    const float dt = 1.f / 30.f;
    const float last = 400.f * (1.f - 16.f * .03f);
    const float tail = last * (1.f - 16.f * (dt - .03f));
    const float expected = (last * .03f + tail * (dt - .03f)) / dt;
    Vec3 v = brake_walking_velocity({400.f, 0.f, 0.f}, dt, 8.f);
    CHECK_NEAR(v.x, expected, .0001f);
    for (int i = 0; i < 12; ++i) v = brake_walking_velocity(v, dt, 8.f);
    CHECK_EQ(v.x, 0.f); CHECK_EQ(v.y, 0.f); CHECK_EQ(v.z, 0.f);
    for (float residual : {0.f, .00009f, .1f, 9.99f}) {
        v = brake_walking_velocity({-residual, residual, 0.f}, dt, 8.f);
        CHECK_EQ(v.x, 0.f); CHECK_EQ(v.y, 0.f);
    }
}

namespace {
std::vector<std::string> route_calls;
Object* route_destroy = nullptr;
Object* route_spawn_on = nullptr;
void route_probe(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    const std::string event = names().str(f.node->name);
    route_calls.push_back(names().str(self->name) + ":" + event);
    if (event == "SetInitialState") vm.world->set_bool(self,"bScriptInitialized",true);
    if (event == "PreBeginPlay" && route_destroy) {
        Object* doomed = route_destroy; route_destroy = nullptr;
        vm.world->destroy(doomed);
    }
    if (event == "PreBeginPlay" && self == route_spawn_on) {
        route_spawn_on = nullptr;
        vm.world->spawn(self->cls, nullptr, {}, {}, {}, nullptr, nullptr);
    }
}
void bind_route(Fixture& f) {
    route_calls.clear(); route_destroy = route_spawn_on = nullptr;
    for (const char* n : {"PreBeginPlay", "PostBeginPlay", "SetInitialState"})
        CHECK(f.vm.register_native(std::string("Engine.Actor.")+n, route_probe));
}
}
TEST(begin_route_finishes_pre_pass_before_begin_and_skips_destroyed_slots) {
    Fixture f; CHECK(f.ok); if (!f.ok) return;
    bind_route(f);
    Object* a = f.level_pawn_obj(); Object* doomed = f.world->world_info();
    CHECK(a && doomed); if (!a || !doomed) return;
    // Kill a future slot during Pre, then grow the same live array. No skipped
    // neighbour, stale snapshot or duplicate spawned callback is permitted.
    route_destroy = doomed; route_spawn_on = a;
    f.world->route_level(a->outer);
    CHECK_EQ(route_calls.size(), size_t(6));
    if (route_calls.size() != 6) return;
    CHECK(route_calls[0] == "ThePawn:PreBeginPlay");
    CHECK(route_calls[1].find(":PreBeginPlay") != std::string::npos);
    CHECK(route_calls[2] == "ThePawn:PostBeginPlay");
    CHECK(route_calls[3] == "ThePawn:SetInitialState");
    CHECK(route_calls[4].find(":PostBeginPlay") != std::string::npos);
    CHECK(route_calls[5].find(":SetInitialState") != std::string::npos);
    f.world->route_level(a->outer);
    CHECK_EQ(route_calls.size(), size_t(6)); // native Begin cannot repeat
}
TEST(begin_route_static_initialized_and_state_probe_gates) {
    Fixture f; CHECK(f.ok); if (!f.ok) return; bind_route(f);
    Object* a = f.level_pawn_obj(); Object* wi = f.world->world_info();
    f.world->set_bool(a, "bStatic", true);
    f.world->set_bool(wi, "bScriptInitialized", true);
    f.world->route_level(a->outer);
    CHECK(route_calls.empty()); CHECK(f.world->get_bool(a, "bScriptInitialized"));
    Fixture g; CHECK(g.ok); if (!g.ok) return; bind_route(g);
    a = g.level_pawn_obj(); wi = g.world->world_info();
    g.world->set_bool(a,"bStatic",true); g.world->set_bool(a,"bRouteBeginPlayEvenIfStatic",true);
    g.world->set_bool(wi,"bScriptInitialized",true);
    g.vm.state_of(a); // class probe mask is zero: suppress both wrappers
    g.world->route_level(a->outer);
    CHECK_EQ(route_calls.size(),size_t(1));
    if (!route_calls.empty()) CHECK(route_calls[0] == "ThePawn:SetInitialState");
}

TEST(begin_route_honours_the_current_script_state_ignore_mask) {
    Fixture f; CHECK(f.ok); if (!f.ok) return; bind_route(f);
    Object* a = f.level_pawn_obj();
    f.world->set_bool(f.world->world_info(),"bScriptInitialized",true);
    a->cls->probe_mask = (uint64_t(1)<<55) | (uint64_t(1)<<57);
    State st; st.kind=ObjKind::State; st.ignore_mask=~(uint64_t(1)<<55);
    f.vm.state_of(a).state=&st;
    f.world->route_level(a->outer);
    CHECK_EQ(route_calls.size(),size_t(2));
    if (route_calls.size()==2) {
        CHECK(route_calls[0]=="ThePawn:PostBeginPlay");
        CHECK(route_calls[1]=="ThePawn:SetInitialState");
    }
}

TEST(begin_route_initial_game_helpers_finish_spawn_before_level_routing) {
    Fixture f; CHECK(f.ok); if (!f.ok) return; bind_route(f);
    for (Object* a : f.world->actors()) f.world->set_bool(a,"bScriptInitialized",true);
    f.world->prepare_begin_play();
    Object* helper=f.world->spawn(f.lk.find_class("Engine.Pawn"),nullptr,{}, {}, {},nullptr,nullptr);
    CHECK(helper != nullptr); if (!helper) return;
    CHECK_EQ(route_calls.size(),size_t(3));
    if (route_calls.size()==3) {
        CHECK(route_calls[0].find(":PreBeginPlay")!=std::string::npos);
        CHECK(route_calls[1].find(":PostBeginPlay")!=std::string::npos);
        CHECK(route_calls[2].find(":SetInitialState")!=std::string::npos);
    }
    f.world->route_level(helper->outer);
    CHECK_EQ(route_calls.size(),size_t(3));
}

TEST(begin_route_enable_disable_updates_the_lifecycle_probe_gate) {
    Fixture f; CHECK(f.ok); if (!f.ok) return; bind_route(f);
    Object* a=f.level_pawn_obj();
    f.world->set_bool(f.world->world_info(),"bScriptInitialized",true);
    a->cls->probe_mask=(uint64_t(1)<<55) | (uint64_t(1)<<57);
    f.vm.state_of(a);
    CHECK(f.vm.set_lifecycle_probe(a,names().make("PreBeginPlay"),false));
    CHECK(f.vm.set_lifecycle_probe(a,names().make("PostBeginPlay"),false));
    CHECK(f.vm.set_lifecycle_probe(a,names().make("PostBeginPlay"),true));
    f.world->route_level(a->outer);
    CHECK_EQ(route_calls.size(),size_t(2));
    if(route_calls.size()==2) {
        CHECK(route_calls[0]=="ThePawn:PostBeginPlay");
        CHECK(route_calls[1]=="ThePawn:SetInitialState");
    }
}

TEST(begin_route_retains_cooked_ordinals_after_release_and_recaptures_reload) {
    Synth s;
    s.eng.add_class("Level", s.eng.imp("Core", "Class", "Object"), {}, {});
    Pkg room;
    const int level = room.new_export(room.imp("Engine", "Class", "Level"), 0, "PersistentLevel");
    const int first = room.new_export(room.imp("Engine", "Class", "Actor"), level, "First");
    const int second = room.new_export(room.imp("Engine", "Class", "Actor"), level, "Second");
    for (int actor : {first, second}) {
        room.b.body(actor).i32(0); room.b.put_name(room.b.body(actor), "None");
    }
    auto& tail = room.b.body(level);
    tail.i32(0); room.b.put_name(tail, "None");
    tail.i32(level).i32(3).i32(second).i32(0).i32(first);
    Linker lk;
    lk.add_package(Package::load("Engine", s.eng.b.build(), nullptr));
    CHECK(lk.link());
    Vm vm(lk); World world(lk, vm);
    world.original_begin_route = true;
    for (int pass = 0; pass < 2; ++pass) {
        std::vector<Object*> exports; std::string error;
        CHECK(lk.link_package(Package::load("Room", room.b.build(), &error), &exports, &error));
        InstanceStats stats; CHECK(instantiate_all(lk, &stats));
        Object* owner = lk.resolve(exports[0]->package, level);
        Object* a = lk.resolve(owner->package, first);
        Object* b = lk.resolve(owner->package, second);
        world.capture_level_actor_arrays(exports);
        owner->package->release_bytes(); owner->package->release_bodies();
        CHECK_EQ(world.adopt_streamed_level(owner, {a, b}), size_t(2));
        CHECK_EQ(world.actors().size(), size_t(2));
        CHECK(world.actors()[0] == (pass == 0 ? b : a));
        CHECK(world.actors()[1] == (pass == 0 ? a : b));
        std::unordered_set<Object*> removed(exports.begin(), exports.end());
        world.remove_level(removed);
        CHECK(lk.unload_package("Room", removed));
        // Change the new package's order: retaining a cache keyed by a reused
        // level pointer would replay the stale order on the second pass.
        patch_i32(tail, 20, first); patch_i32(tail, 28, second);
    }
}
