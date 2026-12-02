// W1 first-fight path: the Kismet ops and natives the combat-tutorial spawn
// reaches (checkpoint save request, actor factory, FinishSequence outputs,
// Kynapse brain accessors, controller and component natives). Hand-built
// objects over the game's own classes; the persistent London level only
// provides a WorldInfo. Without the user's unpacked packages every case
// prints SKIP and passes.
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <unistd.h>

#include "core/instance.h"
#include "core/kismet.h"
#include "core/natives_engine.h"
#include "core/natives_kynapse.h"
#include "core/sphinx/fight.h"
#include "core/npc_notifies.h"
#include "core/native_retention.h"
#include "core/streaming.h"
#include "core/npc_projectile.h"
#include "core/package.h"
#include "core/props.h"
#include "core/vm.h"
#include "core/world.h"
#include "core/animtree.h"
#include "core/config.h"
#include "core/combat_radius.h"
#include "core/movement.h"
#include "core/level_collision.h"
#include "core/player.h"
#include "core/script.h"
#include "core/skelmesh.h"
#include "core/weapon_contact.h"
#include "test.h"

using namespace amr;

namespace {

const char* kDataDir = "/Users/anezium/vita-j0/madness-spike/amr-data/packages";

bool data_available() {
    std::FILE* f = std::fopen((std::string(kDataDir) + "/AliceGame.upk").c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool skip_if_no_data() {
    if (data_available()) return false;
    std::printf("    SKIP: %s is not present\n", kDataDir);
    return true;
}

Property* prop(Object* o, const char* n) {
    return o && o->cls ? o->cls->find_prop(names().make(n)) : nullptr;
}

template <typename T>
void put(Object* o, const char* n, const T& v) {
    if (Property* p = prop(o, n)) std::memcpy(o->props + p->offset, &v, sizeof v);
}

template <typename T>
T get(Object* o, const char* n) {
    T v{};
    if (Property* p = prop(o, n)) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}

void put_bool(Object* o, const char* n, bool v) {
    if (Property* p = prop(o, n); p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, v);
}

bool get_bool(Object* o, const char* n) {
    Property* p = prop(o, n);
    return p && p->pk == PropKind::Bool && bool_get(p, o->props + p->offset);
}

void add_object(Object* o, const char* n, Object* v) {
    Property* p = prop(o, n);
    if (!p || p->pk != PropKind::Array) return;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* a = reinterpret_cast<ScriptArray*>(o->props + p->offset);
    const int32_t at = a->num;
    array_resize(*a, at + 1, es);
    std::memcpy(static_cast<uint8_t*>(a->data) + size_t(at) * size_t(es), &v, sizeof v);
}

// One element of an op's InputLinks/OutputLinks/VariableLinks array, grown on
// demand, and a named member of it.
uint8_t* link(Object* op, const char* array, int index, Struct** s_out) {
    Property* p = prop(op, array);
    if (!p || p->pk != PropKind::Array) return nullptr;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    if (index >= arr->num) array_resize(*arr, index + 1, es);
    *s_out = prop_struct_type(inner);
    return static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(es);
}

Property* member(Struct* s, const char* n) { return s ? s->find_prop(names().make(n)) : nullptr; }

void input(Object* op, int index, const char* desc, Object* entry = nullptr) {
    Struct* s = nullptr;
    uint8_t* e = link(op, "InputLinks", index, &s);
    if (!e) return;
    if (Property* d = member(s, "LinkDesc")) str_set(*reinterpret_cast<ScriptArray*>(e + d->offset), desc);
    if (Property* l = member(s, "LinkedOp")) std::memcpy(e + l->offset, &entry, sizeof entry);
}

bool input_impulse(Object* op, int index) {
    Struct* s = nullptr;
    uint8_t* e = link(op, "InputLinks", index, &s);
    Property* p = member(s, "bHasImpulse");
    return e && p && bool_get(p, e + p->offset);
}

void output(Object* op, int index, const char* desc, Object* target = nullptr, int target_input = 0,
            Object* linked_op = nullptr) {
    Struct* s = nullptr;
    uint8_t* e = link(op, "OutputLinks", index, &s);
    if (!e) return;
    if (Property* d = member(s, "LinkDesc")) str_set(*reinterpret_cast<ScriptArray*>(e + d->offset), desc);
    if (Property* l = member(s, "LinkedOp")) std::memcpy(e + l->offset, &linked_op, sizeof linked_op);
    Property* lp = member(s, "Links");
    if (!lp || !target) return;
    Property* li = prop_inner(lp);
    Struct* ls = prop_struct_type(li);
    auto* links = reinterpret_cast<ScriptArray*>(e + lp->offset);
    array_resize(*links, 1, prop_element_stride(li));
    if (Property* op_p = member(ls, "LinkedOp")) std::memcpy(static_cast<uint8_t*>(links->data) + op_p->offset, &target, sizeof target);
    if (Property* idx_p = member(ls, "InputLinkIdx"))
        std::memcpy(static_cast<uint8_t*>(links->data) + idx_p->offset, &target_input, 4);
}

bool output_impulse(Object* op, int index) {
    Struct* s = nullptr;
    uint8_t* e = link(op, "OutputLinks", index, &s);
    Property* p = member(s, "bHasImpulse");
    return e && p && bool_get(p, e + p->offset);
}

void variable(Object* op, int index, const char* desc, Object* var, bool writeable,
              const char* property_name = "") {
    Struct* s = nullptr;
    uint8_t* e = link(op, "VariableLinks", index, &s);
    if (!e) return;
    if (Property* d = member(s, "LinkDesc")) str_set(*reinterpret_cast<ScriptArray*>(e + d->offset), desc);
    if (Property* w = member(s, "bWriteable")) bool_set(w, e + w->offset, writeable);
    if (Property* pn = member(s, "PropertyName"); pn && *property_name) {
        Name n = names().make(property_name);
        std::memcpy(e + pn->offset, &n, sizeof n);
    }
    Property* lp = member(s, "LinkedVariables");
    if (!lp) return;
    auto* vars = reinterpret_cast<ScriptArray*>(e + lp->offset);
    array_resize(*vars, 1, prop_element_stride(prop_inner(lp)));
    std::memcpy(vars->data, &var, sizeof var);
}

struct Fixture {
    Linker lk;
    InstanceStats inst;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
    bool ok = false;

    bool load(std::unique_ptr<Package> level = {}) {
        if (!data_available()) return false;
        for (const char* n : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                              "AliceGame", "Chapter1_L1_P"}) {
            std::string err;
            auto p = Package::load_file(std::string(kDataDir) + "/" + n + ".upk", &err);
            if (!p) return false;
            lk.add_package(std::move(p));
        }
        if (level) lk.add_package(std::move(level));
        lk.link();
        instantiate_all(lk, &inst);
        vm = std::make_unique<Vm>(lk);
        vm->register_core_natives();
        world = std::make_unique<World>(lk, *vm);
        world->register_natives();
        register_engine_actor_natives(*vm, *world);
        register_kynapse_natives(*vm, *world);
        std::string err;
        ok = world->adopt_levels({"Chapter1_L1_P"}, &err) && world->world_info();
        return ok;
    }

    Object* make(const char* cls, Object* outer, const char* name) {
        Class* c = lk.find_class(cls);
        return c ? vm->new_object(c, outer, names().make(name)) : nullptr;
    }

    bool logged(const std::string& text) const {
        for (const std::string& line : vm->log())
            if (line.find(text) != std::string::npos) return true;
        return false;
    }
};

Fixture& fixture() {
    static Fixture f;
    static bool once = false;
    if (!once) {
        once = true;
        f.load();
    }
    return f;
}

Fixture* ready() {
    if (skip_if_no_data()) return nullptr;
    Fixture& f = fixture();
    CHECK(f.ok);
    return f.ok ? &f : nullptr;
}

// Calls the native registered for `fn_name` on `self` with a parameter-buffer
// frame (the parameters in declaration order, as an event call passes them).
struct Args {
    std::vector<std::function<void(Property*, uint8_t*)>> in;
};

bool call(World& w, Object* self, const char* fn_name, const Args& args, uint8_t* ret_out = nullptr,
          size_t ret_size = 0,
          const std::function<void(Function*, const uint8_t*)>& read = {}) {
    (void)w;
    Vm& vm = *fixture().vm;
    Function* fn = vm.find_function(self, names().make(fn_name));
    NativeFn nf = fn ? vm.native_of(fn) : nullptr;
    if (!nf) return false;
    std::vector<uint8_t> parms(size_t(fn->props_size) + 16, 0);
    size_t i = 0;
    for (Property* pr : fn->own_props) {
        if (!(pr->prop_flags & CPF_Parm) || (pr->prop_flags & CPF_ReturnParm)) continue;
        if (i < args.in.size()) args.in[i](pr, parms.data() + pr->offset);
        ++i;
    }
    Frame f;
    f.node = fn;
    f.object = self;
    f.locals = parms.data();
    f.parm_buffer = true;
    uint8_t* ret = fn->return_prop ? parms.data() + fn->return_prop->offset : nullptr;
    try {
        nf(vm, f, self, ret);
    } catch (const VmError&) {
        struct_destroy(fn, parms.data());
        return false;
    }
    if (ret_out && ret) std::memcpy(ret_out, ret, ret_size);
    if (read) read(fn, parms.data());
    struct_destroy(fn, parms.data());
    return true;
}

std::function<void(Property*, uint8_t*)> arg_int(int32_t v) {
    return [v](Property*, uint8_t* at) { std::memcpy(at, &v, 4); };
}
std::function<void(Property*, uint8_t*)> arg_bool(bool v) {
    return [v](Property* p, uint8_t* at) { bool_set(p, at, v); };
}
std::function<void(Property*, uint8_t*)> arg_float(float v) {
    return [v](Property*, uint8_t* at) { std::memcpy(at, &v, 4); };
}
std::function<void(Property*, uint8_t*)> arg_object(Object* v) {
    return [v](Property*, uint8_t* at) { std::memcpy(at, &v, sizeof v); };
}
std::function<void(Property*, uint8_t*)> arg_vec(Vec3 v) {
    return [v](Property*, uint8_t* at) { std::memcpy(at, &v, sizeof v); };
}

}  // namespace

// SeqAct_Checkpoint.Activated branches on InputLinks[0].bHasImpulse (save) and
// InputLinks[1].bHasImpulse (load): the impulse is visible during Activated
// and cleared afterwards, and only the Save input reaches the save native.
// Update returns true to keep waiting; with the engine's pending action at
// Checkpoint_Default the node completes once world time passes its
// ActivationTime, and Deactivated raises Finished.
TEST(w1_checkpoint_save_input_and_latent_completion) {
    Fixture* f = ready();
    if (!f) return;
    World& w = *f->world;
    Object* game = f->make("AliceGame.AliceGameInfo", nullptr, "TestGameInfo");
    Object* engine = w.game_engine();
    CHECK(game && engine);
    if (!game || !engine) return;
    w.set_object(w.world_info(), "Game", game);
    w.set_byte(engine, "PendingCheckpointAction", 0);
    w.set_float(w.world_info(), "TimeSeconds", 10.f);
    auto build = [&](const char* seq_name) {
        Object* seq = f->make("Engine.Sequence", nullptr, seq_name);
        Object* cp = f->make("AliceGame.SeqAct_Checkpoint", seq, "Checkpoint");
        add_object(seq, "SequenceObjects", cp);
        input(cp, 0, "Save");
        input(cp, 1, "Load");
        output(cp, 0, "Out");
        output(cp, 1, "Finished");
        return std::make_pair(seq, cp);
    };

    auto [seq, cp] = build("CheckpointLoadSeq");
    Kismet k(f->lk, *f->vm, w);
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(k.activate_input(cp, 1));  // Load: the cooked LoadCheckpoint is empty
    CHECK(output_impulse(cp, 0));
    CHECK(!input_impulse(cp, 1));
    CHECK(!f->logged("SavePersistentSaveDataAndCheckPoint"));
    CHECK_NEAR(get<float>(cp, "ActivationTime"), 10.f, 1e-6f);

    auto [seq2, cp2] = build("CheckpointSaveSeq");
    Kismet k2(f->lk, *f->vm, w);
    CHECK(k2.adopt_sequence(seq2, nullptr));
    CHECK(k2.activate_input(cp2, 0));  // Save -> SavePersistentSaveDataAndCheckPoint
    CHECK(f->logged("SavePersistentSaveDataAndCheckPoint: save writing is not implemented"));
    CHECK_EQ(int(w.get_byte(engine, "PendingCheckpointAction")), 0);
    CHECK(output_impulse(cp2, 0));
    CHECK(!input_impulse(cp2, 0));
    CHECK_EQ(int(k2.latent_count()), 1);
    k2.tick(1.f / 30.f);  // first update: world time has not advanced, keep waiting
    k2.tick(1.f / 30.f);
    CHECK_EQ(int(k2.latent_count()), 1);
    CHECK(!output_impulse(cp2, 1));
    // No local player controller here, so Update reads the pending action
    // through None (Checkpoint_Default); the run log covers the real engine.
    w.set_float(w.world_info(), "TimeSeconds", 10.5f);
    k2.tick(1.f / 30.f);
    CHECK_EQ(int(k2.latent_count()), 0);
    CHECK(output_impulse(cp2, 1));  // Deactivated raised Finished
    w.set_object(w.world_info(), "Game", nullptr);
}

// A nested sequence's outputs do not fire on activation; SeqAct_FinishSequence
// fires the parent output whose LinkedOp it is, and the parent routes it.
TEST(w1_nested_sequence_output_fires_through_finish_sequence) {
    Fixture* f = ready();
    if (!f) return;
    Object* root = f->make("Engine.Sequence", nullptr, "FinishRoot");
    Object* nested = f->make("Engine.Sequence", root, "FinishNested");
    Object* entry = f->make("Engine.SeqEvent_SequenceActivated", nested, "Entry");
    Object* finish = f->make("Engine.SeqAct_FinishSequence", nested, "Finish");
    Object* after = f->make("Engine.SeqAct_SetBool", root, "After");
    Object* value = f->make("Engine.SeqVar_Bool", root, "AfterValue");
    CHECK(root && nested && entry && finish && after && value);
    if (!root || !nested || !entry || !finish || !after || !value) return;
    add_object(root, "SequenceObjects", nested);
    add_object(root, "SequenceObjects", after);
    add_object(root, "SequenceObjects", value);
    add_object(nested, "SequenceObjects", entry);
    add_object(nested, "SequenceObjects", finish);
    put(nested, "ParentSequence", root);
    put(entry, "ParentSequence", nested);
    put_bool(entry, "bEnabled", true);
    put_bool(after, "DefaultValue", true);
    input(nested, 0, "Start", entry);
    output(nested, 0, "Done", after, 0, finish);
    input(after, 0, "In");
    variable(after, 0, "Target", value, true);
    input(finish, 0, "In");

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(root, nullptr));
    CHECK(k.activate_input(nested, 0));
    CHECK(!output_impulse(nested, 0));
    k.tick(1.f / 30.f);
    k.tick(1.f / 30.f);
    CHECK_EQ(get<int32_t>(value, "bValue"), 0);
    CHECK(k.activate_input(finish, 0));
    CHECK(output_impulse(nested, 0));
    k.tick(1.f / 30.f);
    CHECK(get<int32_t>(value, "bValue") != 0);
}

// USeqAct_FinishSequence only fires the parent output; the nested sequence
// keeps updating, so an action inside it that fires later still routes its
// output (the regular grunt spawner's ConfigSphinxAgent runs after "NPC
// Spawned").
TEST(w1_finish_sequence_keeps_the_nested_sequence_running) {
    Fixture* f = ready();
    if (!f) return;
    Object* root = f->make("Engine.Sequence", nullptr, "KeepRoot");
    Object* nested = f->make("Engine.Sequence", root, "KeepNested");
    Object* entry = f->make("Engine.SeqEvent_SequenceActivated", nested, "KeepEntry");
    Object* finish = f->make("Engine.SeqAct_FinishSequence", nested, "KeepFinish");
    Object* later = f->make("Engine.SeqAct_SetBool", nested, "KeepLater");
    Object* next = f->make("Engine.SeqAct_SetBool", nested, "KeepNext");
    Object* value = f->make("Engine.SeqVar_Bool", nested, "KeepValue");
    Object* outside = f->make("Engine.SeqAct_SetBool", root, "KeepOutside");
    Object* outside_value = f->make("Engine.SeqVar_Bool", root, "KeepOutsideValue");
    CHECK(root && nested && entry && finish && later && next && value && outside && outside_value);
    if (!root || !nested || !entry || !finish || !later || !next || !value || !outside || !outside_value) return;
    add_object(root, "SequenceObjects", nested);
    add_object(root, "SequenceObjects", outside);
    add_object(root, "SequenceObjects", outside_value);
    for (Object* o : {entry, finish, later, next, value}) {
        add_object(nested, "SequenceObjects", o);
        put(o, "ParentSequence", nested);
    }
    put(nested, "ParentSequence", root);
    put_bool(entry, "bEnabled", true);
    put_bool(next, "DefaultValue", true);
    put_bool(outside, "DefaultValue", true);
    input(nested, 0, "Start", entry);
    output(nested, 0, "Done", outside, 0, finish);
    input(outside, 0, "In");
    variable(outside, 0, "Target", outside_value, true);
    input(finish, 0, "In");
    input(later, 0, "In");
    output(later, 0, "Out", next, 0);
    input(next, 0, "In");
    variable(next, 0, "Target", value, true);

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(root, nullptr));
    CHECK(k.activate_input(nested, 0));
    k.tick(1.f / 30.f);
    CHECK(k.activate_input(finish, 0));
    k.tick(1.f / 30.f);
    CHECK(get<int32_t>(outside_value, "bValue") != 0);
    CHECK(k.activate_input(later, 0));
    k.tick(1.f / 30.f);
    k.tick(1.f / 30.f);
    CHECK(get<int32_t>(value, "bValue") != 0);
}

// SeqAct_ActorFactory with AliceActorFactoryArchetypeAI: spawn from the
// archetype at the spawn point on the first update, the CDO's controller
// possesses the pawn, "Spawned" receives it, output 0 fires and the action
// finishes after SpawnCount actors.
TEST(w1_actor_factory_spawns_the_archetype_and_possesses) {
    Fixture* f = ready();
    if (!f) return;
    Class* factory_cls = f->lk.find_class("AliceGame.AliceActorFactoryArchetypeAI");
    CHECK(factory_cls && factory_cls->cdo);
    if (!factory_cls || !factory_cls->cdo) return;
    Object* cdo_ctrl = get<Object*>(factory_cls->cdo, "ControllerClass");
    CHECK(cdo_ctrl && cdo_ctrl->path() == "AliceGame.AliceGameKynapseAIController");

    Object* seq = f->make("Engine.Sequence", nullptr, "FactorySeq");
    Object* fa = f->make("Engine.SeqAct_ActorFactory", seq, "Factory");
    Object* factory = f->make("AliceGame.AliceActorFactoryArchetypeAI", fa, "AIFactory");
    Object* arch = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TestGruntArchetype");
    Object* point = f->make("Engine.PathNode", nullptr, "TestSpawnPoint");
    Object* point_var = f->make("Engine.SeqVar_Object", seq, "PointVar");
    Object* spawned_var = f->make("Engine.SeqVar_Object", seq, "SpawnedVar");
    Object* next = f->make("Engine.SeqAct_SetBool", seq, "AfterSpawn");
    Object* next_value = f->make("Engine.SeqVar_Bool", seq, "AfterSpawnValue");
    CHECK(seq && fa && factory && arch && point && point_var && spawned_var && next && next_value);
    if (!seq || !fa || !factory || !arch || !point || !point_var || !spawned_var || !next ||
        !next_value)
        return;
    for (Object* o : {fa, point_var, spawned_var, next, next_value})
        add_object(seq, "SequenceObjects", o);
    put(fa, "Factory", factory);
    put(factory, "ArchetypePawn", arch);
    put<int32_t>(arch, "Health", 25);
    put_bool(arch, "bHidden", true);
    f->world->set_vec(point, "Location", Vec3{100.f, 200.f, 300.f});
    f->world->set_rot(point, "Rotation", Rot3{0, -64, 0});
    put(point_var, "ObjValue", point);
    put_bool(next, "DefaultValue", true);
    input(fa, 0, "Spawn Actor");
    input(fa, 1, "Enable");
    input(fa, 2, "Disable");
    input(fa, 3, "Toggle");
    output(fa, 0, "Finished", next, 0);
    output(fa, 1, "Aborted");
    variable(fa, 0, "Spawn Point", point_var, false, "SpawnPoints");
    variable(fa, 1, "Spawned", spawned_var, true);
    input(next, 0, "In");
    variable(next, 0, "Target", next_value, true);

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(k.activate_input(fa, 0));
    CHECK(get_bool(fa, "bIsSpawning"));
    CHECK(k.spawned().empty());  // the first update is the next frame
    k.tick(1.f / 30.f);
    CHECK_EQ(int(k.spawned().size()), 1);
    if (k.spawned().empty()) return;
    Object* pawn = k.spawned()[0].pawn;
    Object* ctrl = k.spawned()[0].controller;
    CHECK(pawn && pawn->cls == arch->cls && pawn->archetype == arch);
    CHECK(ctrl && ctrl->cls->path() == "AliceGame.AliceGameKynapseAIController");
    if (!pawn || !ctrl) return;
    const Vec3 loc = f->world->get_vec(pawn, "Location");
    CHECK_NEAR(loc.x, 100.f, 0.001f);
    CHECK_NEAR(loc.y, 200.f, 0.001f);
    CHECK_NEAR(loc.z, 300.f, 0.001f);
    CHECK_EQ(f->world->get_rot(pawn, "Rotation").yaw, -64);
    CHECK_EQ(get<int32_t>(pawn, "Health"), 25);
    CHECK(get_bool(pawn, "bHidden"));
    CHECK(get_bool(pawn, "bKillDuringLevelTransition"));
    CHECK(f->world->get_object(pawn, "Controller") == ctrl);
    CHECK(f->world->get_object(ctrl, "Pawn") == pawn);
    CHECK(get<Object*>(spawned_var, "ObjValue") == pawn);
    CHECK_EQ(get<int32_t>(fa, "SpawnedCount"), 1);
    CHECK_EQ(int(k.latent_count()), 0);  // SpawnCount 1 reached: finished
    k.tick(1.f / 30.f);
    CHECK(get<int32_t>(next_value, "bValue") != 0);  // "Finished" reached the next op
    CHECK(!output_impulse(fa, 1));                   // "Aborted" never fires

    // Disable (input 2), then Spawn Actor: the update finishes without a spawn.
    CHECK(k.activate_input(fa, 2));
    CHECK(!get_bool(fa, "bEnabled"));
    CHECK(k.activate_input(fa, 0));
    k.tick(1.f / 30.f);
    k.tick(1.f / 30.f);
    CHECK_EQ(int(k.spawned().size()), 1);
    CHECK_EQ(int(k.latent_count()), 0);
    CHECK(k.activate_input(fa, 3));  // Toggle back on
    CHECK(get_bool(fa, "bEnabled"));
    f->world->destroy(pawn);
    f->world->destroy(ctrl);
}

// A factory class other than AliceActorFactoryArchetypeAI creates nothing and
// is logged; the action keeps retrying as UE3's UpdateOp does.
TEST(w1_actor_factory_other_factory_spawns_nothing) {
    Fixture* f = ready();
    if (!f) return;
    Object* seq = f->make("Engine.Sequence", nullptr, "OtherFactorySeq");
    Object* fa = f->make("Engine.SeqAct_ActorFactory", seq, "OtherFactory");
    Object* factory = f->make("Engine.ActorFactoryAI", fa, "PlainAIFactory");
    Object* point = f->make("Engine.PathNode", nullptr, "OtherSpawnPoint");
    Object* point_var = f->make("Engine.SeqVar_Object", seq, "OtherPointVar");
    CHECK(seq && fa && factory && point && point_var);
    if (!seq || !fa || !factory || !point || !point_var) return;
    add_object(seq, "SequenceObjects", fa);
    add_object(seq, "SequenceObjects", point_var);
    put(fa, "Factory", factory);
    put(point_var, "ObjValue", point);
    input(fa, 0, "Spawn Actor");
    output(fa, 0, "Finished");
    variable(fa, 0, "Spawn Point", point_var, false, "SpawnPoints");

    Kismet k(f->lk, *f->vm, *f->world);
    CHECK(k.adopt_sequence(seq, nullptr));
    CHECK(k.activate_input(fa, 0));
    k.tick(1.f / 30.f);
    k.tick(1.f / 30.f);
    CHECK(k.spawned().empty());
    CHECK_EQ(int(k.latent_count()), 1);
    CHECK(!output_impulse(fa, 0));
    bool logged = false;
    for (const std::string& line : k.log())
        if (line.find("Engine.ActorFactoryAI is not implemented") != std::string::npos) logged = true;
    CHECK(logged);
}

// TV-0001 state-access cases: the missing-association paths (no associated
// actor, no cached entity, entity without brain, incompatible brain) return -1
// and change nothing; a cached entity with a compatible brain is read and
// written as is.
TEST(w1_kynapse_brain_state_follows_tv0001) {
    Fixture* f = ready();
    if (!f) return;
    World& w = *f->world;
    Object* ctrl = f->make("AliceGame.AliceGameKynapseAIController", nullptr, "TestKynapseCtrl");
    Object* pawn = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TestKynapsePawn");
    CHECK(ctrl && pawn);
    if (!ctrl || !pawn) return;
    auto get_state = [&]() {
        int32_t v = 12345;
        CHECK(call(w, ctrl, "GetBrainState", {}, reinterpret_cast<uint8_t*>(&v), 4));
        return v;
    };
    kynapse_clear_entity(ctrl);
    put<Object*>(ctrl, "Pawn", nullptr);
    kynapse_cache_entity(ctrl, KynapseEntity{true, KynapseBrain{true, 42, false}});
    CHECK_EQ(get_state(), -1);  // no associated actor
    put(ctrl, "Pawn", pawn);
    kynapse_clear_entity(ctrl);
    CHECK_EQ(get_state(), -1);  // no cached entity
    kynapse_cache_entity(ctrl, KynapseEntity{false, KynapseBrain{true, 42, false}});
    CHECK_EQ(get_state(), -1);  // entity without a brain
    kynapse_cache_entity(ctrl, KynapseEntity{true, KynapseBrain{false, 42, false}});
    CHECK_EQ(get_state(), -1);  // incompatible brain type
    CHECK(call(w, ctrl, "SetBrainState", {{arg_int(11)}}));
    CHECK_EQ(kynapse_entity(ctrl)->brain.state, 42);
    CHECK(call(w, ctrl, "ActivateKynapseBrain", {{arg_bool(true)}}));
    CHECK(!kynapse_entity(ctrl)->brain.active);

    kynapse_cache_entity(ctrl, KynapseEntity{true, KynapseBrain{true, 42, false}});
    CHECK_EQ(get_state(), 42);
    CHECK(call(w, ctrl, "SetBrainState", {{arg_int(-17)}}));
    CHECK_EQ(kynapse_entity(ctrl)->brain.state, -17);
    CHECK_EQ(get_state(), -17);
    CHECK(call(w, ctrl, "ActivateKynapseBrain", {{arg_bool(true)}}));
    CHECK(kynapse_entity(ctrl)->brain.active);
    CHECK(call(w, ctrl, "ActivateKynapseBrain", {{arg_bool(false)}}));
    CHECK(!kynapse_entity(ctrl)->brain.active);
    kynapse_clear_entity(ctrl);
    CHECK_EQ(get_state(), -1);
}

TEST(w1_tv0021_damage_notifications_preserve_health_on_missing_brain_and_alice_receiver) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* npc = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "NotifyDamageNpc");
    Object* npc_controller = f->make("AliceGame.AliceGameKynapseAIController", nullptr, "NotifyDamageAi");
    Object* alice = f->make("AliceGame.AlicePawn", nullptr, "NotifyDamageAlice");
    Object* player_controller = f->make("AliceGame.AlicePlayerController", nullptr, "NotifyDamagePlayer");
    Object* vorpal = f->lk.find_class("AliceGame.DmgType_VorpalBlade_Melee");
    Object* blunt = f->lk.find_class("AliceGame.DmgType_General_Melee_Blunt1");
    CHECK(npc && npc_controller && alice && player_controller && vorpal && blunt);
    if (!npc || !npc_controller || !alice || !player_controller || !vorpal || !blunt) return;
    put(npc_controller, "Pawn", npc);
    put(player_controller, "Pawn", alice);
    put(npc, "Health", int32_t{25});
    put(alice, "Health", int32_t{64});
    put(npc, "CurrentDmgStrength", uint8_t{3});
    CHECK(!kynapse_controller_brain(world, npc_controller));
    CHECK(call(world, npc_controller, "KynapseTakeDamager", {{arg_object(player_controller), arg_vec({1,2,3}),
        arg_int(12), arg_object(vorpal), arg_vec({4,5,6})}}));
    CHECK_EQ(get<int32_t>(npc, "Health"), 25);
    CHECK(!kynapse_controller_brain(world, npc_controller));

    CHECK(call(world, player_controller, "KynapseTakeDamager", {{arg_object(npc_controller), arg_vec({4,5,6}),
        arg_int(17), arg_object(blunt), arg_vec({1,2,3})}}));
    CHECK_EQ(get<int32_t>(alice, "Health"), 64);
    CHECK(!kynapse_controller_brain(world, player_controller));
}

TEST(w1_damage_notifications_use_brain_state_typed_events_and_world_blindness) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TestDamageNoticePawn");
    Object* boundary = f->make("Engine.SeqEvent_Death", nullptr, "TestDamageNoticeUnrelated");
    Object* damage = f->make("Engine.SeqEvent_AITakeDamage", nullptr, "TestDamageNoticeEvent");
    CHECK(pawn && boundary && damage);
    if (!pawn || !boundary || !damage) return;
    Object* info = world.world_info();
    const bool saved_blindness = world.get_bool(info, "bNPCBlindOn");
    const bool saved_god_mode = world.get_bool(info, "bNPCGodModeOn");
    world.set_bool(info, "bNPCBlindOn", false);
    CHECK(!kynapse_damage_notification_allowed(world, pawn, 3));
    add_object(pawn, "GeneratedEvents", nullptr);
    add_object(pawn, "GeneratedEvents", boundary);
    CHECK(!kynapse_damage_notification_allowed(world, pawn, 3));
    CHECK(kynapse_damage_notification_allowed(world, pawn, 2));

    add_object(pawn, "GeneratedEvents", damage);
    world.set_bool(info, "bNPCGodModeOn", true);
    CHECK(kynapse_damage_notification_allowed(world, pawn, 3));
    CHECK(kynapse_damage_notification_allowed(world, pawn, 2));
    world.set_bool(info, "bNPCGodModeOn", false);
    world.set_bool(info, "bNPCBlindOn", true);
    CHECK(!kynapse_damage_notification_allowed(world, pawn, 3));
    CHECK(!kynapse_damage_notification_allowed(world, pawn, 2));
    world.set_bool(info, "bNPCBlindOn", saved_blindness);
    world.set_bool(info, "bNPCGodModeOn", saved_god_mode);
}

TEST(w1_notify_kismet_control_changes_only_brain_states_two_and_three) {
    Fixture* f = ready();
    if (!f) return;
    Object* ctrl = f->make("AliceGame.AliceGameKynapseAIController", nullptr, "TestKismetCtrl");
    Object* pawn = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TestKismetPawn");
    Object* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "TestKismetMesh");
    CHECK(ctrl && pawn && mesh);
    if (!ctrl || !pawn || !mesh) return;
    put(pawn, "Mesh", mesh);
    put(ctrl, "Pawn", pawn);
    CHECK(call(*f->world, ctrl, "NotifyKismetControll", {{arg_bool(true)}}));
    for (int initial : {1, 2, 3, 6}) {
        for (bool set : {false, true}) {
            kynapse_cache_entity(ctrl, KynapseEntity{true, KynapseBrain{true, initial, false}});
            put(mesh, "RootMotionMode", uint8_t(2));
            CHECK(call(*f->world, ctrl, "NotifyKismetControll", {{arg_bool(set)}}));
            CHECK_EQ(kynapse_entity(ctrl)->brain.state,
                     initial == 2 || initial == 3 ? (set ? 3 : 2) : initial);
            CHECK_EQ(int(get<uint8_t>(mesh, "RootMotionMode")),
                     (initial == 2 || initial == 3) && !set ? 0 : 2);
        }
    }
    kynapse_clear_entity(ctrl);
}

TEST(w1_melee_queue_preserves_one_frame_contact_after_same_tick_close) {
    Fixture* f = ready();
    if (!f) return;
    Object* weapon = f->make("AliceGame.NPCWeapon_General_Melee_Blunt1", nullptr, "TestMeleeWeapon");
    CHECK(weapon);
    if (!weapon) return;
    World& world = *f->world;
    auto activate = [&] {
        CHECK(call(world, weapon, "SendActiveMeleeAttackMessage", {{
            [](Property* p, uint8_t* at) {
                Struct* message = prop_struct_type(p);
                Property* targets = member(message, "bNPCWeaponCanAttackOtherNPC");
                Property* damage = member(message, "AttackDamage");
                CHECK(targets && damage);
                if (!targets || !damage) return;
                bool_set(targets, at + targets->offset, true);
                const float value = 8.f;
                std::memcpy(at + damage->offset, &value, sizeof value);
            }
        }}));
    };
    activate();
    weapon_melee_tick(world, weapon);
    CHECK(get_bool(weapon, "bMeleeAttackCollisionTestActive"));
    CHECK(world.melee_activation(weapon).allow_npc_targets);

    activate();
    CHECK(call(world, weapon, "SendDeactiveMeleeAttackMessage", {{arg_float(52.f)}}));
    CHECK(get_bool(weapon, "bMeleeAttackCollisionTestActive"));
    CHECK(world.melee_activation(weapon).allow_npc_targets);
    CHECK(call(world, weapon, "SendKeyPoseMeleeAttackCollisionMessage", {{arg_float(0.f)}}));
    Struct* message = nullptr;
    const uint8_t* close = link(weapon, "MeleeAttackMessageArray", 1, &message);
    CHECK_EQ(get<ScriptArray>(weapon, "MeleeAttackMessageArray").num, 3);
    const Property* close_type = member(message, "MeleeAttackMsg");
    const Property* close_time = member(message, "MsgTime");
    CHECK(close && close_type && close_time);
    if (!close || !close_type || !close_time) return;
    CHECK_EQ(close[close_type->offset], 2);
    float time = 0.f;
    std::memcpy(&time, close + close_time->offset, sizeof time);
    CHECK_EQ(time, 52.f);

    weapon_melee_tick(world, weapon);
    CHECK(!get_bool(weapon, "bMeleeAttackCollisionTestActive"));
    CHECK(get_bool(weapon, "bNeedMeleeAttackCollisionCheckThisFrame"));
    CHECK(!world.melee_activation(weapon).allow_npc_targets);
    CHECK_EQ(world.melee_activation(weapon).override_damage, 8.f);
    CHECK_EQ(get<ScriptArray>(weapon, "MeleeAttackMessageArray").num, 0);
    weapon_melee_tick(world, weapon);
    CHECK(!get_bool(weapon, "bNeedMeleeAttackCollisionCheckThisFrame"));
}

TEST(w1_combo_blend_special_move_uses_exclusive_enum_delimiters) {
    Fixture* f = ready();
    if (!f) return;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "TestComboBlend");
    CHECK(pawn);
    if (!pawn) return;
    for (uint8_t move : {0, 12, 13, 14, 15, 16, 17, 31, 255}) {
        put(pawn, "SpecialMove", move);
        for (bool ending : {false, true}) {
            put_bool(pawn, "bEndingSpecialMove", ending);
            uint32_t result = 0;
            CHECK(call(*f->world, pawn, "IsDoingComboBlendSpecialMove", {},
                       reinterpret_cast<uint8_t*>(&result), sizeof result));
            CHECK_EQ(result != 0, move >= 13 && move <= 16);
        }
    }
}

TEST(w1_doing_special_move_compares_the_byte_and_checks_ending) {
    Fixture* f = ready();
    if (!f) return;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "TestSpecialMove");
    CHECK(pawn);
    if (!pawn) return;
    for (uint8_t current : {uint8_t(0), uint8_t(13), uint8_t(255)}) {
        put(pawn, "SpecialMove", current);
        for (bool ending : {false, true}) {
            put_bool(pawn, "bEndingSpecialMove", ending);
            for (uint8_t requested : {uint8_t(0), uint8_t(13), uint8_t(255)}) {
                uint32_t result = 0;
                CHECK(call(*f->world, pawn, "IsDoingSpecialMove", {{
                    [requested](Property*, uint8_t* at) { *at = requested; }
                }}, reinterpret_cast<uint8_t*>(&result), sizeof result));
                CHECK_EQ(result != 0, !ending && current == requested);
            }
        }
    }
}

// The latent Kynapse commands are not implemented: they consume their
// arguments, return false, write no latent state and log once.
TEST(w1_kynapse_latent_commands_return_false) {
    Fixture* f = ready();
    if (!f) return;
    World& w = *f->world;
    Object* ctrl = f->make("AliceGame.AliceGameKynapseAIController", nullptr, "TestLatentCtrl");
    Object* target = f->make("Engine.PathNode", nullptr, "TestLatentTarget");
    CHECK(ctrl && target);
    if (!ctrl || !target) return;
    put_bool(ctrl, "newLatentAction", false);
    struct Case {
        const char* fn;
        Args args;
    };
    const Case cases[] = {
        {"KynapseGoTo", {{arg_vec(Vec3{2.f, 4.f, 8.f})}}},
        {"KynapseWander", {{arg_float(2.5f)}}},
        {"KynapseFlee", {{arg_float(2.5f)}}},
        {"KynapseHide", {{arg_float(2.5f)}}},
        {"KynapseShoot", {{arg_object(target), arg_float(2.5f)}}},
        {"KynapseFollow", {{arg_object(target), arg_float(2.5f)}}},
    };
    for (const Case& c : cases) {
        uint32_t ret = 7;
        CHECK(call(w, ctrl, c.fn, c.args, reinterpret_cast<uint8_t*>(&ret), 4));
        CHECK_EQ(ret, 0u);
        CHECK(f->logged(std::string("Kynapse.KynapseAIController.") + c.fn));
    }
    CHECK(!get_bool(ctrl, "newLatentAction"));
    CHECK(get<Object*>(ctrl, "latentTarget") == nullptr);
    CHECK_EQ(get<float>(ctrl, "latentDuration"), 0.f);
}

TEST(w1_custom_npc_reuses_the_body_and_owns_decoration_components) {
    Fixture* f = ready();
    if (!f) return;
    Object* pawn = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TestCustomNpc");
    Object* body = f->make("Engine.SkeletalMeshComponent", pawn, "Body");
    Object* body_asset = f->make("Engine.SkeletalMesh", nullptr, "BodyAsset");
    Object* decoration_asset = f->make("Engine.SkeletalMesh", nullptr, "DecorationAsset");
    CHECK(pawn && body && body_asset && decoration_asset);
    if (!pawn || !body || !body_asset || !decoration_asset) return;
    put(pawn, "Mesh", body);

    Property* selected_component = nullptr;
    Property* selected_index = nullptr;
    for (int i = 0; i < 2; ++i) {
        Struct* type = nullptr;
        uint8_t* row = link(pawn, "NPCAttachmentComponentsArray", i, &type);
        CHECK(row && type);
        if (!row || !type) return;
        auto put_field = [&](const char* name, auto value) {
            std::memcpy(row + member(type, name)->offset, &value, sizeof value);
        };
        put_field("ComponentChance", int32_t(100));
        put_field("ExclusiveArrayIndex", int32_t(-1));
        put_field("NPCAttachmentComponentType", uint8_t(i == 0 ? 1 : 0));
        put_field("ScaleValue", i == 0 ? .75f : 1.f);
        Property* choices = member(type, "ComponentSkeletalMeshArray");
        auto& candidates = *reinterpret_cast<ScriptArray*>(row + choices->offset);
        Property* inner = prop_inner(choices);
        array_resize(candidates, 1, prop_element_stride(inner));
        Object* asset = i == 0 ? body_asset : decoration_asset;
        Property* skeletal_mesh = member(prop_struct_type(inner), "ComponentSkeletalMesh");
        std::memcpy(static_cast<uint8_t*>(candidates.data) + skeletal_mesh->offset,
                    &asset, sizeof asset);
        selected_component = member(type, "CurrentAttachmentMeshComponent");
        selected_index = member(type, "CurrentAttachmentMeshComponentIndex");
    }

    CHECK(call(*f->world, pawn, "CustomNPC", {}));
    for (int i = 0; i < 2; ++i) {
        Struct* type = nullptr;
        uint8_t* row = link(pawn, "NPCAttachmentComponentsArray", i, &type);
        Object* component = nullptr;
        int32_t index = -1;
        std::memcpy(&component, row + selected_component->offset, sizeof component);
        std::memcpy(&index, row + selected_index->offset, sizeof index);
        CHECK_EQ(index, 0);
        CHECK(component);
        if (!component) continue;
        if (i == 0) {
            CHECK(component == body);
            CHECK(get<Object*>(component, "SkeletalMesh") == body_asset);
            CHECK_EQ(get<float>(component, "Scale"), .75f);
            CHECK(get_bool(component, "bHasPhysicsAssetInstance"));
        } else {
            CHECK(component->outer == pawn);
            CHECK(get<Object*>(component, "SkeletalMesh") == decoration_asset);
            CHECK(get<Object*>(component, "ParentAnimComponent") == body);
        }
    }
}

// Controller.SetFocalPoint stores the world position without a movable base
// and clears it for a zero vector; Pawn.IsHumanControlled is true only for a
// PlayerController; PrimitiveComponent.SetScale3D writes Scale3D.
TEST(w1_controller_and_component_natives) {
    Fixture* f = ready();
    if (!f) return;
    World& w = *f->world;
    Object* ai = f->make("AliceGame.AliceGameKynapseAIController", nullptr, "TestFocalCtrl");
    Object* pc = f->make("Engine.PlayerController", nullptr, "TestFocalPC");
    Object* pawn = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TestFocalPawn");
    Object* comp = f->make("Engine.StaticMeshComponent", nullptr, "TestScaleComp");
    CHECK(ai && pc && pawn && comp);
    if (!ai || !pc || !pawn || !comp) return;
    Property* focal = prop(ai, "FocalPosition");
    Struct* bp = focal ? prop_struct_type(focal) : nullptr;
    Property* pos = member(bp, "Position");
    Property* base = member(bp, "Base");
    CHECK(focal && pos && base);
    if (!focal || !pos || !base) return;
    put(ai, "Pawn", pawn);
    CHECK(call(w, ai, "SetFocalPoint", {{arg_vec(Vec3{10.f, 20.f, 30.f}), arg_bool(true)}}));
    Vec3 v{};
    std::memcpy(&v, ai->props + focal->offset + pos->offset, sizeof v);
    Object* b = reinterpret_cast<Object*>(1);
    std::memcpy(&b, ai->props + focal->offset + base->offset, sizeof b);
    CHECK_NEAR(v.x, 10.f, 1e-4f);
    CHECK_NEAR(v.y, 20.f, 1e-4f);
    CHECK_NEAR(v.z, 30.f, 1e-4f);
    CHECK(b == nullptr);  // the pawn has no Base
    CHECK(call(w, ai, "SetFocalPoint", {{arg_vec(Vec3{0.f, 0.f, 0.00001f}), arg_bool(false)}}));
    std::memcpy(&v, ai->props + focal->offset + pos->offset, sizeof v);
    CHECK_EQ(v.z, 0.f);

    uint32_t human = 7;
    put(pawn, "Controller", ai);
    CHECK(call(w, pawn, "IsHumanControlled", {{arg_object(nullptr)}}, reinterpret_cast<uint8_t*>(&human), 4));
    CHECK_EQ(human, 0u);
    CHECK(call(w, pawn, "IsHumanControlled", {{arg_object(pc)}}, reinterpret_cast<uint8_t*>(&human), 4));
    CHECK_EQ(human, 1u);
    put<Object*>(pawn, "Controller", nullptr);

    CHECK(call(w, comp, "SetScale3D", {{arg_vec(Vec3{1.5f, 2.f, 0.5f})}}));
    const Vec3 s = get<Vec3>(comp, "Scale3D");
    CHECK_NEAR(s.x, 1.5f, 1e-6f);
    CHECK_NEAR(s.y, 2.f, 1e-6f);
    CHECK_NEAR(s.z, 0.5f, 1e-6f);
}

TEST(w1_kynapse_service_is_created_again_after_stream_out) {
    auto* f = ready();
    if (!f) return;
    Vm vm(f->lk);
    World world(f->lk, vm);
    Class* type = f->lk.find_class("Kynapse.KynapseWorld");
    CHECK(type != nullptr);
    if (!type) return;
    world.prepare_begin_play();

    Object* first = vm.new_object(type, nullptr, names().make("TestKynapseWorld"));
    CHECK_EQ(world.adopt_streamed_level(nullptr, {first}), size_t(1));
    CHECK(world.sphinx_service() != nullptr);
    world.remove_level({first});
    CHECK(world.sphinx_service() == nullptr);

    Object* second = vm.new_object(type, nullptr, names().make("ReloadedKynapseWorld"));
    CHECK_EQ(world.adopt_streamed_level(nullptr, {second}), size_t(1));
    CHECK(world.sphinx_service() != nullptr);
    world.remove_level({second});
    CHECK(world.sphinx_service() == nullptr);
}

TEST(w1_ability_camera_matches_record_identity_and_signed_id) {
    Fixture* f = ready();
    if (!f) return;
    register_ability_camera_natives(*f->vm);
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "AbilityCameraPawn");
    CHECK(pawn);
    if (!pawn) return;
    Property* first = prop(pawn, "IntNormalCamera");
    Property* second = nullptr;
    if (first) {
        for (Property* p : pawn->cls->all_props) {
            if (p == first || p->pk != PropKind::Struct || p->ref != first->ref) continue;
            second = p;
            break;
        }
    }
    Property* camera_id = member(prop_struct_type(first), "CameraID");
    CHECK(first && second && camera_id);
    if (!first || !second || !camera_id) return;

    auto set_id = [&](Property* record, int32_t id) {
        std::memcpy(pawn->props + record->offset + camera_id->offset, &id, sizeof id);
    };
    auto with_record = [&](const char* name, Property* record) {
        Function* fn = f->vm->find_function(pawn, names().make(name));
        NativeFn native = fn ? f->vm->native_of(fn) : nullptr;
        CHECK(native);
        if (!native) return false;
        const auto& objects = f->lk.objects();
        uint32_t index = 0;
        while (index < objects.size() && f->lk.object(index) != record) ++index;
        CHECK(index < objects.size());
        if (index >= objects.size()) return false;
        uint8_t code[Linker::kScriptPtrSize + 2] = {EX_InstanceVariable};
        code[sizeof code - 1] = EX_EndFunctionParms;
        std::memcpy(code + 1, &index, sizeof index);
        Frame frame;
        frame.node = fn;
        frame.object = pawn;
        frame.code = code;
        frame.code_size = sizeof code;
        uint32_t matched = 0;
        native(*f->vm, frame, pawn, reinterpret_cast<uint8_t*>(&matched));
        return matched != 0;
    };
    set_id(first, -1);
    set_id(second, -1);
    CHECK(!with_record("IsCurAbilityCamera", first));
    with_record("SetCurAbilityCamera", first);
    CHECK(with_record("IsCurAbilityCamera", first));
    CHECK(!with_record("IsCurAbilityCamera", second));
    set_id(first, 3);
    with_record("SetCurAbilityCamera", first);
    set_id(first, 7);
    set_id(second, 7);
    CHECK(with_record("IsCurAbilityCamera", second));
    set_id(second, 8);
    CHECK(!with_record("IsCurAbilityCamera", second));
    CHECK(with_record("IsCurAbilityCamera", first));
    World& world = *f->world;
    with_record("SetCurCameraPreset", first);
    uint32_t status = 0;
    auto read_preset = [&](int32_t expected) {
        std::vector<uint8_t> untouched(size_t(first->size()), 0);
        const int32_t sentinel = 16;
        std::memcpy(untouched.data() + camera_id->offset, &sentinel, sizeof sentinel);
        CHECK(call(world, pawn, "GetCurCameraPreset", {{[&](Property*, uint8_t* at) {
            std::memcpy(at, untouched.data(), untouched.size());
        }}}, reinterpret_cast<uint8_t*>(&status), sizeof status, [&](Function* fn, const uint8_t* parms) {
            const Property* param = fn->own_props.front();
            const auto* expected_record = status ? pawn->props + first->offset : untouched.data();
            CHECK(std::memcmp(parms + param->offset, expected_record, untouched.size()) == 0);
            int32_t id = 0;
            std::memcpy(&id, parms + param->offset + camera_id->offset, sizeof id);
            CHECK_EQ(id, expected);
        }));
    };
    set_id(first, 22);
    read_preset(22);
    CHECK(status);
    Property* active = prop(pawn, "ActiveCameraPresets");
    CHECK(active);
    if (active) {
        auto* list = reinterpret_cast<ScriptArray*>(pawn->props + active->offset);
        array_resize(*list, 1, prop_element_stride(prop_inner(active)));
    }
    CHECK(call(world, pawn, "SetCurCameraPresetNull", {}));
    read_preset(16);
    CHECK_EQ(status, 0u);
    CHECK_EQ(get<ScriptArray>(pawn, "ActiveCameraPresets").max, 0);
    CHECK(with_record("IsCurAbilityCamera", first));
    CHECK(call(world, pawn, "SetCurAbilityCameraNull", {}));
    CHECK(!with_record("IsCurAbilityCamera", first));
}

namespace {
Object* alice_export(Fixture& fixture, int index) {
    for (const auto& pkg : fixture.lk.packages())
        if (pkg->name() == "AliceGame") return fixture.lk.resolve(pkg.get(), index);
    return nullptr;
}
}

TEST(w1_tv0023_detect_ground_uses_pose_bounds_and_preserves_outs) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* blade_model = alice_export(*f, 44472);
    Object* blade_mesh = get<Object*>(blade_model, "Mesh");
    Object* skeleton = get<Object*>(blade_mesh, "SkeletalMesh");
    Object* mesh = f->make("Engine.SkeletalMeshComponent", nullptr, "GroundProbeMesh");
    Object* asset = f->make("Engine.PhysicsAsset", nullptr, "GroundProbeAsset");
    Object* sentinel = f->make("Engine.PhysicalMaterial", nullptr, "GroundProbeSentinel");
    Object* oil = f->make("Engine.PhysicalMaterial", nullptr, "GroundProbeOil");
    Object* other = f->make("Engine.PhysicalMaterial", nullptr, "GroundProbeOther");
    CHECK(skeleton && mesh && asset && sentinel && oil && other);
    if (!skeleton || !mesh || !asset || !sentinel || !oil || !other) return;
    put(mesh, "SkeletalMesh", skeleton);
    put(mesh, "Scale", 1.f);
    put(mesh, "Scale3D", Vec3{1,1,1});
    const Name root = names().make("Bone_WP1");
    Vec3 pose{};
    Quat orientation{};
    animtree_preload(f->lk);
    const bool posed = animtree_runtime(world, mesh)->bone_transform(root, 1, &pose, &orientation);
    CHECK(posed);
    if (!posed) return;
    const Quat inverse{-orientation.x, -orientation.y, -orientation.z, orientation.w};
    auto place_at = [&](Vec3 world_center) {
        put(mesh, "Translation", Vec3{world_center.x - pose.x, world_center.y - pose.y, world_center.z - pose.z});
    };

    auto make_body = [&](Vec3 half, Vec3 relative, Object* material) -> Object* {
        Object* body = f->make("Engine.RB_BodySetup", asset, "GroundProbeBody");
        const Property* aggregate = prop(body, "AggGeom");
        Struct* type = aggregate ? prop_struct_type(aggregate) : nullptr;
        const Property* boxes = member(type, "BoxElems");
        CHECK(body && boxes);
        if (!body || !boxes) return nullptr;
        put(body, "BoneName", root);
        put(body, "PhysMaterial", material);
        auto* array = reinterpret_cast<ScriptArray*>(body->props + aggregate->offset + boxes->offset);
        const Property* inner = prop_inner(boxes);
        Struct* shape = prop_struct_type(inner);
        array_resize(*array, 1, prop_element_stride(inner));
        auto* bytes = static_cast<uint8_t*>(array->data);
        for (const auto& pair : {std::pair{"X", half.x}, std::pair{"Y", half.y}, std::pair{"Z", half.z}}) {
            const float size = pair.second * 2.f;
            std::memcpy(bytes + member(shape, pair.first)->offset, &size, sizeof size);
        }
        const Property* tm = member(shape, "TM");
        Struct* matrix = prop_struct_type(tm);
        for (const auto& pair : {std::pair{"XPlane", Vec3{1,0,0}}, std::pair{"YPlane", Vec3{0,1,0}},
                                 std::pair{"ZPlane", Vec3{0,0,1}}, std::pair{"WPlane", relative}}) {
            const Property* row = member(matrix, pair.first);
            Struct* type = prop_struct_type(row);
            const Vec3 v = quat_rotate(inverse, pair.second);
            for (const auto& coord : {std::pair{"X", v.x}, std::pair{"Y", v.y}, std::pair{"Z", v.z}})
                std::memcpy(bytes + tm->offset + row->offset + member(type, coord.first)->offset,
                            &coord.second, sizeof coord.second);
        }
        add_object(asset, "BodySetup", body);
        return body;
    };
    auto* indices = reinterpret_cast<ScriptArray*>(asset->props + prop(asset, "BoundsBodies")->offset);
    auto choose = [&](int32_t index) {
        array_resize(*indices, 1, sizeof index);
        std::memcpy(indices->data, &index, sizeof index);
    };
    auto query = [&](Vec3 ground, Vec3 extent, bool expected, Object* material, Vec3 position,
                     Object* first_material) {
        uint32_t result = 0;
        CHECK(call(world, asset, "DetectAABBHitGround",
                   {{arg_object(first_material), arg_vec({-1,-1,-1}), arg_object(mesh),
                     arg_vec(ground), arg_vec(extent), arg_bool(false)}},
                   reinterpret_cast<uint8_t*>(&result), sizeof result,
                   [&](Function* fn, const uint8_t* parms) {
                       Object* out = nullptr;
                       Vec3 loc{};
                       std::memcpy(&out, parms + member(fn, "PhysMat")->offset, sizeof out);
                       std::memcpy(&loc, parms + member(fn, "HitLocation")->offset, sizeof loc);
                       CHECK(out == material);
                       CHECK_NEAR(loc.x, position.x, 1e-4);
                       CHECK_NEAR(loc.y, position.y, 1e-4);
                       CHECK_NEAR(loc.z, position.z, 1e-4);
                   }));
        CHECK_EQ(result != 0, expected);
    };

    Object* first = make_body({4,3,10}, {}, oil);
    CHECK(first);
    if (!first) return;
    choose(0);
    place_at({110,205,15});
    auto bounds = physics_asset_pose_bounds(world, mesh, asset);
    CHECK_NEAR(bounds.min.x, 106.f, 1e-4);
    CHECK_NEAR(bounds.min.y, 202.f, 1e-4);
    CHECK_NEAR(bounds.min.z, 5.f, 1e-4);
    CHECK_NEAR(bounds.max.x, 114.f, 1e-4);
    CHECK_NEAR(bounds.max.y, 208.f, 1e-4);
    CHECK_NEAR(bounds.max.z, 25.f, 1e-4);
    query({100,200,0}, {500,500,5}, true, oil, {110,205,5}, sentinel);
    place_at({110,205,16});
    query({100,200,0}, {500,500,5}, false, sentinel, {-1,-1,-1}, sentinel);

    Object* owner = f->make("Engine.CameraActor", nullptr, "GroundProbeOwner");
    CHECK(owner);
    if (!owner) return;
    put(mesh, "Owner", owner);
    put(owner, "DrawScale", 2.f);
    put(owner, "DrawScale3D", Vec3{1,1,1});
    put(mesh, "Scale", .5f);
    put(mesh, "Translation", Vec3{(110.f-pose.x)*.5f, (205.f-pose.y)*.5f, (15.f-pose.z)*.5f});
    query({100,200,0}, {500,500,5}, true, oil, {110,205,5}, sentinel);
    put<Object*>(mesh, "Owner", nullptr);
    put(mesh, "Scale", 1.f);
    put(mesh, "Scale3D", Vec3{1,2,1});
    put(mesh, "Translation", Vec3{3,2,4});
    query({0,0,0}, {5,5,5}, true, oil, {3,2,5}, sentinel);
    put(mesh, "Scale3D", Vec3{1,1,1});

    auto* bodies = reinterpret_cast<ScriptArray*>(asset->props + prop(asset, "BodySetup")->offset);
    array_resize(*bodies, 0, sizeof(Object*));
    CHECK(make_body({4,2,2}, {}, nullptr));
    place_at({8,1,13});
    query({0,0,10}, {5,5,5}, true, sentinel, {8,1,15}, sentinel);

    array_resize(*bodies, 0, sizeof(Object*));
    CHECK(make_body({1,1,1}, {-4,-2,95}, oil));
    CHECK(make_body({1,1,1}, {}, other));
    choose(1);
    place_at({4,2,5});
    query({0,0,0}, {500,500,5}, true, oil, {4,2,5}, sentinel);
    put_bool(mesh, "bConsiderAllBodiesForBounds", true);
    bounds = physics_asset_pose_bounds(world, mesh, asset);
    CHECK_NEAR(bounds.max.z, 101.f, 1e-4);

    array_resize(*bodies, 0, sizeof(Object*));
    array_resize(*indices, 0, sizeof(int32_t));
    put(mesh, "Translation", Vec3{3,2,4});
    query({0,0,0}, {5,5,5}, true, nullptr, {3,2,5}, nullptr);
}

namespace {
struct GroundCallerCapture {
    Object* ground_actor = nullptr;
    int traces = 0, checks = 0, mask = 0;
    bool trace_actors = false, debug = true;
    Vec3 start{}, end{}, trace_extent{}, ground{}, extent{};
    Object* asset = nullptr;
    Object* mesh = nullptr;
};
GroundCallerCapture* ground_caller = nullptr;

void trace_test_ground(Vm& vm, Frame& frame, Object*, uint8_t* result) {
    auto& capture = *ground_caller;
    ++capture.traces;
    Vec3 scratch{};
    uint8_t info[256]{};
    auto* out = vm.get_ref(frame, reinterpret_cast<uint8_t*>(&scratch));
    vm.get_ref(frame, reinterpret_cast<uint8_t*>(&scratch));
    vm.get_struct(frame, &capture.end, sizeof capture.end);
    vm.get_struct(frame, &capture.start, sizeof capture.start);
    capture.trace_actors = vm.get_bool(frame);
    vm.get_struct(frame, &capture.trace_extent, sizeof capture.trace_extent);
    vm.get_ref(frame, info);
    capture.mask = vm.get_int(frame);
    vm.finish(frame);
    const Vec3 point{3, 7, 0};
    std::memcpy(out, &point, sizeof point);
    if (result) std::memcpy(result, &capture.ground_actor, sizeof capture.ground_actor);
}

void capture_ground_bounds_call(Vm& vm, Frame& frame, Object* asset, uint8_t* result) {
    auto& capture = *ground_caller;
    ++capture.checks;
    Object* material = nullptr;
    Vec3 position{};
    vm.get_ref(frame, reinterpret_cast<uint8_t*>(&material));
    vm.get_ref(frame, reinterpret_cast<uint8_t*>(&position));
    capture.asset = asset;
    capture.mesh = vm.get_object(frame);
    vm.get_struct(frame, &capture.ground, sizeof capture.ground);
    vm.get_struct(frame, &capture.extent, sizeof capture.extent);
    capture.debug = vm.get_bool(frame);
    vm.finish(frame);
    const uint32_t miss = 0;
    if (result) std::memcpy(result, &miss, sizeof miss);
}
} // namespace

TEST(w1_tv0023_ragdoll_caller_traces_before_the_pose_query) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Vm& vm = *f->vm;
    Object* pawn = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "GroundTracePawn");
    Object* cylinder = f->make("Engine.CylinderComponent", pawn, "GroundTraceCylinder");
    Object* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "GroundTraceMesh");
    Object* skeleton = f->make("Engine.SkeletalMesh", nullptr, "GroundTraceSkeleton");
    Object* asset = f->make("Engine.PhysicsAsset", nullptr, "GroundTraceAsset");
    Object* terrain = f->make("Engine.Terrain", nullptr, "GroundTraceTerrain");
    CHECK(pawn && cylinder && mesh && skeleton && asset && terrain);
    if (!pawn || !cylinder || !mesh || !skeleton || !asset || !terrain) return;
    put(pawn, "Location", Vec3{3,7,60});
    put(pawn, "CollisionComponent", cylinder);
    put(pawn, "CylinderComponent", cylinder);
    put(cylinder, "CollisionHeight", 35.f);

    Struct* slot_type = nullptr;
    auto* slot = link(pawn, "NPCAttachmentComponentsArray", 0, &slot_type);
    const auto* mesh_field = member(slot_type, "CurrentAttachmentMeshComponent");
    const auto* index_field = member(slot_type, "CurrentAttachmentMeshComponentIndex");
    const auto* options_field = member(slot_type, "ComponentSkeletalMeshArray");
    CHECK(slot && mesh_field && index_field && options_field);
    if (!slot || !mesh_field || !index_field || !options_field) return;
    std::memcpy(slot + mesh_field->offset, &mesh, sizeof mesh);
    const int32_t first = 0;
    std::memcpy(slot + index_field->offset, &first, sizeof first);
    auto& options = *reinterpret_cast<ScriptArray*>(slot + options_field->offset);
    const auto* inner = prop_inner(options_field);
    Struct* option = prop_struct_type(inner);
    array_resize(options, 1, prop_element_stride(inner));
    auto* data = static_cast<uint8_t*>(options.data);
    std::memcpy(data + member(option, "ComponentSkeletalMesh")->offset, &skeleton, sizeof skeleton);
    std::memcpy(data + member(option, "RagdollPhysicsAsset")->offset, &asset, sizeof asset);

    const char* trace = "Engine.Actor.Trace";
    const char* overlap = "Engine.PhysicsAsset.DetectAABBHitGround";
    const auto native = [&](const char* path) {
        return vm.native_of(static_cast<Function*>(f->lk.find(path, "Function")));
    };
    const auto old_trace = native(trace);
    const auto old_overlap = native(overlap);
    CHECK(old_trace && old_overlap);
    if (!old_trace || !old_overlap) return;
    GroundCallerCapture capture;
    ground_caller = &capture;
    vm.register_native(trace, trace_test_ground);
    vm.register_native(overlap, capture_ground_bounds_call);
    CHECK(world.event(pawn, "DetectRagDollHitGround"));
    CHECK_EQ(capture.traces, 1);
    CHECK_EQ(capture.checks, 0);
    capture.ground_actor = terrain;
    CHECK(world.event(pawn, "DetectRagDollHitGround"));
    vm.register_native(trace, old_trace);
    vm.register_native(overlap, old_overlap);
    ground_caller = nullptr;
    CHECK_EQ(capture.traces, 2);
    CHECK_EQ(capture.checks, 1);
    CHECK_EQ(capture.mask, 8411);
    CHECK(capture.trace_actors);
    CHECK(!capture.debug);
    const auto matches = [](Vec3 actual, Vec3 expected) {
        return actual.x == expected.x && actual.y == expected.y && actual.z == expected.z;
    };
    CHECK(matches(capture.start, {3,7,60}));
    CHECK(matches(capture.end, {3,7,-25}));
    CHECK(matches(capture.trace_extent, {}));
    CHECK(matches(capture.ground, {3,7,0}));
    CHECK(matches(capture.extent, {500,500,5}));
    CHECK(capture.asset == asset);
    CHECK(capture.mesh == mesh);
}

TEST(w1_spawn_instances_body_components_and_their_animation_nodes) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* component_model = alice_export(*f, 41764);
    Object* model = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "ReviewGruntTemplate");
    CHECK(model && component_model);
    if (!model || !component_model) return;
    Object* body = world.new_subobject(component_model->cls, model, component_model);
    Object* light = f->make("Engine.DynamicLightEnvironmentComponent", model, "GruntLight");
    CHECK(body && light);
    if (!body || !light) return;
    put(model, "Mesh", body);
    put(body, "LightEnvironment", light);
    put_bool(body, "bAttached", true);
    add_object(model, "Components", body);
    add_object(model, "Components", light);

    Object* first = world.spawn(model->cls, nullptr, {}, {}, {}, model, nullptr);
    Object* second = world.spawn(model->cls, nullptr, {}, {}, {}, model, nullptr);
    CHECK(first && second);
    if (!first || !second) return;
    Object* first_body = get<Object*>(first, "Mesh");
    Object* second_body = get<Object*>(second, "Mesh");
    CHECK(first_body && second_body && first_body != second_body && first_body != body && second_body != body);
    if (!first_body || !second_body) return;
    CHECK(first_body->outer == first && second_body->outer == second);
    CHECK(get<ScriptArray>(first, "Components").num > 0);
    const auto first_components = get<ScriptArray>(first, "Components");
    auto** items = static_cast<Object**>(first_components.data);
    CHECK(items && std::find(items, items + first_components.num, first_body) != items + first_components.num);
    Object* first_light = get<Object*>(first_body, "LightEnvironment");
    CHECK(first_light && first_light != light && first_light->outer == first);
    put(first_body, "Scale", 0.375f);
    CHECK(get<float>(second_body, "Scale") != 0.375f);
    CHECK(get<float>(body, "Scale") != 0.375f);

    animtree_preload(f->lk);
    AnimTreeRuntime* first_tree = animtree_runtime(world, first_body);
    AnimTreeRuntime* second_tree = animtree_runtime(world, second_body);
    CHECK(first_tree->valid() && second_tree->valid());
    if (!first_tree->valid() || !second_tree->valid()) return;
    CHECK(get<Object*>(first_body, "Animations") != get<Object*>(second_body, "Animations"));
    CHECK(first_tree->nodes().size() > 1 && second_tree->nodes().size() > 1);
    if (first_tree->nodes().size() > 1 && second_tree->nodes().size() > 1)
        CHECK(first_tree->nodes()[1] != second_tree->nodes()[1]);
    // Each runtime collects only its own instanced nodes, never the cooked
    // template's (through ObjectArchetype) or another spawn's.
    auto owned_by = [](Object* node, Object* component) {
        for (Object* o = node; o; o = o->outer)
            if (o == component) return true;
        return false;
    };
    for (Object* node : first_tree->nodes()) CHECK(owned_by(node, first_body));
    for (Object* node : second_tree->nodes()) CHECK(owned_by(node, second_body));

    CHECK(world.destroy(first));
    CHECK_EQ(get<ScriptArray>(first, "Components").num, 0);
    CHECK(get<Object*>(first_body, "Owner") == nullptr);
    CHECK(!get_bool(first_body, "bAttached"));
    CHECK(get_bool(second_body, "bAttached"));
    CHECK(world.destroy(second));
}

TEST(w1_stream_unload_culls_spawned_pawn_controller_and_owned_meshes) {
    Fixture* f = ready();
    if (!f) return;
    Vm vm(f->lk);
    World world(f->lk, vm);
    Class* pawn_class = f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn");
    Class* controller_class = f->lk.find_class("AliceGame.AliceGameKynapseAIController");
    Class* component_class = f->lk.find_class("Engine.SkeletalMeshComponent");
    CHECK(pawn_class && controller_class && component_class);
    if (!pawn_class || !controller_class || !component_class) return;
    Object* model = vm.new_object(pawn_class, nullptr, {});
    Object* mesh_model = vm.new_object(component_class, model, {});
    put(model, "Mesh", mesh_model);
    add_object(model, "Components", mesh_model);
    Object* pawn = world.spawn(pawn_class, nullptr, {}, {}, {}, model, nullptr);
    Object* controller = world.spawn(controller_class, nullptr, {}, {}, {}, nullptr, nullptr);
    CHECK(pawn && controller);
    if (!pawn || !controller) return;
    world.associate_spawned_controller(pawn, controller);
    Object* body = get<Object*>(pawn, "Mesh");
    Object* adornment = world.new_subobject(component_class, pawn, nullptr);
    put(adornment, "ParentAnimComponent", body);
    add_object(pawn, "Components", adornment);
    put_bool(adornment, "bAttached", true);
    const auto removed = world.level_unload_candidates({model, mesh_model});
    CHECK(removed.count(pawn) && removed.count(controller) && removed.count(body) && removed.count(adornment));
    world.remove_level(removed);
    CHECK(!world.is_live(pawn) && !world.is_live(controller));
    CHECK(world.actors().empty());
    CHECK(!get_bool(adornment, "bAttached"));
    CHECK(get<Object*>(adornment, "Owner") == nullptr);
    CHECK(vm.unload_objects(removed).count(adornment));
}

TEST(w1_world_teardown_releases_mesh_runtimes) {
    Fixture* f = ready();
    if (!f) return;
    Object* model = alice_export(*f, 41764);
    CHECK(model);
    if (!model) return;
    Vm vm(f->lk);
    std::optional<World> world(std::in_place, f->lk, vm);
    Object* mesh = world->new_subobject(model->cls, nullptr, model);
    animtree_preload(f->lk);
    auto* runtime = animtree_runtime(*world, mesh);
    CHECK(runtime->valid());
    std::vector<Object*> bound_templates;
    for (Object* node : runtime->nodes())
        if (node->package && get<Object*>(node, "SkelComponent") == mesh)
            bound_templates.push_back(node);
    CHECK(!bound_templates.empty());
    world.reset();
    for (Object* node : bound_templates)
        CHECK(get<Object*>(node, "SkelComponent") == nullptr);
    put<Object*>(mesh, "SkeletalMesh", nullptr);
    world.emplace(f->lk, vm);
    CHECK(!animtree_runtime(*world, mesh)->valid());
}

TEST(w1_second_world_teardown_keeps_live_runtime_assets) {
    Fixture* f = ready();
    if (!f) return;
    Object* model = alice_export(*f, 41764);
    CHECK(model);
    if (!model) return;
    Object* mesh = f->world->new_subobject(model->cls, nullptr, model);
    animtree_preload(f->lk);
    auto* runtime = animtree_runtime(*f->world, mesh);
    CHECK(runtime->valid());
    const SkelMesh* decoded = runtime->mesh();
    CHECK(decoded && !decoded->bones.empty());
    const auto bones = decoded ? decoded->bones.size() : 0;
    {
        Vm vm(f->lk);
        World other(f->lk, vm);
        Object* other_mesh = other.new_subobject(model->cls, nullptr, model);
        CHECK(animtree_runtime(other, other_mesh)->valid());
    }
    // The fixture world still uses the shared decoded mesh and clips.
    CHECK(animtree_runtime(*f->world, mesh) == runtime);
    CHECK(runtime->mesh() == decoded);
    CHECK_EQ(runtime->mesh()->bones.size(), bones);
    runtime->tick(1.0f / 30.0f);
    CHECK(runtime->valid());
    // Unloading the mesh from another world drops its decoded entry, so the
    // fixture world rebuilds instead of keeping a pointer to that entry.
    {
        Vm vm(f->lk);
        World other(f->lk, vm);
        animtree_remove_level(other, {get<Object*>(mesh, "SkeletalMesh")});
    }
    auto* rebuilt = animtree_runtime(*f->world, mesh);
    CHECK(rebuilt->valid());
    CHECK(rebuilt->mesh() && rebuilt->mesh()->bones.size() == bones);
    animtree_reset_component(*f->world, mesh);
}

TEST(w1_other_linker_world_keeps_fixture_animation_cache) {
    Fixture* f = ready();
    if (!f) return;
    Object* model = alice_export(*f, 41764);
    CHECK(model);
    if (!model) return;
    Object* mesh = f->world->new_subobject(model->cls, nullptr, model);
    animtree_preload(f->lk);
    auto* runtime = animtree_runtime(*f->world, mesh);
    CHECK(runtime->valid());
    const SkelMesh* decoded = runtime->mesh();
    {
        // A second linker preloads and dies while the fixture world lives.
        Linker other_lk;
        other_lk.link();
        Vm vm(other_lk);
        World other(other_lk, vm);
        animtree_preload(other_lk);
    }
    CHECK(animtree_runtime(*f->world, mesh) == runtime);
    CHECK(runtime->mesh() == decoded);
    animtree_reset_component(*f->world, mesh);
    auto* rebuilt = animtree_runtime(*f->world, mesh);
    CHECK(rebuilt->valid());
    const size_t bones = decoded ? decoded->bones.size() : 0;
    // A full teardown releases live runtimes instead of leaving them on freed entries.
    animtree_teardown();
    auto* after_teardown = animtree_runtime(*f->world, mesh);
    CHECK(after_teardown->valid());
    CHECK(after_teardown->mesh() && after_teardown->mesh()->bones.size() == bones);
    animtree_preload(f->lk);
    animtree_reset_component(*f->world, mesh);
}

TEST(w1_world_teardown_detaches_cooked_skeletal_attachments) {
    Fixture* f = ready();
    if (!f) return;
    Object* cooked = alice_export(*f, 41764);
    CHECK(cooked && cooked->package && prop(cooked, "AttachedToSkelComponent"));
    if (!cooked || !prop(cooked, "AttachedToSkelComponent")) return;
    const Object* original = get<Object*>(cooked, "AttachedToSkelComponent");
    Vm vm(f->lk);
    Object* spawned_child = nullptr;
    {
        World world(f->lk, vm);
        Object* parent = world.new_subobject(cooked->cls, nullptr, cooked);
        spawned_child = world.new_subobject(cooked->cls, nullptr, cooked);
        world.set_skeletal_attachment(cooked, parent, names().make("WeaponPoint"));
        world.set_skeletal_attachment(spawned_child, parent, names().make("WeaponPoint"));
        CHECK(get<Object*>(cooked, "AttachedToSkelComponent") == parent);
    }
    // The cooked component outlives the world and its spawned parent.
    CHECK(get<Object*>(cooked, "AttachedToSkelComponent") == nullptr);
    CHECK(original == nullptr);
    // A spawned component goes away with its own VM objects.
    CHECK(get<Object*>(spawned_child, "AttachedToSkelComponent") != nullptr);
}

TEST(w1_blade_contact_strips_socket_scale_and_skips_unsupported_victims) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* alice_model = alice_export(*f, 17780);
    Object* blade_model = alice_export(*f, 44472);
    Object* asset = alice_export(*f, 41023);
    CHECK(alice_model && blade_model && asset);
    if (!alice_model || !blade_model || !asset) return;
    const Vec3 origin{40000, 40000, 40000};
    Object* alice = world.spawn(alice_model->cls, nullptr, {}, origin, {}, alice_model, nullptr);
    Object* blade = world.spawn(blade_model->cls, alice, {}, origin, {}, blade_model, nullptr);
    CHECK(alice && blade);
    if (!alice || !blade) return;
    Object* parent = get<Object*>(alice, "Mesh");
    Object* mesh = get<Object*>(blade, "Mesh");
    CHECK(parent && mesh && mesh != get<Object*>(blade_model, "Mesh"));
    if (!parent || !mesh) return;
    animtree_preload(f->lk);
    const Name knife = names().make("knife");
    auto socket = [knife](Property*, uint8_t* at) { std::memcpy(at, &knife, sizeof knife); };
    CHECK(call(world, parent, "AttachComponentToSocket", {{arg_object(mesh), socket}}));
    CHECK(world.skeletal_attachment(mesh).parent == parent);
    CHECK(world.skeletal_attachment(mesh).socket == knife);
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == parent);
    Quat socket_rotation{}, root_rotation{};
    Vec3 socket_location{}, root_location{};
    float socket_scale = 0.f;
    CHECK(animtree_runtime(world, parent)->socket_transform(knife, 0, &socket_location, nullptr,
                                                            &socket_rotation, &socket_scale));
    CHECK_NEAR(socket_scale, 1.25, 1e-5);
    CHECK(animtree_runtime(world, mesh)->bone_transform(names().make("Bone_WP1"), 1,
                                                       &root_location, &root_rotation));
    put(mesh, "Scale", 1.f);
    put(mesh, "Scale3D", Vec3{1.f, 1.f, 1.f});
    put(blade, "DrawScale", 1.f);
    std::vector<MeleeBounds> shapes;
    CHECK(weapon_melee_bounds(world, blade, mesh, asset, shapes, alice));
    CHECK_EQ(shapes.size(), size_t(1));
    if (shapes.size() != 1) return;
    const Quat basis = quat_mul(socket_rotation, root_rotation);
    const Vec3 ux = quat_rotate(basis, {4.442717f, 0, 0});
    const Vec3 uy = quat_rotate(basis, {0, 16.244156f, 0});
    const Vec3 uz = quat_rotate(basis, {0, 0, 30.492199f});
    const auto& box = shapes.front();
    CHECK_NEAR(box.max.x - box.min.x, std::abs(ux.x) + std::abs(uy.x) + std::abs(uz.x), 0.012);
    CHECK_NEAR(box.max.y - box.min.y, std::abs(ux.y) + std::abs(uy.y) + std::abs(uz.y), 0.012);
    CHECK_NEAR(box.max.z - box.min.z, std::abs(ux.z) + std::abs(uy.z) + std::abs(uz.z), 0.012);

    // Both unsupported targets precede a cylinder that overlaps the blade.
    const Vec3 center{(box.min.x + box.max.x) * .5f, (box.min.y + box.max.y) * .5f,
                      (box.min.z + box.max.z) * .5f};
    const Vec3 weapon_offset = get<Vec3>(mesh, "Translation");
    const Vec3 pawn_offset = get<Vec3>(parent, "Translation");
    const Vec3 bone_offset = quat_rotate(socket_rotation,
        {(root_location.x + weapon_offset.x) * socket_scale,
         (root_location.y + weapon_offset.y) * socket_scale,
         (root_location.z + weapon_offset.z) * socket_scale});
    const Vec3 box_offset = quat_rotate(basis, {-0.008269f, -1.900006f, -23.887163f});
    CHECK_NEAR(center.x, socket_location.x + pawn_offset.x + bone_offset.x + box_offset.x, 0.012);
    CHECK_NEAR(center.y, socket_location.y + pawn_offset.y + bone_offset.y + box_offset.y, 0.012);
    CHECK_NEAR(center.z, socket_location.z + pawn_offset.z + bone_offset.z + box_offset.z, 0.012);
    Class* pawn_class = f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn");
    Object* bad_asset = world.spawn(pawn_class, nullptr, {}, center, {}, nullptr, nullptr);
    Object* shapes_only = world.spawn(pawn_class, nullptr, {}, center, {}, nullptr, nullptr);
    Object* valid = world.spawn(pawn_class, nullptr, {}, center, {}, nullptr, nullptr);
    CHECK(bad_asset && shapes_only && valid);
    if (!bad_asset || !shapes_only || !valid) return;
    for (Object* target : {bad_asset, shapes_only, valid}) {
        put_bool(target, "bHidden", false);
        put(target, "Health", int32_t(25));
    }
    put(bad_asset, "PawnDamageCollisionModeFilter", uint8_t(1));
    put(shapes_only, "PawnDamageCollisionModeFilter", uint8_t(2));
    put(valid, "PawnDamageCollisionModeFilter", uint8_t(0));
    put(valid, "AbsKnockBackScale", -1.f);
    put(valid, "AbsKnockBackTotalTime", -1.f);
    Struct* reaction_type = nullptr;
    uint8_t* reaction = link(valid, "TakeDamageAnimArray", 2, &reaction_type);
    CHECK(reaction && reaction_type);
    if (reaction && reaction_type) {
        Property* knockback = member(reaction_type, "bKnockBack");
        bool_set(knockback, reaction + knockback->offset, true);
    }
    put(bad_asset, "CurrentCollisionPhysicsAssetID", int32_t(24));
    Object* bad_mesh = get<Object*>(bad_asset, "Mesh");
    put(bad_mesh, "PhysicsAsset", asset);
    put<Object*>(bad_mesh, "SkeletalMesh", nullptr);
    Object* cylinder = get<Object*>(valid, "CylinderComponent");
    put(cylinder, "CollisionRadius", 20.f);
    put(cylinder, "CollisionHeight", 20.f);
    Object* controller = f->make("Engine.PlayerController", nullptr, "ReviewMeleeInstigator");
    Object* game = f->make("AliceGame.AliceGameInfo", nullptr, "ReviewMeleeGame");
    Object* original_game = world.get_object(world.world_info(), "Game");
    world.set_object(world.world_info(), "Game", game);
    put(alice, "Controller", controller);
    put(blade, "AttackCollisionMode", uint8_t(2));
    put(blade, "SelfCollisionMode", uint8_t(1));
    put(blade, "CurrentDamageStrength", uint8_t(2));
    put(blade, "CurrentKnockBackParamID", int32_t(4));
    static const ConfigDb config{{ConfigFile{"", "AliceWeapon.ini", "AliceWeapon", {
        ConfigSection{"AliceGame.VorpalBlade", {{"KnockBackParameter[4]", "(KnockBackScale=-75,KnockBackTotalTime=0.25)"}}}
    }}}};
    world.set_game_config(config);
    Object* valid_mesh = get<Object*>(valid, "Mesh");
    CHECK(valid_mesh);
    put(blade, "WeaponMeleeRange", 300.f);
    put_bool(blade, "bMeleeWeaponAbility", true);
    put_bool(blade, "bMeleeAttackCollisionTestActive", true);
    // TV-0027 body-contact-prehit: PreAttackHit(victim, 1, false, -1) comes
    // before the contact is registered and before the damage.
    struct PreHit { Object* pawn; int32_t count; bool shield; int32_t index; int32_t rows; int32_t health; };
    std::vector<PreHit> prehits;
    set_pre_attack_hit_observer([&](Object* weapon, Object* pawn, int32_t count, bool shield, int32_t index) {
        if (weapon != blade) return;
        Object* tracker = get<Object*>(blade, "MeleeAttackActorList");
        const int32_t rows = tracker ? get<ScriptArray>(tracker, "AttackPawnList").num : 0;
        prehits.push_back({pawn, count, shield, index, rows, get<int32_t>(pawn, "Health")});
    });
    weapon_melee_tick(world, blade);
    world.set_object(world.world_info(), "Game", original_game);
    CHECK_EQ(prehits.size(), size_t(1));
    if (!prehits.empty()) {
        CHECK(prehits[0].pawn == valid);
        CHECK_EQ(prehits[0].count, 1);
        CHECK(!prehits[0].shield);
        CHECK_EQ(prehits[0].index, -1);
        CHECK_EQ(prehits[0].rows, 0);
        CHECK_EQ(prehits[0].health, 25);
    }
    CHECK(world.notes().count("MeleeAttackPawnCollisionCheck: selected victim asset has no supported live bone bounds"));
    CHECK(world.notes().count("MeleeAttackPawnCollisionCheck: per-bone shapes are not implemented"));
    const auto hits = get<ScriptArray>(get<Object*>(blade, "MeleeAttackActorList"), "AttackPawnList");
    CHECK_EQ(hits.num, 1);
    CHECK_NEAR(get<float>(valid_mesh, "FakeRootMotionScale"), -75.f, 1e-5);
    CHECK_NEAR(get<float>(valid_mesh, "FakeRootMotionTotalTime"), .25f, 1e-5);
    CHECK_EQ(get<uint8_t>(valid_mesh, "FakeRootMotionMode"), 3);
    // TV-0027 rejected-candidate-no-prehit: the repeat gate rejects the same
    // victim before either lane, so there is no PreAttackHit.
    world.set_object(world.world_info(), "Game", game);
    weapon_melee_tick(world, blade);
    world.set_object(world.world_info(), "Game", original_game);
    CHECK_EQ(prehits.size(), size_t(1));
    CHECK_EQ(get<ScriptArray>(get<Object*>(blade, "MeleeAttackActorList"), "AttackPawnList").num, 1);
    set_pre_attack_hit_observer({});
    if (hits.num == 1) {
        put(valid, "AbsKnockBackScale", 14.f);
        put(valid, "AbsKnockBackTotalTime", .75f);
        put_bool(blade, "bNeedMeleeAttackCollisionCheckThisFrame", false);
        auto* tracker = get<Object*>(blade, "MeleeAttackActorList");
        auto* rows = reinterpret_cast<ScriptArray*>(tracker->props + prop(tracker, "AttackPawnList")->offset);
        rows->num = 0;
        world.set_object(world.world_info(), "Game", game);
        weapon_melee_tick(world, blade);
        world.set_object(world.world_info(), "Game", original_game);
        CHECK_NEAR(get<float>(valid_mesh, "FakeRootMotionScale"), 14.f, 1e-5);
        CHECK_NEAR(get<float>(valid_mesh, "FakeRootMotionTotalTime"), .75f, 1e-5);
    }
    CHECK(call(world, parent, "DetachComponent", {{arg_object(mesh)}}));
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == nullptr);
    CHECK(world.skeletal_attachment(mesh).socket.none());
    CHECK(call(world, parent, "AttachComponentToSocket", {{arg_object(mesh), socket}}));
    put(mesh, "Owner", alice);
    put_bool(mesh, "bAttached", true);
    add_object(alice, "Components", mesh);
    CHECK(call(world, alice, "DetachComponent", {{arg_object(mesh)}}));
    CHECK(get<Object*>(mesh, "Owner") == nullptr);
    // AActor::DetachComponent leaves the skeletal attachment (UE3
    // UnScript.cpp:4264); only the mesh's own DetachComponent clears it.
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == parent);
    CHECK(world.skeletal_attachment(mesh).socket == knife);
    CHECK(call(world, parent, "DetachComponent", {{arg_object(mesh)}}));
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == nullptr);
    CHECK(world.skeletal_attachment(mesh).socket.none());
    CHECK(call(world, parent, "AttachComponentToSocket", {{arg_object(mesh), socket}}));
    put(mesh, "Owner", alice);
    add_object(alice, "Components", mesh);
    CHECK(call(world, mesh, "DetachFromAny", {}));
    CHECK(world.skeletal_attachment(mesh).socket.none());
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == nullptr);
    for (Object* actor : {valid, shapes_only, bad_asset, blade, alice}) CHECK(world.destroy(actor));
}

// One code path on host and Vita: the World keeps the skeletal attachment
// record on both builds. Actor.DetachComponent leaves AttachedToSkelComponent,
// so a later DetachFromAny takes the mesh branch and clears the attachment,
// the mesh's Attachments entry and the owner's AllComponents row.
TEST(w1_actor_detach_keeps_skeletal_attachment_for_detach_from_any) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* alice_model = alice_export(*f, 17780);
    Object* blade_model = alice_export(*f, 44472);
    CHECK(alice_model && blade_model);
    if (!alice_model || !blade_model) return;
    const Vec3 origin{42000, 40000, 40000};
    Object* alice = world.spawn(alice_model->cls, nullptr, {}, origin, {}, alice_model, nullptr);
    Object* blade = world.spawn(blade_model->cls, alice, {}, origin, {}, blade_model, nullptr);
    CHECK(alice && blade);
    if (!alice || !blade) return;
    Object* parent = get<Object*>(alice, "Mesh");
    Object* mesh = get<Object*>(blade, "Mesh");
    CHECK(parent && mesh);
    if (!parent || !mesh) return;
    const Name knife = names().make("knife");
    auto socket = [knife](Property*, uint8_t* at) { std::memcpy(at, &knife, sizeof knife); };
    auto listed = [&] {
        const auto attachments = get<ScriptArray>(parent, "Attachments");
        Property* p = prop(parent, "Attachments");
        Struct* entry = static_cast<Struct*>(prop_inner(p)->ref);
        Property* component = entry->find_prop(names().make("Component"));
        const int32_t stride = prop_inner(p)->elem_size;
        int count = 0;
        for (int32_t i = 0; i < attachments.num; ++i) {
            Object* child = nullptr;
            std::memcpy(&child, static_cast<uint8_t*>(attachments.data) + size_t(i) * size_t(stride) +
                                    component->offset, sizeof child);
            count += child == mesh;
        }
        return count;
    };
    CHECK(call(world, parent, "AttachComponentToSocket", {{arg_object(mesh), socket}}));
    put(mesh, "Owner", alice);
    put_bool(mesh, "bAttached", true);
    add_object(alice, "Components", mesh);
    add_object(alice, "AllComponents", mesh);
    CHECK_EQ(listed(), 1);

    CHECK(call(world, alice, "DetachComponent", {{arg_object(mesh)}}));
    CHECK(get<Object*>(mesh, "Owner") == nullptr);
    CHECK(!get_bool(mesh, "bAttached"));
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == parent);
    CHECK(world.skeletal_attachment(mesh).parent == parent);
    CHECK(world.skeletal_attachment(mesh).socket == knife);
    CHECK_EQ(listed(), 1);

    put(mesh, "Owner", alice);
    put_bool(mesh, "bAttached", true);
    CHECK(call(world, mesh, "DetachFromAny", {}));
    CHECK(get<Object*>(mesh, "AttachedToSkelComponent") == nullptr);
    CHECK(world.skeletal_attachment(mesh).parent == nullptr);
    CHECK_EQ(listed(), 0);
    CHECK(get<Object*>(mesh, "Owner") == nullptr);
    CHECK(!get_bool(mesh, "bAttached"));
    for (Object* actor : {blade, alice}) CHECK(world.destroy(actor));
}

TEST(w1_damage_uses_weapon_config_live_multiplier_and_npc_activation_overrides) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* blade = f->make("AliceGame.VorpalBlade", nullptr, "ReviewDamageBlade");
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "ReviewDamageOwner");
    Object* npc = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "ReviewDamageNpc");
    Object* weapon = f->make("AliceGame.NPCWeapon_General_Melee_Blunt1", nullptr, "ReviewDamageNpcWeapon");
    Object* game = f->make("AliceGame.AliceGameInfo", nullptr, "ReviewDamageInfo");
    CHECK(blade && pawn && npc && weapon && game);
    if (!blade || !pawn || !npc || !weapon || !game) return;
    static const ConfigDb config{{ConfigFile{"", "AliceWeapon.ini", "AliceWeapon", {
        ConfigSection{"AliceGame.VorpalBlade", {{"MeleeDamage[0]", "(DamageVelue[0]=5,DamageVelue[1]=7)"},
                                                {"MeleeDamage[1]", "(DamageVelue[0]=11,DamageVelue[1]=13)"}}}
    }}}};
    world.set_game_config(config);
    Object* original_game = world.get_object(world.world_info(), "Game");
    world.set_object(world.world_info(), "Game", game);
    put(game, "GameDifficulty", 2.f);
    put(game, "AliceWeaponDamageMultiplier", std::array<float, 4>{1.f, 1.f, 1.5f, 1.f});
    put(pawn, "IncraseDamagePercent", 250.f);
    put(blade, "WeaponLevel", int32_t(2));
    put(blade, "ComboMaxIndex", int32_t(2));
    int32_t damage = -1;
    for (const auto& sample : {std::pair{uint8_t(0), 16}, std::pair{uint8_t(2), 19},
                               std::pair{uint8_t(3), 16}}) {
        put(blade, "CurrentComboState", sample.first);
        CHECK(weapon_melee_damage(world, blade, pawn, npc, false, &damage));
        CHECK_EQ(damage, sample.second);
    }
    put(blade, "WeaponLevel", int32_t(3));
    put(blade, "MeleeDamage", std::array<int32_t, 6>{6, 8, 1, 1, 1, 1});
    CHECK(weapon_melee_damage(world, blade, pawn, npc, false, &damage));
    CHECK_EQ(damage, 9);
    world.set_melee_activation(blade, {9.f, false, -1});
    CHECK(weapon_melee_damage(world, blade, pawn, npc, false, &damage));
    CHECK_EQ(damage, 13);
    CHECK(call(world, weapon, "SendActiveMeleeAttackMessage", {{[](Property* p, uint8_t* record) {
        Struct* type = prop_struct_type(p);
        const float amount = 8.75f;
        const int32_t override = 3;
        Property* active = member(type, "bNPCWeaponCanAttackOtherNPC");
        bool_set(active, record + active->offset, true);
        std::memcpy(record + member(type, "AttackDamage")->offset, &amount, sizeof amount);
        std::memcpy(record + member(type, "DamageForNPCs")->offset, &override, sizeof override);
    }}}));
    weapon_melee_tick(world, weapon);
    CHECK(weapon_melee_damage(world, weapon, npc, pawn, true, &damage));
    CHECK_EQ(damage, 8);
    CHECK(weapon_melee_damage(world, weapon, npc, npc, true, &damage));
    CHECK_EQ(damage, 3);
    world.set_melee_activation(weapon, {});
    CHECK(!weapon_melee_damage(world, weapon, npc, npc, true, &damage));
    world.set_object(world.world_info(), "Game", original_game);
}

TEST(w1_alice_pawn_state_natives_use_live_bits_and_repeat_air_control_saves) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "CombatStatePawn");
    Object* pc = f->make("AliceGame.AlicePlayerController", nullptr, "CombatStateController");
    CHECK(pawn && pc);
    if (!pawn || !pc) return;
    uint32_t result = 0;
    auto predicate = [&](Object* object, const char* name) {
        CHECK(call(world, object, name, {}, reinterpret_cast<uint8_t*>(&result), sizeof result));
        return result != 0;
    };
    world.set_bool(pawn, "bEndingSpecialMove", true);
    for (uint8_t move : {19, 20, 28, 29}) {
        world.set_byte(pawn, "SpecialMove", move);
        CHECK_EQ(predicate(pawn, "IsDoingRangeBlendSpecialMove"), move >= 20 && move <= 28);
    }
    CHECK(call(world, pawn, "ActivateShieldBlocking", {{arg_bool(true)}}));
    CHECK(predicate(pawn, "IsShieldBlocking"));
    CHECK(call(world, pawn, "ActivateShieldBlocking", {{arg_bool(false)}}));
    CHECK(!predicate(pawn, "IsShieldBlocking"));
    CHECK(call(world, pawn, "EnableTranslateIK", {{arg_bool(true)}}));
    CHECK(world.get_bool(pawn, "bUseTranslateIK"));
    CHECK(call(world, pawn, "EnableTranslateIK", {{arg_bool(false)}}));
    CHECK(!world.get_bool(pawn, "bUseTranslateIK"));
    // TV-0021 air-control-repeated-disable-overwrites-backup.
    world.set_float(pawn, "AirControl", .5f);
    world.set_float(pawn, "OldAirControl", .25f);
    for (const auto& [enable, backup] : {std::pair{false, .5f}, std::pair{false, 0.f}, std::pair{true, 0.f}}) {
        CHECK(call(world, pawn, "EnableAirControl", {{arg_bool(enable)}}));
        CHECK_EQ(world.get_float(pawn, "AirControl"), 0.f);
        CHECK_EQ(world.get_float(pawn, "OldAirControl"), backup);
    }
    world.set_float(pawn, "OldAirControl", .5f);
    CHECK(call(world, pawn, "EnableAirControl", {{arg_bool(true)}}));
    CHECK_EQ(world.get_float(pawn, "AirControl"), .5f);
    CHECK_EQ(world.get_float(pawn, "OldAirControl"), .5f);

    // TV-0021 enable-collision-controller-suppresses-blocking.
    Object* cylinder = f->make("Engine.CylinderComponent", pawn, "CombatStateCylinder");
    CHECK(cylinder);
    if (!cylinder) return;
    put(pawn, "CollisionComponent", cylinder);
    world.set_object(pawn, "Controller", pc);
    world.set_bool(pc, "bCinematicMode", true);
    CHECK(call(world, pawn, "EnableCollision", {{arg_bool(true)}}));
    CHECK_EQ(world.get_byte(pawn, "CollisionType"), 2);
    CHECK_EQ(world.get_byte(pawn, "ReplicatedCollisionType"), 2);
    CHECK(world.get_bool(pawn, "bCollideWorld"));
    CHECK(world.get_bool(cylinder, "BlockActors"));
    CHECK(world.get_bool(cylinder, "BlockRigidBody"));
    world.set_bool(pc, "bCheatFlying", true);
    CHECK(call(world, pawn, "EnableCollision", {{arg_bool(true)}}));
    CHECK_EQ(world.get_byte(pawn, "CollisionType"), 4);
    CHECK(!world.get_bool(pawn, "bCollideWorld"));
    CHECK(world.get_bool(pawn, "bCollideActors"));
    CHECK(world.get_bool(cylinder, "CollideActors"));
    CHECK(!world.get_bool(cylinder, "BlockActors"));
    CHECK(!world.get_bool(cylinder, "BlockRigidBody"));
    put<Object*>(pawn, "CylinderComponent", nullptr);
    CHECK(predicate(pawn, "CanUnShrinking"));
}

TEST(w1_unshrink_uses_live_play_fallback_and_base_floor_threshold) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "UnshrinkPawn");
    Object* pc = f->make("AliceGame.AlicePlayerController", nullptr, "UnshrinkController");
    Object* cheat = f->make("AliceGame.AliceCheatManager", pc, "UnshrinkOffsets");
    Object* cylinder = f->make("Engine.CylinderComponent", pawn, "UnshrinkCylinder");
    Object* base = world.spawn(f->lk.find_class("Engine.Trigger"), nullptr, {}, {900000,0,20}, {}, nullptr, nullptr);
    Object* base_cylinder = f->make("Engine.CylinderComponent", base, "UnshrinkBaseCylinder");
    CHECK(pawn && pc && cheat && cylinder && base && base_cylinder);
    if (!pawn || !pc || !cheat || !cylinder || !base || !base_cylinder) return;

    put(pawn, "CylinderComponent", cylinder);
    world.set_object(pawn, "Controller", pc);
    world.set_object(pawn, "Base", base);
    world.set_object(pc, "CheatManager", cheat);
    world.set_float(cheat, "fUnshrinkBaseOffsetZ", 3.f);
    world.set_vec(pawn, "Location", {900000,0,12});
    world.set_float(pawn, "UnshrinkRadius", 8.f);
    world.set_float(pawn, "UnshrinkHeight", 10.f);
    world.set_float(cylinder, "CollisionHeight", 5.f);
    put(base, "CollisionComponent", base_cylinder);
    world.set_float(base_cylinder, "CollisionHeight", 2.f);
    world.set_float(base_cylinder, "CollisionRadius", 2.f);
    world.set_bool(base, "bCollideActors", true);
    world.set_byte(base, "CollisionType", 2);
    pawn->archetype = base;

    auto verify = [&](bool allowed, float stored_z) {
        uint32_t result = 0;
        CHECK(call(world, pawn, "CanUnShrinking", {}, reinterpret_cast<uint8_t*>(&result), sizeof result));
        CHECK_EQ(result != 0, allowed);
        CHECK_EQ(world.get_vec(pawn, "LastSafeVerifyUnShrinkPoint").z, stored_z);
        CHECK_EQ(world.get_vec(pawn, "Location").z, 12.f);
        CHECK_EQ(world.get_float(cylinder, "CollisionHeight"), 5.f);
    };
    Object* info = world.world_info();
    const bool saved_play = world.get_bool(info, "bBegunPlay");
    Object* cdo = pawn->cls->cdo;
    Object* original_cylinder = get<Object*>(cdo, "CylinderComponent");
    put<Object*>(cdo, "CylinderComponent", nullptr);
    world.set_bool(info, "bBegunPlay", true);
    world.set_vec(pawn, "LastSafeVerifyUnShrinkPoint", {1,2,3});
    verify(true, 3.f);
    put(cdo, "CylinderComponent", original_cylinder);

    world.set_bool(info, "bBegunPlay", false);
    world.set_vec(pawn, "Floor", {0,0,.79f});
    verify(false, 0.f);
    world.set_byte(pawn, "Physics", 15);
    verify(true, 0.f);
    world.set_vec(pawn, "Floor", {0,0,.8f});
    verify(true, 20.f);
    world.set_bool(info, "bBegunPlay", saved_play);
    world.remove_level({base, base_cylinder});
    CHECK(std::find(world.actors().begin(), world.actors().end(), base) == world.actors().end());
}

TEST(w1_attack_target_uses_the_selected_lane_and_compatible_primary) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "LanePawn");
    Object* pc = f->make("AliceGame.AlicePlayerController", nullptr, "LaneController");
    Object* grunt = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "LaneGrunt");
    Object* alternate = f->make("Engine.Actor", nullptr, "LaneAlternate");
    Object* other = f->make("Engine.Actor", nullptr, "LaneOther");
    CHECK(pawn && pc && grunt && alternate && other);
    if (!pawn || !pc || !grunt || !alternate || !other) return;
    auto target = [&] {
        Object* result = nullptr;
        CHECK(call(world, pawn, "GetCurrentAttackTargetActor", {}, reinterpret_cast<uint8_t*>(&result), sizeof result));
        return result;
    };
    CHECK(target() == nullptr);
    world.set_object(pawn, "Controller", pc);
    world.set_object(pc, "TargetingActor", grunt);
    world.set_object(pc, "PreTargetingActor", other);
    auto store_lane = [&](const char* name, Object* value) {
        const Property* record = prop(pc, name);
        Property* field = member(record ? prop_struct_type(record) : nullptr, "Pawn");
        CHECK(record && field);
        if (field) std::memcpy(pc->props + record->offset + field->offset, &value, sizeof value);
    };
    store_lane("TargetNPCSocket", alternate);
    store_lane("PreTargetNPCSocket", grunt);
    world.set_bool(pc, "bTargetingModeActive", false);
    CHECK(target() == other);
    world.set_bool(pc, "bTargetingModeActive", true);
    CHECK(target() == alternate);
    store_lane("TargetNPCSocket", nullptr);
    CHECK(target() == grunt);
    world.set_object(pc, "TargetingActor", nullptr);
    CHECK(target() == nullptr);
    world.set_object(pc, "PreTargetingActor", grunt);
    store_lane("PreTargetNPCSocket", alternate);
    world.set_bool(pc, "bTargetingModeActive", false);
    CHECK(target() == alternate);
    world.set_object(pawn, "Controller", f->make("Engine.PlayerController", nullptr, "NonAliceController"));
    CHECK(target() == nullptr);
}

TEST(w1_player_camera_native_math_and_track_keep_script_visible_outputs) {
    Fixture* f = ready();
    if (!f) return;
    register_ability_camera_natives(*f->vm);
    World& world = *f->world;
    Object* camera = f->make("AliceGame.AlicePlayerCamera", nullptr, "CombatTestCamera");
    Object* pc = f->make("AliceGame.AlicePlayerController", nullptr, "CameraTestController");
    CHECK(camera && pc);
    if (!camera || !pc) return;
    auto bytes = [](const auto& value) {
        return [value](Property*, uint8_t* at) { std::memcpy(at, &value, sizeof value); };
    };
    using Matrix = std::array<float, 16>;
    Matrix view{};
    CHECK(call(world, camera, "CalcViewMatrix", {{bytes(Rot3{}), arg_vec({10,20,30})}},
               reinterpret_cast<uint8_t*>(view.data()), sizeof view));
    CHECK((view == Matrix{0,0,1,0, 1,0,0,0, 0,1,0,0, -20,-30,-10,1}));
    CHECK(call(world, camera, "CalcViewMatrix", {{bytes(Rot3{0,16384,16384}), arg_vec({10,20,30})}},
               reinterpret_cast<uint8_t*>(view.data()), sizeof view));
    const Matrix inverse{0,-1,0,0, 0,0,1,0, -1,0,0,0, 30,10,-20,1};
    for (size_t i = 0; i < view.size(); ++i) CHECK_NEAR(view[i], inverse[i], 1e-4);
    Matrix wrapped{};
    CHECK(call(world, camera, "CalcViewMatrix", {{bytes(Rot3{0,INT32_MAX,16387}), arg_vec({10,20,30})}},
               reinterpret_cast<uint8_t*>(view.data()), sizeof view));
    CHECK(call(world, camera, "CalcViewMatrix", {{bytes(Rot3{0,65532,16384}), arg_vec({10,20,30})}},
               reinterpret_cast<uint8_t*>(wrapped.data()), sizeof wrapped));
    CHECK(view == wrapped);
    const Matrix perspective{1,0,0,0, 0,1,0,0, 0,0,1,1, 0,0,0,0};
    put(camera, "PerspectiveMatrix", perspective);
    Matrix cached{};
    CHECK(call(world, camera, "GetPerspectiveMatrix", {}, reinterpret_cast<uint8_t*>(cached.data()), sizeof cached));
    CHECK(cached == perspective);
    world.set_float(camera, "ClipX", 120.f);
    world.set_float(camera, "ClipY", 80.f);
    std::array<float, 4> plane{};
    CHECK(call(world, camera, "ProjectWithMatrix", {{bytes(perspective), arg_vec({2,-3,-2})}},
               reinterpret_cast<uint8_t*>(plane.data()), sizeof plane));
    CHECK((plane == std::array<float,4>{-60,60,1,-2}));
    const Matrix negative_w{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,-2};
    world.set_float(camera, "ClipX", 640.f);
    world.set_float(camera, "ClipY", 480.f);
    CHECK(call(world, camera, "ProjectWithMatrix", {{bytes(negative_w), arg_vec({2,4,8})}},
               reinterpret_cast<uint8_t*>(plane.data()), sizeof plane));
    CHECK((plane == std::array<float,4>{-320,-480,-4,-2}));
    CHECK(call(world, camera, "ProjectWithMatrix", {{bytes(perspective), arg_vec({2,-3,0})}},
               reinterpret_cast<uint8_t*>(plane.data()), sizeof plane));
    CHECK(std::isinf(plane[0]) && plane[0] > 0);
    CHECK(std::isinf(plane[1]) && plane[1] < 0);
    CHECK(std::isnan(plane[2]));
    CHECK_EQ(plane[3], 0.f);

    const Property* track = prop(camera, "CameraTrackInst");
    Struct* track_type = track ? prop_struct_type(track) : nullptr;
    Property* keys = member(track_type, "KeyArray");
    CHECK(keys);
    if (!keys) return;
    auto* array = reinterpret_cast<ScriptArray*>(camera->props + track->offset + keys->offset);
    Property* inner = prop_inner(keys);
    Struct* row = prop_struct_type(inner);
    auto sample = [&](float time, bool want, Vec3 point, Rot3 rotation) {
        uint32_t got = 0;
        CHECK(call(world, camera, "GetPositionOnCameraTrack", {{arg_float(time), arg_vec({9,9,9}), bytes(Rot3{9,9,9})}},
            reinterpret_cast<uint8_t*>(&got), sizeof got, [&](Function* fn, const uint8_t* parms) {
                Vec3 pos{}; Rot3 rot{};
                std::memcpy(&pos, parms + member(fn, "OutPosition")->offset, sizeof pos);
                std::memcpy(&rot, parms + member(fn, "OutRotation")->offset, sizeof rot);
                CHECK_EQ(pos.x, point.x); CHECK_EQ(pos.y, point.y); CHECK_EQ(pos.z, point.z);
                CHECK_EQ(rot.pitch, rotation.pitch); CHECK_EQ(rot.yaw, rotation.yaw); CHECK_EQ(rot.roll, rotation.roll);
            }));
        CHECK_EQ(got != 0, want);
    };
    sample(0.f, false, {9,9,9}, {9,9,9});
    array_resize(*array, 2, prop_element_stride(inner));
    for (int i = 0; i < 2; ++i) {
        auto* entry = static_cast<uint8_t*>(array->data) + i * prop_element_stride(inner);
        auto write = [&](const char* field, auto value) {
            if (Property* p = member(row, field)) std::memcpy(entry + p->offset, &value, sizeof value);
        };
        write("ElapsedTime", 4.f);
        write("KeyTime", 2.f);
        write("PrevPos", i == 0 ? Vec3{1,1,1} : Vec3{});
        write("CurrentPos", i == 0 ? Vec3{1,1,1} : Vec3{10,20,30});
        write("PrevRot", i == 0 ? Rot3{} : Rot3{65530,10,0});
        write("CurrentRot", i == 0 ? Rot3{} : Rot3{6,65526,0});
    }
    sample(1.f, true, {1,1,1}, {});
    sample(5.f, true, {5,10,15}, {65536,0,0});
    const float zero = 0.f;
    auto* last = static_cast<uint8_t*>(array->data) + prop_element_stride(inner);
    std::memcpy(last + member(row, "KeyTime")->offset, &zero, sizeof zero);
    sample(4.f, true, {10,20,30}, {65542,-10,0});
    float elapsed = 0.f;
    CHECK(call(world, camera, "GetCameraTrackElapsedTime", {{arg_float(2.f)}},
               reinterpret_cast<uint8_t*>(&elapsed), sizeof elapsed));
    CHECK_EQ(elapsed, 2.f);
    CHECK(call(world, camera, "GetCameraTrackElapsedTime", {{arg_float(-.5f)}},
               reinterpret_cast<uint8_t*>(&elapsed), sizeof elapsed));
    CHECK_EQ(elapsed, 1.5f);
    CHECK(call(world, pc, "DoCrossHairLineCheck", {{arg_vec({999999,0,0}), arg_vec({999999,1,0})}}));
    CHECK(world.get_object(pc, "AimingReticuleTarget") == nullptr);
    CHECK_EQ(world.get_vec(pc, "CrossHairLocation").y, 1.f);
}

TEST(w1_crosshair_orders_baked_and_live_hits_after_input_pawn_projection) {
    Fixture* f = ready();
    if (!f) return;
    register_ability_camera_natives(*f->vm);
    World& world = *f->world;
    Object* pc = f->make("AliceGame.AlicePlayerController", nullptr, "TraceController");
    Object* input_pawn = f->make("AliceGame.AlicePawn", nullptr, "TraceInputPawn");
    Object* base_pawn = f->make("Engine.Pawn", nullptr, "TraceControllerPawn");
    Object* baked_target = f->make("AliceGame.AliceGameDoomGeneralPawn", nullptr, "TraceBakedTarget");
    Object* unrelated = f->make("Engine.Actor", nullptr, "TraceUnrelated");
    Object* obstruction = f->make("Engine.InterpActor", nullptr, "TraceObstruction");
    Object* live_target = world.spawn(f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn"),
                                      nullptr, {}, {8,0,0}, {}, nullptr, nullptr);
    CHECK(pc && input_pawn && base_pawn && baked_target && unrelated && obstruction && live_target);
    if (!pc || !input_pawn || !base_pawn || !baked_target || !unrelated || !obstruction || !live_target) return;
    Object* cylinder = f->make("Engine.CylinderComponent", live_target, "TraceCylinder");
    CHECK(cylinder);
    if (!cylinder) return;
    world.set_float(cylinder, "CollisionRadius", 1.f);
    world.set_float(cylinder, "CollisionHeight", 2.f);
    put(live_target, "CollisionComponent", cylinder);
    for (auto* object : {baked_target, unrelated, obstruction, live_target})
        world.set_bool(object, "bCollideActors", true);
    world.set_vec(input_pawn, "Location", {4,3,0});
    world.set_vec(base_pawn, "Location", {8,0,0});
    world.set_object(pc, "MyAlicePawn", input_pawn);
    world.set_object(pc, "Pawn", base_pawn);
    world.set_object(pc, "TargetingActor", live_target);

    GeometryCollisionWorld collision;
    collision.geometry.add_box({3,0,0}, {.25f,1,1}, baked_target);
    collision.geometry.add_box({5,0,0}, {.25f,1,1}, unrelated);
    collision.geometry.add_box({6,0,0}, {.25f,1,1}, obstruction);
    collision.geometry.finalize();
    auto* previous = collision_world();
    set_collision_world(&collision);
    auto check = [&](Object* want, float x) {
        CHECK(call(world, pc, "DoCrossHairLineCheck", {{arg_vec({0,0,0}), arg_vec({10,0,0})}}));
        CHECK(world.get_object(pc, "AimingReticuleTarget") == want);
        CHECK_NEAR(world.get_vec(pc, "AimingReticuleLocation").x, x, 1e-5);
        CHECK_EQ(world.get_vec(pc, "CrossHairLocation").x, 10.f);
        CHECK(world.get_object(pc, "TargetingActor") == live_target);
    };
    check(nullptr, 0.f);
    world.set_bool(obstruction, "bCollideActors", false);
    check(live_target, 7.f);
    world.set_object(pc, "MyAlicePawn", nullptr);
    check(baked_target, 2.75f);
    set_collision_world(previous);
    CHECK(world.destroy(live_target));
}

TEST(w1_alice_key_natives_read_full_names_and_keep_signed_index_rules) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* engine = f->make("AliceGame.AliceGameEngine", nullptr, "KeyNativeFixture");
    CHECK(engine);
    if (!engine) return;
    Property* table = prop(engine, "AliceKeys");
    CHECK(table && table->array_dim == 66);
    if (!table || table->array_dim != 66) return;
    const Name key = names().make("TestBoundKey_42");
    std::memcpy(engine->props + table->offset + 35 * table->elem_size, &key, sizeof key);
    auto arg_byte = [](uint8_t value) {
        return [value](Property*, uint8_t* dst) { *dst = value; };
    };
    Name bound{};
    CHECK(call(world, engine, "GetAliceKeys", {{arg_byte(1), arg_byte(2)}},
               reinterpret_cast<uint8_t*>(&bound), sizeof bound));
    CHECK(bound == key);
    for (const int index : {0, 32, 33, 65, -34, 66}) {
        uint32_t valid = 0;
        CHECK(call(world, engine, "GetAliceKeyIndex", {{arg_int(index), arg_byte(17), arg_byte(19)}},
            reinterpret_cast<uint8_t*>(&valid), sizeof valid, [&](Function* fn, const uint8_t* parms) {
                CHECK_EQ(parms[member(fn, "nKeyType")->offset], index < 66 ? uint8_t(index / 33) : 17);
                CHECK_EQ(parms[member(fn, "nKeyGroup")->offset], index < 66 ? uint8_t(index % 33) : 19);
            }));
        CHECK_EQ(valid != 0, index < 66);
    }
}

TEST(w1_alice_skeletal_materials_keep_override_or_restore_authored_slots) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AliceGamePawn", nullptr, "MaterialPawn");
    Object* component = f->make("Engine.SkeletalMeshComponent", pawn, "MaterialComponent");
    Object* mesh = f->make("Engine.SkeletalMesh", nullptr, "MaterialMesh");
    Object* user = f->make("Engine.Material", nullptr, "OverrideMaterial");
    Object* authored = f->make("Engine.Material", nullptr, "AuthoredMaterial");
    CHECK(pawn && component && mesh && user && authored);
    if (!pawn || !component || !mesh || !user || !authored) return;
    add_object(pawn, "Components", component);
    world.set_object(component, "SkeletalMesh", mesh);
    add_object(component, "Materials", user);
    add_object(mesh, "Materials", authored);
    const auto first = [&](const char* field) {
        const auto array = get<ScriptArray>(component, field);
        return array.num > 0 ? static_cast<Object**>(array.data)[0] : nullptr;
    };
    CHECK(call(world, pawn, "AutoSetMaterialsForAllSkelComponents", {{arg_bool(false)}}));
    CHECK(first("Materials") == user);
    CHECK(first("OriginalMaterials") == user);
    CHECK(call(world, pawn, "AutoSetMaterialsForAllSkelComponents", {{arg_bool(true)}}));
    CHECK(first("Materials") == authored);
    CHECK(first("OriginalMaterials") == authored);
    world.set_object(component, "SkeletalMesh", nullptr);
    CHECK(call(world, pawn, "AutoSetMaterialsForAllSkelComponents", {{arg_bool(true)}}));
    CHECK(first("Materials") == authored);
    CHECK(first("OriginalMaterials") == nullptr);
}

TEST(w1_dress_native_rejects_an_active_request_before_changing_pending_type) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "LoadingDressPawn");
    CHECK(pawn);
    if (!pawn) return;
    world.set_byte(pawn, "AliceDressLoadStep", 1);
    world.set_byte(pawn, "PendingWonderlandDress", 4);
    int32_t status = 0;
    CHECK(call(world, pawn, "LoadWonderlandDressPackage", {{arg_int(2), arg_bool(true), arg_object(nullptr)}},
               reinterpret_cast<uint8_t*>(&status), sizeof status));
    CHECK_EQ(status, -1);
    CHECK_EQ(world.get_byte(pawn, "PendingWonderlandDress"), 4);
    CHECK_EQ(world.get_byte(pawn, "AliceDressLoadStep"), 1);
}

// --- TV-0025 · W1 grunt visibility and detach notifies -----------------------
namespace {

// Resizes a struct array property and zeroes its rows. Returns the row stride.
uint8_t* struct_rows(Object* o, const char* name, int32_t count, const Struct** type) {
    Property* p = prop(o, name);
    Property* inner = p ? prop_inner(p) : nullptr;
    if (!inner || inner->pk != PropKind::Struct) return nullptr;
    auto& items = *reinterpret_cast<ScriptArray*>(o->props + p->offset);
    const int32_t stride = prop_element_stride(inner);
    array_resize(items, count, stride);
    if (count > 0) std::memset(items.data, 0, size_t(count) * size_t(stride));
    *type = prop_struct_type(inner);
    return static_cast<uint8_t*>(items.data);
}

void put_row_object(Object* o, const char* name, int32_t index, const char* field, Object* value) {
    Property* p = prop(o, name);
    Property* inner = prop_inner(p);
    const Property* f = prop_struct_type(inner)->find_prop(names().make(field));
    auto& items = *reinterpret_cast<ScriptArray*>(o->props + p->offset);
    std::memcpy(static_cast<uint8_t*>(items.data) + size_t(index) * prop_element_stride(inner) + f->offset,
                &value, sizeof value);
}

Object* row_object(Object* o, const char* name, int32_t index, const char* field) {
    Property* p = prop(o, name);
    Property* inner = prop_inner(p);
    const Struct* type = prop_struct_type(inner);
    auto& items = *reinterpret_cast<ScriptArray*>(o->props + p->offset);
    Object* value = nullptr;
    std::memcpy(&value, static_cast<uint8_t*>(items.data) + size_t(index) * prop_element_stride(inner) +
                type->find_prop(names().make(field))->offset, sizeof value);
    return value;
}

struct GruntRig {
    Object* pawn = nullptr;
    std::vector<Object*> attached;
};

// A live grunt with live attached actors. `independent[i]` and
// `requested[i]` seed each actor's bHideIndependent and bHiddenBackup, and
// each actor's bHidden starts at the dependent effective value.
GruntRig grunt_rig(Fixture& f, bool pawn_hidden, std::vector<bool> independent, std::vector<bool> requested,
                   std::vector<bool> effective) {
    World& world = *f.world;
    GruntRig rig;
    rig.pawn = world.spawn(f.lk.find_class("AliceGame.AliceGameDoomGeneralPawn"), nullptr, {}, {}, {}, nullptr, nullptr);
    if (!rig.pawn) return rig;
    put_bool(rig.pawn, "bHidden", pawn_hidden);
    const Struct* type = nullptr;
    struct_rows(rig.pawn, "NPCAttachedActors", int32_t(independent.size()), &type);
    for (size_t i = 0; i < independent.size(); ++i) {
        Object* actor = world.spawn(f.lk.find_class("AliceGame.AliceGameNPCAttachedActor"), nullptr, {}, {}, {},
                                    nullptr, nullptr);
        put_bool(actor, "bHideIndependent", independent[i]);
        put_bool(actor, "bHiddenBackup", requested[i]);
        put_bool(actor, "bHidden", effective[i]);
        put_row_object(rig.pawn, "NPCAttachedActors", int32_t(i), "AttachedActor", actor);
        rig.attached.push_back(actor);
    }
    for (Object* o : rig.attached) put_bool(o, "bNetDirty", false);
    put_bool(rig.pawn, "bNetDirty", false);
    return rig;
}

void destroy_rig(World& world, GruntRig& rig) {
    for (Object* o : rig.attached) world.destroy(o);
    if (rig.pawn) world.destroy(rig.pawn);
}

}  // namespace

TEST(w1_tv0025_spawn_clip_unhides_pawn_and_keeps_independent_oil) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, true, {true, false}, {false, true}, {false, true});
    Object* notify = f->make("AliceGame.AliceAnimNotify_HidePawn", nullptr, "TvSpawnUnhide");
    CHECK(rig.pawn && notify);
    if (!rig.pawn || !notify) return;
    put_bool(notify, "bHidePawn", false);
    world.set_byte(rig.pawn, "Physics", 0);
    world.set_byte(rig.pawn, "CollisionType", 1);
    CHECK(npc_native_notify(world, rig.pawn, notify));
    CHECK(!get_bool(rig.pawn, "bHidden"));
    CHECK_EQ(world.get_byte(rig.pawn, "Physics"), 0);
    CHECK_EQ(world.get_byte(rig.pawn, "CollisionType"), 1);
    CHECK(!get_bool(rig.attached[0], "bHidden"));
    CHECK(get_bool(rig.attached[1], "bHidden"));
    CHECK(get_bool(rig.pawn, "bNetDirty"));
    CHECK(!get_bool(rig.attached[0], "bNetDirty") && !get_bool(rig.attached[1], "bNetDirty"));
    destroy_rig(world, rig);
}

TEST(w1_tv0025_death_default_hides_only_dependent_attachments) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {true, false}, {false, false}, {false, false});
    Object* notify = f->make("AliceGame.AliceAnimNotify_HidePawn", nullptr, "TvDeathHide");
    CHECK(rig.pawn && notify);
    if (!rig.pawn || !notify) return;
    CHECK(get_bool(notify, "bHidePawn"));  // AliceGame export 243 default.
    world.set_byte(rig.pawn, "Physics", 1);
    CHECK(npc_native_notify(world, rig.pawn, notify));
    CHECK(get_bool(rig.pawn, "bHidden"));
    CHECK_EQ(world.get_byte(rig.pawn, "Physics"), 1);
    CHECK(!get_bool(rig.attached[0], "bHidden"));
    CHECK(get_bool(rig.attached[1], "bHidden"));
    CHECK(get_bool(rig.pawn, "bNetDirty") && get_bool(rig.attached[1], "bNetDirty"));
    CHECK(!get_bool(rig.attached[0], "bNetDirty"));
    destroy_rig(world, rig);
}

TEST(w1_tv0025_hide_notify_missing_owner) {
    Fixture* f = ready();
    if (!f) return;
    Object* notify = f->make("AliceGame.AliceAnimNotify_HidePawn", nullptr, "TvNoOwner");
    CHECK(notify);
    if (!notify) return;
    put_bool(notify, "bHidePawn", false);
    CHECK(npc_native_notify(*f->world, nullptr, notify));
}

TEST(w1_tv0025_spawn_oil_hide_is_independent_of_pawn) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {true}, {false}, {false});
    Object* notify = f->make("AliceGame.AliceAnimNotify_SetHideNPCAttachActor", nullptr, "TvOilHide");
    CHECK(rig.pawn && notify);
    if (!rig.pawn || !notify) return;
    put(notify, "ActorIndex", int32_t(0));
    CHECK(get_bool(notify, "bHide"));  // AliceGame CDO 287 default.
    put_bool(rig.attached[0], "bIsAwake", true);
    CHECK(npc_native_notify(world, rig.pawn, notify));
    CHECK(get_bool(rig.attached[0], "bHiddenBackup"));
    CHECK(get_bool(rig.attached[0], "bHidden"));
    CHECK(get_bool(rig.attached[0], "bIsAwake"));
    CHECK(!get_bool(rig.pawn, "bHidden"));
    CHECK(get_bool(rig.attached[0], "bNetDirty"));
    destroy_rig(world, rig);
}

TEST(w1_tv0025_dependent_attachment_remembers_unhide_while_pawn_hidden) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, true, {false}, {true}, {true});
    Object* notify = f->make("AliceGame.AliceAnimNotify_SetHideNPCAttachActor", nullptr, "TvRemember");
    CHECK(rig.pawn && notify);
    if (!rig.pawn || !notify) return;
    put(notify, "ActorIndex", int32_t(0));
    put_bool(notify, "bHide", false);
    CHECK(npc_native_notify(world, rig.pawn, notify));
    CHECK(!get_bool(rig.attached[0], "bHiddenBackup"));
    CHECK(get_bool(rig.attached[0], "bHidden"));
    CHECK(!get_bool(rig.attached[0], "bNetDirty"));
    npc_set_pawn_hidden(world, rig.pawn, false);
    CHECK(!get_bool(rig.attached[0], "bHidden"));
    destroy_rig(world, rig);
}

TEST(w1_tv0025_attached_hide_without_live_actor) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    Object* notify = f->make("AliceGame.AliceAnimNotify_SetHideNPCAttachActor", nullptr, "TvNoActor");
    CHECK(rig.pawn && notify);
    if (!rig.pawn || !notify) return;
    const Struct* type = nullptr;
    CHECK(struct_rows(rig.pawn, "NPCAttachedActors", 1, &type) != nullptr);  // one null entry
    const size_t actors = world.actors().size();
    for (int32_t index : {-1, 0, 1}) {
        put(notify, "ActorIndex", index);
        CHECK(npc_native_notify(world, rig.pawn, notify));
        CHECK(!npc_set_attached_hidden(world, rig.pawn, index, true));
    }
    CHECK_EQ(world.actors().size(), actors);
    CHECK(!get_bool(rig.pawn, "bNetDirty"));
    destroy_rig(world, rig);
}

TEST(w1_tv0025_death_detach_transfers_live_mesh) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    Class* mesh_class = f->lk.find_class("Engine.SkeletalMeshComponent");
    Object* drop = world.spawn(f->lk.find_class("AliceGame.AliceGameDropActor"), nullptr, {}, {}, {}, nullptr, nullptr);
    CHECK(rig.pawn && mesh_class && drop);
    if (!rig.pawn || !mesh_class || !drop) return;
    Object* meshes[3];
    const Struct* type = nullptr;
    struct_rows(rig.pawn, "NPCAttachmentComponentsArray", 3, &type);
    for (int i = 0; i < 3; ++i) {
        meshes[i] = f->vm->new_object(mesh_class, rig.pawn, Name{});
        put_row_object(rig.pawn, "NPCAttachmentComponentsArray", i, "CurrentAttachmentMeshComponent", meshes[i]);
        add_object(rig.pawn, "Components", meshes[i]);
        world.set_object(meshes[i], "Owner", rig.pawn);
    }
    world.set_byte(rig.pawn, "Physics", 1);
    CHECK(npc_unattach_component(world, rig.pawn, 1, drop));
    CHECK(row_object(rig.pawn, "NPCAttachmentComponentsArray", 1, "CurrentAttachmentMeshComponent") == nullptr);
    CHECK(row_object(rig.pawn, "NPCAttachmentComponentsArray", 1, "CurrentDropActor") == drop);
    CHECK(get<Object*>(drop, "SkelComp") == meshes[1]);
    CHECK(world.get_object(meshes[1], "Owner") == drop);
    CHECK(row_object(rig.pawn, "NPCAttachmentComponentsArray", 2, "CurrentAttachmentMeshComponent") == meshes[2]);
    CHECK_EQ(world.get_byte(rig.pawn, "Physics"), 1);
    struct_rows(rig.pawn, "NPCAttachmentComponentsArray", 0, &type);
    world.destroy(drop);
    destroy_rig(world, rig);
}

TEST(w1_tv0025_detach_invalid_or_empty_slots) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    Class* mesh_class = f->lk.find_class("Engine.SkeletalMeshComponent");
    Object* notify = f->make("AliceGame.AliceAnimNotify_UnattachNPCComponent", nullptr, "TvDetachInvalid");
    CHECK(rig.pawn && mesh_class && notify);
    if (!rig.pawn || !mesh_class || !notify) return;
    const Struct* type = nullptr;
    struct_rows(rig.pawn, "NPCAttachmentComponentsArray", 3, &type);
    Object* body = f->vm->new_object(mesh_class, rig.pawn, Name{});
    Object* part2 = f->vm->new_object(mesh_class, rig.pawn, Name{});
    put_row_object(rig.pawn, "NPCAttachmentComponentsArray", 0, "CurrentAttachmentMeshComponent", body);
    put_row_object(rig.pawn, "NPCAttachmentComponentsArray", 2, "CurrentAttachmentMeshComponent", part2);
    const size_t actors = world.actors().size();
    for (int32_t index : {-1, 3, 1}) {
        put(notify, "ComponentIndex", index);
        CHECK(npc_native_notify(world, rig.pawn, notify));
    }
    CHECK_EQ(world.actors().size(), actors);
    CHECK(row_object(rig.pawn, "NPCAttachmentComponentsArray", 0, "CurrentAttachmentMeshComponent") == body);
    CHECK(row_object(rig.pawn, "NPCAttachmentComponentsArray", 1, "CurrentDropActor") == nullptr);
    CHECK(row_object(rig.pawn, "NPCAttachmentComponentsArray", 2, "CurrentAttachmentMeshComponent") == part2);
    struct_rows(rig.pawn, "NPCAttachmentComponentsArray", 0, &type);
    destroy_rig(world, rig);
}

// TV-0025 bad-actor-bad-config-and-missing-node-advance: every skip path
// leaves the attached actor's animation alone and spawns nothing.
TEST(w1_tv0025_attached_anim_skips_without_spawning) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {true}, {false}, {false});
    CHECK(rig.pawn && rig.attached.size() == 1);
    if (!rig.pawn || rig.attached.size() != 1) return;
    const Struct* type = nullptr;
    CHECK(struct_rows(rig.attached[0], "AnimationParaConfigs", 4, &type) != nullptr);
    const size_t actors = world.actors().size();
    CHECK(npc_play_attached_anim(world, rig.pawn, -1, 0) == AttachedAnim::NoActor);
    CHECK(npc_play_attached_anim(world, rig.pawn, 1, 0) == AttachedAnim::NoActor);
    CHECK(npc_play_attached_anim(world, rig.pawn, 0, -1) == AttachedAnim::BadIndex);
    CHECK(npc_play_attached_anim(world, rig.pawn, 0, 4) == AttachedAnim::BadIndex);
    CHECK(npc_play_attached_anim(world, rig.pawn, 0, 0) == AttachedAnim::NoNode);  // no cached node
    Object* dead = rig.attached[0];
    world.destroy(dead);
    CHECK(npc_play_attached_anim(world, rig.pawn, 0, 0) == AttachedAnim::NoActor);
    CHECK(world.actors().size() <= actors);
    rig.attached.clear();
    destroy_rig(world, rig);
}

// --- TV-0025-wave2 receivers ------------------------------------------------
TEST(w1_tv0025_strikeback_effect_flags_pack_and_clear) {
    const uint32_t node = 0x80000000u | 1u << 29 | 1u << 27 | 1u << 25;
    CHECK_EQ(no_damage_effect_word(0x80000005u, node), 0xDC000005u);
    CHECK_EQ(no_damage_effect_word(0xDC000005u, 0u), 0x80000005u);
}

// TV-0027 opcode-19-single-source-bits and the pawn side of
// authored-opcode-19-instances: the repack reads node bits 29, 28, 27, 27, 25
// (never 30 or 26) into pawn bits 30..26 and keeps the unrelated pawn bits.
TEST(w1_tv0027_opcode_19_reads_the_retail_source_bits) {
    const uint32_t prior = 0x7C000402u;
    const uint32_t nodes[] = {0xC0000000u, 0xA0000000u, 0x90000000u, 0x88000000u, 0x84000000u, 0x82000000u};
    const uint32_t policy[] = {0x00000000u, 0x40000000u, 0x20000000u, 0x18000000u, 0x00000000u, 0x04000000u};
    for (int i = 0; i < 6; ++i) {
        const uint32_t word = no_damage_effect_word(prior, nodes[i]);
        CHECK_EQ(word & 0x7C000000u, policy[i]);
        CHECK_EQ(word & ~0x7C000000u, 0x00000402u);
    }
    CHECK_EQ(no_damage_effect_word(prior, 0xFC000000u), 0x78000402u);  // node 2261
    CHECK_EQ(no_damage_effect_word(prior, 0x7C000000u), 0x00000402u);  // node 2262
}

// Action 19 through the pawn adapter on the retail word layouts: the node's
// Block flags sit at bits 30..26 (MSB-first, after the master at 31), so the
// repack's reads of 29, 28, 27, 27 and 25 route HobbyHorse to the VorpalBlade
// skip, EyeStaff to HobbyHorse, TeapotCannon to EyeStaff and to itself, and
// nothing to NPCProject. A clear master clears all five; the pawn's other
// bools keep their values in both cases.
TEST(w1_tv0025_no_damage_effect_adapter_maps_block_flags) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    CHECK(rig.pawn);
    if (!rig.pawn) return;
    const char* skip[] = {"bSkipEffectWhenVBDamaged", "bSkipEffectWhenHHDamaged", "bSkipEffectWhenESDamaged",
                          "bSkipEffectWhenTCDamaged", "bSkipEffectWhenNPCProjectDamaged"};
    put_bool(rig.pawn, "EnableInjuredState", true);
    put_bool(rig.pawn, "bDamageAllowPlayInNotify", true);
    npc_set_no_damage_effect(world, rig.pawn, true, true, false, true, false, true);
    const bool first[] = {false, true, false, false, false};
    for (int i = 0; i < 5; ++i) CHECK_EQ(get_bool(rig.pawn, skip[i]), first[i]);
    npc_set_no_damage_effect(world, rig.pawn, true, false, true, false, true, false);
    const bool second[] = {true, false, true, true, false};
    for (int i = 0; i < 5; ++i) CHECK_EQ(get_bool(rig.pawn, skip[i]), second[i]);
    npc_set_no_damage_effect(world, rig.pawn, true, true, true, true, true, true);
    const bool all[] = {true, true, true, true, false};
    for (int i = 0; i < 5; ++i) CHECK_EQ(get_bool(rig.pawn, skip[i]), all[i]);
    npc_set_no_damage_effect(world, rig.pawn, false, true, true, true, true, true);
    for (const char* flag : skip) CHECK(!get_bool(rig.pawn, flag));
    CHECK(get_bool(rig.pawn, "EnableInjuredState"));
    CHECK(get_bool(rig.pawn, "bDamageAllowPlayInNotify"));
    destroy_rig(world, rig);
}

// TV-0026-sphinx head-look cases. GetLookatPawn returns the brain's current
// enemy whatever its distance or visibility, writes nothing to the brain, and
// returns None when the pawn, entity, Sphinx brain or enemy is missing.
TEST(w1_tv0026_head_look_reuses_current_enemy_or_returns_none) {
    Fixture* f = ready();
    if (!f) return;
    World& w = *f->world;
    Object* ctrl = f->make("AliceGame.AliceGameKynapseAIController", nullptr, "TestLookCtrl");
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    GruntRig alice = grunt_rig(*f, false, {}, {}, {});
    GruntRig other = grunt_rig(*f, false, {}, {}, {});
    CHECK(ctrl && rig.pawn && alice.pawn && other.pawn);
    if (!ctrl || !rig.pawn || !alice.pawn || !other.pawn) return;
    auto look = [&] {
        Object* result = other.pawn;
        CHECK(call(w, ctrl, "GetLookatPawn", {}, reinterpret_cast<uint8_t*>(&result), sizeof result));
        return result;
    };
    put(ctrl, "Pawn", rig.pawn);
    put(rig.pawn, "Controller", ctrl);
    put(other.pawn, "Location", Vec3{10, 0, 0});
    put(alice.pawn, "Location", Vec3{9000, 0, 0});
    put_bool(alice.pawn, "bHidden", true);
    KynapseBrain brain{true, 2, true};
    brain.enemy = alice.pawn;
    kynapse_cache_entity(ctrl, KynapseEntity{true, brain, rig.pawn});
    CHECK(look() == alice.pawn);
    CHECK(kynapse_entity(ctrl)->brain.enemy == alice.pawn);
    CHECK_EQ(kynapse_entity(ctrl)->brain.state, 2);
    CHECK(kynapse_entity(ctrl)->brain.active);

    // StartLookatAlice passes the getter's result to SetHeadTrackActor; the
    // call no longer stops on a missing native. (The rig has no head control,
    // so SetHeadTrackActor returns early.)
    const auto errors = [&] {
        int total = 0;
        for (const auto& entry : w.event_errors()) total += entry.second;
        return total;
    };
    const int before = errors();
    CHECK(w.event(rig.pawn, "StartLookatAlice"));
    CHECK_EQ(errors(), before);

    put<Object*>(ctrl, "Pawn", nullptr);
    CHECK(look() == nullptr);  // not possessed
    put(ctrl, "Pawn", rig.pawn);
    kynapse_clear_entity(ctrl);
    CHECK(look() == nullptr);  // no entity
    kynapse_cache_entity(ctrl, KynapseEntity{false, KynapseBrain{}, rig.pawn});
    CHECK(look() == nullptr);  // entity without a brain
    brain.compatible = false;
    kynapse_cache_entity(ctrl, KynapseEntity{true, brain, rig.pawn});
    CHECK(look() == nullptr);  // not a Sphinx brain
    brain.compatible = true;
    brain.enemy = nullptr;
    kynapse_cache_entity(ctrl, KynapseEntity{true, brain, rig.pawn});
    CHECK(look() == nullptr);  // empty enemy slot
    kynapse_clear_entity(ctrl);
    put<Object*>(rig.pawn, "Controller", nullptr);
    destroy_rig(w, rig);
    destroy_rig(w, alice);
    destroy_rig(w, other);
}

// Row `index` of a struct array (or of a nested struct-array field when
// `parent` is given), resized to at least index + 1 rows.
uint8_t* grow_row(uint8_t* base, const Property* array, int32_t index, const Struct** type) {
    Property* inner = prop_inner(const_cast<Property*>(array));
    auto& items = *reinterpret_cast<ScriptArray*>(base + array->offset);
    const int32_t stride = prop_element_stride(inner);
    if (items.num <= index) {
        const int32_t old = items.num;
        array_resize(items, index + 1, stride);
        std::memset(static_cast<uint8_t*>(items.data) + size_t(old) * stride, 0, size_t(index + 1 - old) * stride);
    }
    *type = prop_struct_type(inner);
    return static_cast<uint8_t*>(items.data) + size_t(index) * stride;
}

template <typename T>
void put_field(const Struct* type, uint8_t* data, const char* name, const T& value) {
    if (const Property* f = type->find_prop(names().make(name))) {
        if (f->pk == PropKind::Bool) bool_set(const_cast<Property*>(f), data + f->offset, bool(value));
        else std::memcpy(data + f->offset, &value, sizeof value);
    }
}

template <typename T>
T get_field(const Struct* type, const uint8_t* data, const char* name) {
    T value{};
    if (const Property* f = type->find_prop(names().make(name))) std::memcpy(&value, data + f->offset, sizeof value);
    return value;
}

// A grunt whose NPCAttachmentComponentsArray[1] holds `mesh` with three
// skeletal-mesh options, option `variant` selected, and the given clocks.
struct DropRig {
    GruntRig rig;
    Object* mesh = nullptr;
    Object* assets[3]{};
    const Struct* type = nullptr;
    uint8_t* slot = nullptr;
};

DropRig drop_rig(Fixture& f, int32_t variant, float ragdoll, float fade, bool alpha) {
    DropRig d;
    d.rig = grunt_rig(f, false, {}, {}, {});
    if (!d.rig.pawn) return d;
    d.mesh = f.vm->new_object(f.lk.find_class("Engine.SkeletalMeshComponent"), d.rig.pawn, Name{});
    const Property* slots = prop(d.rig.pawn, "NPCAttachmentComponentsArray");
    d.slot = grow_row(d.rig.pawn->props, slots, 1, &d.type);
    for (int i = 0; i < 3; ++i) {
        const Struct* option_type = nullptr;
        uint8_t* option = grow_row(d.slot, d.type->find_prop(names().make("ComponentSkeletalMeshArray")), i, &option_type);
        d.assets[i] = f.make("Engine.PhysicsAsset", nullptr, ("TestDropAsset" + std::to_string(i)).c_str());
        put_field(option_type, option, "RagdollPhysicsAsset", d.assets[i]);
    }
    put_field(d.type, d.slot, "CurrentAttachmentMeshComponent", d.mesh);
    put_field(d.type, d.slot, "CurrentAttachmentMeshComponentIndex", variant);
    put_field(d.type, d.slot, "RagdollTime", ragdoll);
    put_field(d.type, d.slot, "FadeOutTime", fade);
    put_field(d.type, d.slot, "FadeOutAlpha", alpha);
    add_object(d.rig.pawn, "Components", d.mesh);
    f.world->set_object(d.mesh, "Owner", d.rig.pawn);
    return d;
}

// TV-0026-drop usual-clip-drops-head-then-selected-pipes: the authored VoT_05
// head and pipe rows. Reads pawn export 80 of the cooked NPC package.
TEST(w1_tv0026_drop_rows_match_the_vot05_pawn) {
    const char* dir = std::getenv("AMR_PACKAGE_DIR");
    const std::string npc = dir ? std::string(dir) + "/Chapter1_W1_VoT_05_NPC.upk" : std::string();
    std::FILE* probe = npc.empty() ? nullptr : std::fopen(npc.c_str(), "rb");
    if (!probe || skip_if_no_data()) {
        if (probe) std::fclose(probe);
        std::printf("    SKIP: no Chapter1_W1_VoT_05_NPC under AMR_PACKAGE_DIR\n");
        return;
    }
    std::fclose(probe);
    Linker lk;
    for (const char* n : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame"}) {
        std::string err;
        lk.add_package(Package::load_file(std::string(kDataDir) + "/" + n + ".upk", &err));
    }
    std::string err;
    auto package = Package::load_file(npc, &err);
    CHECK(package != nullptr);
    if (!package) return;
    lk.add_package(std::move(package));
    lk.link();
    InstanceStats stats;
    instantiate_all(lk, &stats);
    Object* pawn = nullptr;
    for (Object* o : lk.objects())
        if (o && o->package && o->package->name() == "Chapter1_W1_VoT_05_NPC" && o->export_index == 79) pawn = o;
    CHECK(pawn && pawn->props);
    if (!pawn || !pawn->props) return;
    auto export_number = [](Object* o) { return o ? o->export_index + 1 : 0; };
    const Property* slots = prop(pawn, "NPCAttachmentComponentsArray");
    CHECK(slots != nullptr);
    if (!slots) return;
    // The live clocks start idle, so the pawn tick does nothing before a detach.
    const int32_t rows = reinterpret_cast<ScriptArray*>(pawn->props + slots->offset)->num;
    CHECK(rows >= 3);
    for (int s = 0; s < rows; ++s) {
        const Struct* type = nullptr;
        uint8_t* slot = grow_row(pawn->props, slots, s, &type);
        CHECK_EQ(get_field<float>(type, slot, "LeftRagdollTime"), 0.f);
        CHECK_EQ(get_field<float>(type, slot, "LeftFadeOutTime"), 0.f);
    }
    const int32_t meshes[2][3] = {{1825, 0, 0}, {1826, 1827, 1828}};
    const int32_t assets[2] = {1520, 1523};
    for (int s = 1; s <= 2; ++s) {
        const Struct* type = nullptr;
        uint8_t* slot = grow_row(pawn->props, slots, s, &type);
        CHECK_EQ(get_field<float>(type, slot, "RagdollTime"), 4.f);
        CHECK_EQ(get_field<float>(type, slot, "FadeOutTime"), 1.f);
        CHECK_EQ(get_field<float>(type, slot, "ScaleValue"), 1.f);
        CHECK_EQ(int(get_field<uint8_t>(type, slot, "NPCAttachmentComponentAttachType")), 0);  // ParentAttach
        const Property* alpha = type->find_prop(names().make("FadeOutAlpha"));
        const Property* duplicate = type->find_prop(names().make("FadeOutMaterialUseDuplicate"));
        CHECK(alpha && bool_get(const_cast<Property*>(alpha), slot + alpha->offset));
        CHECK(duplicate && !bool_get(const_cast<Property*>(duplicate), slot + duplicate->offset));
        const Property* options = type->find_prop(names().make("ComponentSkeletalMeshArray"));
        const int32_t count = reinterpret_cast<ScriptArray*>(slot + options->offset)->num;
        CHECK_EQ(count, s == 1 ? 1 : 3);
        for (int i = 0; i < count && i < 3; ++i) {
            const Struct* option_type = nullptr;
            uint8_t* option = grow_row(slot, options, i, &option_type);
            CHECK_EQ(export_number(get_field<Object*>(option_type, option, "ComponentSkeletalMesh")), meshes[s - 1][i]);
            CHECK_EQ(export_number(get_field<Object*>(option_type, option, "RagdollPhysicsAsset")), assets[s - 1]);
        }
    }
}

// TV-0026-drop transfer: the selected variant's asset, PHYS_RigidBody after
// PHYS_Falling, weight 1, DeadPawn channel, the authored ragdoll clock and no
// change to the pawn's own physics. A zero ragdoll time uses 2 s.
TEST(w1_tv0026_drop_transfer_plays_ragdoll_with_selected_asset) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    for (float ragdoll : {4.f, 0.f}) {
        DropRig d = drop_rig(*f, 1, ragdoll, 1.f, true);
        Object* drop = world.spawn(f->lk.find_class("AliceGame.AliceGameDropActor"), nullptr, {}, {}, {}, nullptr, nullptr);
        CHECK(d.rig.pawn && d.mesh && drop);
        if (!d.rig.pawn || !d.mesh || !drop) return;
        world.set_byte(d.rig.pawn, "Physics", 1);
        CHECK(npc_attachment_ragdoll_asset(world, d.rig.pawn, 1) == d.assets[1]);
        CHECK(npc_unattach_component(world, d.rig.pawn, 1, drop));
        CHECK_EQ(world.get_byte(drop, "Physics"), 10);
        CHECK(get<Object*>(drop, "SkelComp") == d.mesh);
        CHECK(world.get_object(d.mesh, "PhysicsAsset") == d.assets[1]);
        CHECK_EQ(world.get_float(d.mesh, "PhysicsWeight"), 1.f);
        CHECK_EQ(world.get_byte(d.mesh, "RBChannel"), 16);
        CHECK(world.get_bool(drop, "bCollideActors"));
        CHECK(!world.get_bool(drop, "bBlockActors"));
        CHECK_EQ(get_field<float>(d.type, d.slot, "LeftRagdollTime"), ragdoll > 0 ? 4.f : 2.f);
        CHECK_EQ(world.get_byte(d.rig.pawn, "Physics"), 1);
        world.destroy(drop);
        destroy_rig(world, d.rig);
    }
}

// TV-0026-drop zero-authored-clock-fallbacks and
// fade-is-decremented-in-its-starting-tick.
TEST(w1_tv0026_drop_fade_starts_and_counts_down_in_one_tick) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    for (float authored : {1.f, 0.f}) {
        DropRig d = drop_rig(*f, 0, 4.f, authored, true);
        Object* drop = world.spawn(f->lk.find_class("AliceGame.AliceGameDropActor"), nullptr, {}, {}, {}, nullptr, nullptr);
        CHECK(d.rig.pawn && drop);
        if (!d.rig.pawn || !drop) return;
        CHECK(npc_unattach_component(world, d.rig.pawn, 1, drop));
        put_field(d.type, d.slot, "LeftRagdollTime", 0.125f);
        npc_tick_unattached_components(world, d.rig.pawn, 0.125f);
        const float fade = authored > 0 ? 1.f : 3.f;
        CHECK_EQ(get_field<float>(d.type, d.slot, "LeftRagdollTime"), -1.f);
        CHECK_EQ(get_field<float>(d.type, d.slot, "LeftFadeOutTime"), fade - 0.125f);
        CHECK(world.get_bool(d.mesh, "bForceTranslucency"));
        CHECK_EQ(world.get_float(d.mesh, "ForceTranslucencyTargetAlpha"), 0.f);
        CHECK_EQ(world.get_float(d.mesh, "ForceTranslucencyBlendTime"), fade);
        CHECK_EQ(world.get_float(drop, "LifeSpan"), 0.f);
        world.destroy(drop);
        destroy_rig(world, d.rig);
    }
}

// TV-0026-drop cosmetic-drop-expiry-spares-grunt-lifespan: every expiring
// slot gives its drop 0.1 s; only slot 0 also gives the pawn 1 s.
TEST(w1_tv0026_drop_expiry_sets_lifespans_by_slot) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    for (int s = 0; s < 3; ++s) {
        GruntRig rig = grunt_rig(*f, false, {}, {}, {});
        Object* drop = world.spawn(f->lk.find_class("AliceGame.AliceGameDropActor"), nullptr, {}, {}, {}, nullptr, nullptr);
        CHECK(rig.pawn && drop);
        if (!rig.pawn || !drop) return;
        const Struct* type = nullptr;
        uint8_t* slot = grow_row(rig.pawn->props, prop(rig.pawn, "NPCAttachmentComponentsArray"), s, &type);
        put_field(type, slot, "LeftRagdollTime", -1.f);
        put_field(type, slot, "LeftFadeOutTime", 0.125f);
        put_field(type, slot, "CurrentDropActor", drop);
        world.set_float(rig.pawn, "LifeSpan", 0.f);
        npc_tick_unattached_components(world, rig.pawn, 0.125f);
        CHECK_EQ(world.get_float(drop, "LifeSpan"), 0.1f);
        CHECK_EQ(world.get_float(rig.pawn, "LifeSpan"), s == 0 ? 1.f : 0.f);
        world.destroy(drop);
        destroy_rig(world, rig);
    }
}

// TV-0026-drop forced-alpha-uses-positive-render-delta-and-clamps.
TEST(w1_tv0026_forced_alpha_uses_positive_delta_and_clamps) {
    const float deltas[] = {0.f, -0.125f, 0.125f, 1.f};
    const float alphas[] = {0.75f, 0.75f, 0.625f, 0.f};
    const bool culled[] = {false, false, false, true};
    for (int i = 0; i < 4; ++i) {
        const float alpha = force_translucency_alpha(0.75f, -1.f, 0.f, deltas[i]);
        CHECK_EQ(alpha, alphas[i]);
        CHECK_EQ(force_translucency_culled(alpha), culled[i]);
    }
}

// TV-0027 force-alpha-rates: the proxy's signed rate, live alpha, target and
// fade lane after each accepted request.
TEST(w1_tv0027_force_alpha_rates) {
    struct Case { bool enable; float current, alpha, duration; float rate, live, target; bool fade; };
    const Case cases[] = {
        {true, 1.f, 0.f, 1.f, -1.f, 1.f, 0.f, true},
        {true, .25f, 0.f, .5f, -.5f, .25f, 0.f, true},
        {false, .25f, 0.f, .5f, 1.5f, .25f, 1.f, true},
        {true, .75f, .25f, 0.f, 0.f, .25f, .25f, true},
        {false, .25f, 0.f, 0.f, 0.f, 1.f, 1.f, false},
        {false, 1.f, 0.f, 1.f, 0.f, 1.f, 1.f, false},
    };
    for (const Case& c : cases) {
        const auto proxy = force_translucency_proxy(c.enable, c.current, c.enable ? c.alpha : 1.f, c.duration);
        CHECK_EQ(proxy.rate, c.rate);
        CHECK_EQ(proxy.current, c.live);
        CHECK_EQ(proxy.target, c.target);
        CHECK_EQ(proxy.fade, c.fade);
    }
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* owner = world.spawn(f->lk.find_class("AliceGame.AliceGameDropActor"), nullptr, {}, {}, {}, nullptr, nullptr);
    Object* mesh = f->vm->new_object(f->lk.find_class("Engine.SkeletalMeshComponent"), owner, Name{});
    CHECK(owner && mesh);
    if (!owner || !mesh) return;
    world.set_float(mesh, "ForceTranslucencyAlpha", .25f);
    CHECK(!primitive_enable_force_translucency(world, mesh, false, 0.f, .5f, 0, false));  // already disabled
    CHECK(!primitive_enable_force_translucency(world, mesh, true, 0.f, .5f, 0, false));   // no owner
    world.set_object(mesh, "Owner", owner);
    CHECK(primitive_enable_force_translucency(world, mesh, true, 0.f, .5f, 3, false));
    CHECK_EQ(world.get_float(mesh, "ForceTranslucencyBlendSpeed"), -.5f);
    CHECK_EQ(world.get_float(mesh, "ForceTranslucencyTargetAlpha"), 0.f);
    CHECK(primitive_enable_force_translucency(world, mesh, false, 0.f, .5f, 0, false));
    CHECK_EQ(world.get_float(mesh, "ForceTranslucencyTargetAlpha"), 1.f);
    CHECK_EQ(world.get_float(mesh, "ForceTranslucencyBlendSpeed"), 1.5f);
    world.destroy(owner);
}

// TV-0027 force-alpha-repeated-enable: an enable while enabled is refused and
// keeps the earlier target and duration.
TEST(w1_tv0027_force_alpha_repeated_enable_is_refused) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* owner = world.spawn(f->lk.find_class("AliceGame.AliceGameDropActor"), nullptr, {}, {}, {}, nullptr, nullptr);
    Object* mesh = f->vm->new_object(f->lk.find_class("Engine.SkeletalMeshComponent"), owner, Name{});
    CHECK(owner && mesh);
    if (!owner || !mesh) return;
    world.set_object(mesh, "Owner", owner);
    put_bool(mesh, "bForceTranslucency", true);
    world.set_float(mesh, "ForceTranslucencyTargetAlpha", .25f);
    world.set_float(mesh, "ForceTranslucencyBlendTime", 1.f);
    CHECK(!primitive_enable_force_translucency(world, mesh, true, .75f, 2.f, 0, false));
    CHECK_EQ(world.get_float(mesh, "ForceTranslucencyTargetAlpha"), .25f);
    CHECK_EQ(world.get_float(mesh, "ForceTranslucencyBlendTime"), 1.f);
    world.destroy(owner);
}

// TV-0027 pawn-physics-before-detached-clock, ...-parent-false-... and
// pawn-early-return-skips-detached-clock, through one world tick: the
// detached clock runs after the parent's LifeSpan update with the original
// delta (its slot-0 expiry write of 1 s survives the tick), and bPauseTick
// skips the parent and the clock.
TEST(w1_tv0027_detached_clock_runs_after_the_parent_tick) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    for (bool paused : {false, true}) {
        GruntRig rig = grunt_rig(*f, false, {}, {}, {});
        CHECK(rig.pawn);
        if (!rig.pawn) return;
        const Struct* type = nullptr;
        uint8_t* slot = grow_row(rig.pawn->props, prop(rig.pawn, "NPCAttachmentComponentsArray"), 0, &type);
        put_field(type, slot, "LeftRagdollTime", -1.f);
        put_field(type, slot, "LeftFadeOutTime", 0.1f);
        uint8_t* other = grow_row(rig.pawn->props, prop(rig.pawn, "NPCAttachmentComponentsArray"), 1, &type);
        slot = grow_row(rig.pawn->props, prop(rig.pawn, "NPCAttachmentComponentsArray"), 0, &type);
        put_field(type, other, "LeftRagdollTime", 1.f);
        world.set_float(rig.pawn, "LifeSpan", 5.f);
        put_bool(rig.pawn, "bPauseTick", paused);
        world.tick(0.125f);
        CHECK(world.is_live(rig.pawn));
        if (!world.is_live(rig.pawn)) continue;
        slot = grow_row(rig.pawn->props, prop(rig.pawn, "NPCAttachmentComponentsArray"), 0, &type);
        other = grow_row(rig.pawn->props, prop(rig.pawn, "NPCAttachmentComponentsArray"), 1, &type);
        CHECK_EQ(world.get_float(rig.pawn, "LifeSpan"), paused ? 5.f : 1.f);
        CHECK_EQ(get_field<float>(type, other, "LeftRagdollTime"), paused ? 1.f : 0.875f);
        CHECK_EQ(get_field<float>(type, slot, "LeftFadeOutTime"), paused ? 0.1f : 0.1f - 0.125f);
        destroy_rig(world, rig);
    }
}

// APawn::CalcVelocity root motion (reference UnPhysic.cpp): in RMM_Accel, once
// the mesh's PreviousRMM is not RMM_Ignore, the accumulated world root delta
// over dt is the velocity, input acceleration is ignored and the delta is
// consumed. With PreviousRMM still RMM_Ignore the regular velocity runs.
TEST(w1_root_motion_accel_drives_walking_velocity) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    Object* mesh = rig.pawn ? get<Object*>(rig.pawn, "Mesh") : nullptr;
    CHECK(rig.pawn && mesh);
    if (!rig.pawn || !mesh) return;
    const Property* atom = prop(mesh, "RootMotionDelta");
    const Struct* type = atom ? prop_struct_type(const_cast<Property*>(atom)) : nullptr;
    const Property* translation = type ? type->find_prop(names().make("Translation")) : nullptr;
    CHECK(translation);
    if (!translation) return;
    auto set_delta = [&](Vec3 v) { std::memcpy(mesh->props + atom->offset + translation->offset, &v, sizeof v); };
    auto delta = [&] {
        Vec3 v{};
        std::memcpy(&v, mesh->props + atom->offset + translation->offset, sizeof v);
        return v;
    };
    for (bool previous_ignore : {false, true}) {
        world.set_byte(rig.pawn, "Physics", 1);
        world.set_vec(rig.pawn, "Location", {0, 0, 100});
        world.set_vec(rig.pawn, "Velocity", {0, 0, 0});
        world.set_vec(rig.pawn, "Acceleration", {0, 2048, 0});
        world.set_float(rig.pawn, "GroundSpeed", 400.f);
        world.set_float(rig.pawn, "AccelRate", 2048.f);
        world.set_byte(mesh, "RootMotionMode", 3);
        world.set_byte(mesh, "PreviousRMM", previous_ignore ? 2 : 3);
        set_delta({5, 0, 0});
        tick_pawn(world, rig.pawn, 0.1f);
        const Vec3 v = world.get_vec(rig.pawn, "Velocity");
        if (previous_ignore) {
            CHECK(v.y > 1.f);  // input acceleration, regular velocity
            CHECK_EQ(delta().x, 5.f);
        } else {
            CHECK_NEAR(v.x, 50.f, 1e-3);
            CHECK_NEAR(v.y, 0.f, 1e-3);
            CHECK_EQ(delta().x, 0.f);
            CHECK_NEAR(world.get_vec(rig.pawn, "Acceleration").x, 500.f, 1e-2);
        }
    }
    world.set_byte(mesh, "RootMotionMode", 0);
    destroy_rig(world, rig);
}

// SPEC-W1-vorpal-slide-and-pose: SK_AliceW sets bUseRefBoxBone, so root
// motion uses RefBox (bone 1, a sibling of Bip01 under Root), not bone 0.
TEST(w1_root_motion_uses_the_refbox_bone_on_alice) {
    Fixture* f = ready();
    if (!f) return;
    Object* mesh = alice_export(*f, 41613);
    CHECK(mesh);
    if (!mesh) return;
    SkelMesh skel;
    std::string error;
    CHECK(load_skeletal_mesh(f->lk, mesh, &skel, &error));
    CHECK(skel.root_motion_bone > 0 && size_t(skel.root_motion_bone) < skel.bones.size());
    if (skel.root_motion_bone > 0 && size_t(skel.root_motion_bone) < skel.bones.size()) {
        CHECK(skel.bones[size_t(skel.root_motion_bone)].name == "RefBox");
        CHECK_EQ(skel.bones[size_t(skel.root_motion_bone)].parent, 0);
    }
}

// TV-0032 area-records-candidate-only, area-rejects-yaw-at-boundary and
// area-accepts-inclusive-distance (export 17317: 200 UU, 8192/8192): yaw
// and pitch thresholds are exclusive, the distance is inclusive.
TEST(w1_tv0032_prediction_cone) {
    const Rot3 cone{8192, 8192, 0};
    const double r = 8191.0 * 3.14159265358979323846 / 32768.0;
    CHECK(melee_prediction_cone({0, 0, 0}, {0, 0, 0}, {float(180 * std::cos(r)), float(180 * std::sin(r)), 0}, 200.f, cone));
    const double edge = 8192.0 * 3.14159265358979323846 / 32768.0;
    CHECK(!melee_prediction_cone({0, 0, 0}, {0, 0, 0}, {float(180 * std::cos(edge)), float(180 * std::sin(edge)), 0}, 200.f, cone));
    CHECK(melee_prediction_cone({0, 0, 0}, {0, 0, 0}, {200, 0, 0}, 200.f, cone));
    CHECK(!melee_prediction_cone({0, 0, 0}, {0, 0, 0}, {200.5f, 0, 0}, 200.f, cone));
    CHECK(melee_prediction_cone({0, 0, 0}, {0, 0, 0}, {0, 0, 0}, 200.f, cone));  // below 0.0001
    // The wielder's rotation is subtracted.
    CHECK(melee_prediction_cone({0, 0, 0}, {0, 16384, 0}, {0, 180, 0}, 200.f, cone));
}

// TV-0032 slomo-* admission cases.
TEST(w1_tv0032_slomo_admission) {
    CHECK(melee_slomo_admitted(2, true, false, true, true, false));    // death, authored
    CHECK(!melee_slomo_admitted(2, true, false, true, true, true));    // secondary bit vetoes
    CHECK(!melee_slomo_admitted(2, false, false, true, true, false));  // global gate vetoes
    CHECK(!melee_slomo_admitted(1, true, false, true, true, false));   // area success required
    CHECK(melee_slomo_admitted(1, false, true, false, false, false));  // area freeze
    CHECK(melee_slomo_admitted(0, false, false, false, false, false));
    CHECK(!melee_slomo_admitted(3, true, true, true, true, false));
}

TEST(w1_tv0025_toggle_actor_deactivate_retains_instance_and_hp) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {true}, {false}, {false});
    CHECK(rig.pawn && rig.attached.size() == 1);
    if (!rig.pawn || rig.attached.size() != 1) return;
    Object* oil = rig.attached[0];
    put(oil, "HP", int32_t(800));
    put(oil, "FullHP", int32_t(1000));
    put(oil, "LockOnSocketIndex", int32_t(-1));
    put_bool(oil, "bIsAwake", true);
    const size_t actors = world.actors().size();
    CHECK(npc_toggle_attached_actor(world, rig.pawn, 0, false, -1) == oil);
    CHECK(row_object(rig.pawn, "NPCAttachedActors", 0, "AttachedActor") == oil);
    CHECK_EQ(get<int32_t>(oil, "HP"), 800);
    CHECK_EQ(get<int32_t>(oil, "FullHP"), 1000);
    CHECK(!get_bool(oil, "bIsAwake"));
    CHECK(!get_bool(oil, "bHidden"));
    CHECK_EQ(world.actors().size(), actors);
    destroy_rig(world, rig);
}

TEST(w1_tv0025_toggle_actor_activates_and_sets_both_hp_fields) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    Object* archetype = f->make("AliceGame.AliceGameNPCAttachedActor", nullptr, "TvOilArchetype");
    CHECK(rig.pawn && archetype);
    if (!rig.pawn || !archetype) return;
    const Struct* type = nullptr;
    struct_rows(rig.pawn, "NPCAttachedActors", 1, &type);
    put_row_object(rig.pawn, "NPCAttachedActors", 0, "AttachedActorArcheType", archetype);
    const size_t actors = world.actors().size();
    Object* oil = npc_toggle_attached_actor(world, rig.pawn, 0, true, 1000);
    CHECK(oil != nullptr);
    if (!oil) return;
    CHECK_EQ(world.actors().size(), actors + 1);
    CHECK(row_object(rig.pawn, "NPCAttachedActors", 0, "AttachedActor") == oil);
    CHECK(get_bool(oil, "bIsAwake"));
    CHECK_EQ(get<int32_t>(oil, "HP"), 1000);
    CHECK_EQ(get<int32_t>(oil, "FullHP"), 1000);
    CHECK(world.get_object(oil, "HostActor") == rig.pawn);
    // HP -1 on a later activation preserves both fields.
    CHECK(npc_toggle_attached_actor(world, rig.pawn, 0, true, -1) == oil);
    CHECK_EQ(world.actors().size(), actors + 1);
    CHECK_EQ(get<int32_t>(oil, "HP"), 1000);
    rig.attached.push_back(oil);
    destroy_rig(world, rig);
}

TEST(w1_tv0025_target_enable_has_signed_array_bounds) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    GruntRig rig = grunt_rig(*f, false, {}, {}, {});
    CHECK(rig.pawn);
    if (!rig.pawn) return;
    Property* info = prop(rig.pawn, "LockOnInfo");
    Struct* info_type = info ? prop_struct_type(info) : nullptr;
    Property* sockets = info_type ? info_type->find_prop(names().make("TargetSockets")) : nullptr;
    CHECK(sockets && sockets->pk == PropKind::Array);
    if (!sockets) return;
    Property* inner = prop_inner(sockets);
    Struct* socket_type = prop_struct_type(inner);
    Property* enable = socket_type->find_prop(names().make("bEnable"));
    auto& items = *reinterpret_cast<ScriptArray*>(rig.pawn->props + info->offset + sockets->offset);
    const int32_t stride = prop_element_stride(inner);
    auto state = [&](int i) { return bool_get(enable, static_cast<uint8_t*>(items.data) + size_t(i) * stride + enable->offset); };
    for (int32_t index : {-1, 0, 2}) {
        array_resize(items, 2, stride);
        std::memset(items.data, 0, size_t(2 * stride));
        CHECK(npc_lock_targets_set(world, rig.pawn, index, true));
        CHECK_EQ(state(0), index == 0);
        CHECK(!state(1));
    }
    array_resize(items, 0, stride);
    destroy_rig(world, rig);
}

// --- TV-0026 · Alice lock-on facing ------------------------------------------
namespace {

void put_struct_member(Object* o, const char* name, const char* member, const void* value, size_t size) {
    Property* p = prop(o, name);
    Property* m = p ? prop_struct_type(p)->find_prop(names().make(member)) : nullptr;
    if (m) std::memcpy(o->props + p->offset + m->offset, value, size);
}

struct LockRig {
    Object* alice = nullptr;
    Object* controller = nullptr;
    Function* delta = nullptr;
};

LockRig lock_rig(Fixture& f) {
    World& world = *f.world;
    LockRig rig;
    rig.alice = world.spawn(f.lk.find_class("AliceGame.AlicePawn"), nullptr, {}, {0, 0, 0}, {}, nullptr, nullptr);
    rig.controller = world.spawn(f.lk.find_class("AliceGame.AlicePlayerController"), nullptr, {}, {}, {}, nullptr,
                                 nullptr);
    rig.delta = static_cast<Function*>(f.lk.find("AliceGame.AlicePlayerController.PlayerLockOnTarget.UpdateLockonDeltaRot"));
    if (rig.alice && rig.controller) {
        world.set_object(rig.controller, "Pawn", rig.alice);
        world.set_object(rig.controller, "MyAlicePawn", rig.alice);
        world.set_object(rig.alice, "Controller", rig.controller);
        world.set_rot(rig.alice, "Rotation", {0, 0, 0});
    }
    return rig;
}

int32_t run_delta(Fixture& f, const LockRig& rig) {
    std::vector<uint8_t> parms(size_t(std::max(rig.delta->props_size, 1)));
    try {
        f.vm->call(rig.controller, rig.delta, parms.data());
    } catch (const VmError& e) {
        std::printf("    UpdateLockonDeltaRot: %s\n", e.message.c_str());
        CHECK(false);
    }
    return get<int32_t>(rig.controller, "LockonModeDeltaYaw");
}

}  // namespace

// neutral-left-stick-still-faces-npc: the locked state's delta faces the
// NPC, and the Walking tail adds the whole delta with no DeltaTime factor.
TEST(w1_tv0026_neutral_left_stick_still_faces_npc) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* npc = world.spawn(f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn"), nullptr, {}, {0, 300, 90}, {},
                              nullptr, nullptr);
    CHECK(rig.alice && rig.controller && rig.delta && npc);
    if (!rig.alice || !rig.controller || !rig.delta || !npc) return;
    world.set_object(rig.controller, "TargetingActor", npc);
    put_struct_member(rig.controller, "TargetNPCSocket", "Pawn", &npc, sizeof npc);
    CHECK_EQ(run_delta(*f, rig), 16384);
    // The global UpdateLockonDeltaRot is empty, so the stored delta remains
    // for the tail; two different frame lengths give the same yaw.
    for (int frame = 0; frame < 2; ++frame) {
        world.set_rot(rig.alice, "Rotation", {0, 0, 0});
        alice_lockon_walking_tail(world, rig.alice);
        CHECK_EQ(world.get_rot(rig.alice, "Rotation").yaw, 16384);
    }
    world.destroy(npc);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

// special-move-facing-strict-distance-gate: in a special move with
// bAllowFacingTargetInSpeicalMove, the delta needs the horizontal distance to
// exceed radius + radius + AdditionalOffsetForAutoRotateDistanceCheck
// strictly (30 + 30 + 20); otherwise it is cleared.
TEST(w1_tv0026_special_move_facing_strict_distance_gate) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    CHECK(rig.alice && rig.controller && rig.delta);
    if (!rig.alice || !rig.controller || !rig.delta) return;
    put(rig.alice, "SpecialMove", uint8_t(1));
    put_bool(rig.alice, "bEndingSpecialMove", false);
    put_bool(rig.alice, "bAllowFacingTargetInSpeicalMove", true);
    put(rig.alice, "AdditionalOffsetForAutoRotateDistanceCheck", 20.f);
    Object* alice_cylinder = get<Object*>(rig.alice, "CylinderComponent");
    CHECK(alice_cylinder);
    if (alice_cylinder) world.set_float(alice_cylinder, "CollisionRadius", 30.f);
    // The distance helper is local to PlayerLockOnTarget.
    try {
        f->vm->goto_state(rig.controller, names().make("PlayerLockOnTarget"), Name{}, false, false);
    } catch (const VmError& e) {
        std::printf("    GotoState: %s\n", e.message.c_str());
    }
    const int32_t expected[] = {0, 16384};
    const float y[] = {80.f, 81.f};
    for (int i = 0; i < 2; ++i) {
        Object* npc = world.spawn(f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn"), nullptr, {}, {0, y[i], 0},
                                  {}, nullptr, nullptr);
        CHECK(npc);
        if (!npc) continue;
        Object* cylinder = get<Object*>(npc, "CylinderComponent");
        CHECK(cylinder);
        if (cylinder) world.set_float(cylinder, "CollisionRadius", 30.f);
        world.set_object(rig.controller, "TargetingActor", npc);
        put_struct_member(rig.controller, "TargetNPCSocket", "Pawn", &npc, sizeof npc);
        put(rig.controller, "LockonModeDeltaYaw", int32_t(123));
        CHECK_EQ(run_delta(*f, rig), expected[i]);
        world.destroy(npc);
    }
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

// backward-diagonal-vorpal-speed: GetMaxStrafeSpeed normalizes the raw
// (-1, 1) axes and scales each by the Vorpal Blade's directional speed
// (backward 200, right 400): |(-200, 400)| / sqrt(2) = 316.227766.
TEST(w1_tv0026_backward_diagonal_vorpal_strafe_speed) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* input = f->make("AliceGame.AlicePlayerInput", rig.controller, "TestStrafeInput");
    Object* blade = world.spawn(f->lk.find_class("AliceGame.VorpalBlade"), nullptr, {}, {}, {}, nullptr, nullptr);
    Function* speed = static_cast<Function*>(f->lk.find("AliceGame.AlicePawn.GetMaxStrafeSpeed"));
    CHECK(rig.alice && rig.controller && input && blade && speed);
    if (!rig.alice || !rig.controller || !input || !blade || !speed) return;
    world.set_object(rig.controller, "PlayerInput", input);
    world.set_object(rig.alice, "Weapon", blade);
    world.set_object(blade, "Instigator", rig.alice);
    world.set_object(blade, "Owner", rig.alice);
    put(input, "aForward", -1.f);
    put(input, "aStrafe", 1.f);
    std::vector<uint8_t> parms(size_t(std::max(speed->props_size, 1)));
    f->vm->call(rig.alice, speed, parms.data());
    float result = 0;
    if (speed->return_prop) std::memcpy(&result, parms.data() + speed->return_prop->offset, sizeof result);
    CHECK(std::fabs(result - 316.227766f) < 0.001f);
    world.set_object(rig.alice, "Weapon", nullptr);
    world.destroy(blade);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

// SPEC-W1-vorpal-combo-notifies: each combo notify dispatches one event,
// on the pawn's Weapon by default or on its AlicePlayerController with
// bAffectDodge. The cooked receivers set one latch and clear the other.
TEST(w1_combo_notifies_dispatch_to_weapon_or_controller) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* blade = world.spawn(f->lk.find_class("AliceGame.VorpalBlade"), nullptr, {}, {}, {}, nullptr, nullptr);
    Object* start = f->make("AliceGame.AliceAnimNotify_ComboInputAcceptStart", nullptr, "TestComboStart");
    Object* finish = f->make("AliceGame.AliceAnimNotify_ComboInputAcceptFinish", nullptr, "TestComboFinish");
    Object* blending = f->make("AliceGame.AliceAnimNotify_ComboBlendingStart", nullptr, "TestComboBlend");
    CHECK(rig.alice && rig.controller && blade && start && finish && blending);
    if (!rig.alice || !rig.controller || !blade || !start || !finish || !blending) return;
    world.set_object(rig.alice, "Weapon", blade);
    world.set_object(blade, "Instigator", rig.alice);
    world.set_object(blade, "Owner", rig.alice);
    CHECK(alice_combo_notify(world, rig.alice, start));
    CHECK(get_bool(blade, "FlagComboInputAcceptStart"));
    CHECK(!get_bool(rig.controller, "FlagComboInputAcceptStart"));
    CHECK(alice_combo_notify(world, rig.alice, finish));
    CHECK(get_bool(blade, "FlagComboInputAcceptFinish"));
    CHECK(!get_bool(blade, "FlagComboInputAcceptStart"));
    CHECK(alice_combo_notify(world, rig.alice, blending));
    CHECK(get_bool(blade, "FlagComboBlendingStart"));
    put_bool(start, "bAffectDodge", true);
    CHECK(alice_combo_notify(world, rig.alice, start));
    CHECK(get_bool(rig.controller, "FlagComboInputAcceptStart"));
    CHECK(!get_bool(rig.controller, "FlagComboInputAcceptFinish"));
    // Not a combo notify.
    CHECK(!alice_combo_notify(world, rig.alice, rig.controller));
    world.set_object(rig.alice, "Weapon", nullptr);
    world.destroy(blade);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

// TV-0032 a-weapon-blend-consumes-buffer-while-walking and
// a-weapon-blend-has-no-fire-while-falling: with a buffered press, the
// weapon's NotifyComboBlendingStart fires and resets its flags only while the
// instigator walks; falling leaves blending-start and the buffer set.
TEST(w1_tv0032_weapon_blend_consumes_buffer_only_walking) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    for (bool walking : {true, false}) {
        LockRig rig = lock_rig(*f);
        Object* blade = world.spawn(f->lk.find_class("AliceGame.VorpalBlade"), nullptr, {}, {}, {}, nullptr, nullptr);
        Object* blend = f->make("AliceGame.AliceAnimNotify_ComboBlendingStart", nullptr, "TestBlendBuffer");
        CHECK(rig.alice && blade && blend);
        if (!rig.alice || !blade || !blend) return;
        world.set_object(rig.alice, "Weapon", blade);
        world.set_object(blade, "Instigator", rig.alice);
        world.set_object(blade, "Owner", rig.alice);
        world.set_byte(rig.alice, "Physics", walking ? 1 : 2);
        put_bool(blade, "FlagHasComboInputBeforeBlendingStart", true);
        CHECK(alice_combo_notify(world, rig.alice, blend));
        CHECK_EQ(get_bool(blade, "FlagComboBlendingStart"), !walking);
        CHECK_EQ(get_bool(blade, "FlagHasComboInputBeforeBlendingStart"), !walking);
        world.set_object(rig.alice, "Weapon", nullptr);
        world.destroy(blade);
        world.destroy(rig.controller);
        world.destroy(rig.alice);
    }
}

// SPEC-W1-vorpal-combo-notifies, AllowFacingTarget: the notify copies its
// flag to the Alice pawn's bAllowFacingTargetInSpeicalMove and leaves the
// pawn's other bools and rotation alone.
TEST(w1_allow_facing_notify_copies_the_pawn_flag) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* notify = f->make("AliceGame.AliceAnimNotify_AllowFacingTarget", nullptr, "TestAllowFacing");
    CHECK(rig.alice && notify);
    if (!rig.alice || !notify) return;
    world.set_rot(rig.alice, "Rotation", {0, 1234, 0});
    put_bool(rig.alice, "bSlideOffPawnWhenFalling", true);
    for (bool allow : {false, true, false}) {
        put_bool(notify, "bAllowFacingTargetInSpecialMove", allow);
        CHECK(alice_allow_facing_notify(world, rig.alice, notify));
        CHECK_EQ(get_bool(rig.alice, "bAllowFacingTargetInSpeicalMove"), allow);
    }
    CHECK(get_bool(rig.alice, "bSlideOffPawnWhenFalling"));
    CHECK_EQ(world.get_rot(rig.alice, "Rotation").yaw, 1234);
    CHECK(!alice_allow_facing_notify(world, rig.alice, rig.controller));
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

// SPEC-W1-vorpal-slide-and-pose, AnimNotify_SlideToTarget player path: the
// TargetingActor gives the direction; the gap clears both cylinders; force-
// max submits dir * MaxDistance, otherwise gap - dir * |RefBox travel|; a
// distance limit rejects. CalcVelocity in RMM_Accel adds DeltaVel while the
// clock runs and clears the slide on the crossing frame.
TEST(w1_slide_to_target_arms_and_drives_the_pawn) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* npc = world.spawn(f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn"), nullptr, {}, {300, 0, 0}, {},
                              nullptr, nullptr);
    Object* notify = f->make("Engine.AnimNotify_SlideToTarget", nullptr, "TestSlideToTarget");
    Object* mesh = rig.alice ? get<Object*>(rig.alice, "Mesh") : nullptr;
    CHECK(rig.alice && rig.controller && npc && notify && mesh);
    if (!rig.alice || !rig.controller || !npc || !notify || !mesh) return;
    world.set_object(rig.controller, "TargetingActor", npc);
    const float alice_radius = world.get_float(get<Object*>(rig.alice, "CylinderComponent"), "CollisionRadius");
    const float npc_radius = world.get_float(get<Object*>(npc, "CylinderComponent"), "CollisionRadius");
    const float duration = 0.250067f;
    const Vec3 sampled{0, 24.2f, 0};
    // Force-max lane: 150 along the direction to the NPC.
    put(notify, "MaxDistance", 150.f);
    put_bool(notify, "bSlideToMaxDistance", true);
    put_bool(notify, "bDistanceLimit", false);  // the Attack_1_A instance's value
    CHECK(anim_notify_slide_to_target(world, rig.alice, notify, sampled, duration));
    CHECK(get_bool(rig.alice, "bSlidingToTarget"));
    CHECK_NEAR(world.get_vec(rig.alice, "SlideToTargetDeltaPos").x, 150.f, 1e-3);
    CHECK_NEAR(world.get_vec(rig.alice, "SlideToTargetDeltaVel").x, 150.f / duration, 1e-2);
    CHECK_NEAR(world.get_float(rig.alice, "SlideToTargetDuration"), duration, 1e-6);
    // Gap lane: the clearance gap minus the RefBox travel.
    put(notify, "MaxDistance", 1000.f);
    put_bool(notify, "bSlideToMaxDistance", false);
    CHECK(anim_notify_slide_to_target(world, rig.alice, notify, sampled, duration));
    CHECK_NEAR(world.get_vec(rig.alice, "SlideToTargetDeltaPos").x, 300.f - alice_radius - npc_radius - 24.2f, 1e-2);
    // A distance limit rejects a gap beyond MaxDistance and arms nothing.
    put(notify, "MaxDistance", 100.f);
    put_bool(notify, "bDistanceLimit", true);
    world.set_bool(rig.alice, "bSlidingToTarget", false);
    CHECK(!anim_notify_slide_to_target(world, rig.alice, notify, sampled, duration));
    CHECK(!get_bool(rig.alice, "bSlidingToTarget"));
    // Consumer: two frames of DeltaVel for a 0.04 s slide at 1/30 s.
    world.set_bool(rig.alice, "bSlidingToTarget", true);
    world.set_float(rig.alice, "SlideToTargetDuration", 0.04f);
    world.set_float(rig.alice, "SlideToTargetTimeAccumulated", 0.f);
    world.set_vec(rig.alice, "SlideToTargetDeltaVel", {1000, 0, 0});
    world.set_byte(mesh, "RootMotionMode", 3);
    world.set_byte(mesh, "PreviousRMM", 3);
    world.set_byte(rig.alice, "Physics", 1);
    world.set_vec(rig.alice, "Location", {0, 0, 100});
    tick_pawn(world, rig.alice, 1.f / 30.f);
    CHECK_NEAR(world.get_vec(rig.alice, "Velocity").x, 1000.f, 1e-2);
    CHECK(get_bool(rig.alice, "bSlidingToTarget"));
    tick_pawn(world, rig.alice, 1.f / 30.f);
    CHECK_NEAR(world.get_vec(rig.alice, "Velocity").x, 1000.f, 1e-2);
    CHECK(!get_bool(rig.alice, "bSlidingToTarget"));
    CHECK_EQ(world.get_float(rig.alice, "SlideToTargetDuration"), 0.f);
    tick_pawn(world, rig.alice, 1.f / 30.f);
    CHECK_NEAR(world.get_vec(rig.alice, "Velocity").x, 0.f, 1e-2);
    world.set_byte(mesh, "RootMotionMode", 0);
    world.destroy(npc);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_collision_queries_ignore_deleted_geometry_owners) {
    auto* f = ready();
    if (!f) return;
    auto* owner = f->make("Engine.Actor", nullptr, "DeletedGeometryOwner");
    auto* component = f->make("Engine.BrushComponent", owner, "DeletedGeometryBrush");
    CHECK(owner && component);
    if (!owner || !component) return;
    put_bool(owner, "bCollideActors", true);
    put_bool(owner, "bBlockActors", true);
    put_bool(component, "CollideActors", true);
    put_bool(component, "BlockActors", true);
    put_bool(component, "BlockZeroExtent", true);
    put_bool(component, "BlockNonZeroExtent", true);
    CollisionGeometry geometry;
    geometry.add_box({}, {10, 10, 10}, owner, component, CollisionSource::Brush);
    geometry.finalize();
    const auto trace = [&](const Object* only) {
        return geometry.line_trace({-20, 0, 0}, {20, 0, 0}, {}, only).hit;
    };
    CHECK(trace(nullptr));
    CHECK(trace(component));
    CHECK(geometry.point_check({10, 0, 0}, {1, 1, 1}));
    put_bool(owner, "bDeleteMe", true);
    CHECK(!trace(nullptr));
    CHECK(!trace(component));
    CHECK(!geometry.point_check({10, 0, 0}, {1, 1, 1}));
}

TEST(w1_tv0031_exit_touch_enables_the_live_brush_for_extent_only) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) return;
    const std::string level_name = "Chapter1_W1_VoT_05_S";
    std::string error;
    auto package = Package::load_file(std::string(dir) + "/" + level_name + ".upk", &error);
    CHECK(package);
    if (!package) return;
    Package* cooked = package.get();
    Fixture fixture;
    CHECK(fixture.load(std::move(package)));
    if (!fixture.ok) return;
    World& world = *fixture.world;
    Object* volume = fixture.lk.resolve(cooked, 38);
    Object* brush = fixture.lk.resolve(cooked, 7);
    Object* trigger = fixture.lk.resolve(cooked, 811);
    Object* touch = fixture.lk.resolve(cooked, 698);
    Object* first_gate = fixture.lk.resolve(cooked, 39);
    CHECK(volume && brush && trigger && touch && first_gate);
    if (!volume || !brush || !trigger || !touch || !first_gate) return;

    CHECK(get<Object*>(volume, "BrushComponent") == brush);
    CHECK(!world.get_bool(volume, "bCollideActors"));
    CHECK(!world.get_bool(brush, "CollideActors"));
    // PostBeginPlay enables this actor from bEnabled but retains the brush flags.
    CHECK(world.event(volume, "PostBeginPlay"));
    CHECK(world.get_bool(volume, "bCollideActors"));
    CHECK(!world.get_bool(brush, "CollideActors"));

    CollisionGeometry collision;
    collision.bind_moving_brushes(fixture.lk, level_name);
    CollisionGeometry uncooked;
    CHECK(uncooked.build_level(fixture.lk, level_name, &error));
    const Vec3 start{-147762.453f, -90737.492f, -130570.219f};
    const Vec3 end{start.x - 35.f, start.y - 27.f, start.z};
    const Vec3 extent{24.042f, 24.042f, 79.f};
    const auto hit = [&](Vec3 from, Vec3 to, Vec3 size, const CollisionGeometry* geometry = nullptr) {
        LineTraceQuery query;
        query.context = volume;
        query.accept = [](const void* selected, Object* actor, Object*, CollisionSource) {
            return selected == actor;
        };
        return (geometry ? *geometry : collision).line_trace(from, to, size, nullptr, -2.f, true,
                                    SweepContact::Any, nullptr, &query);
    };
    CHECK(!hit(start, end, extent).hit);
    CHECK(!hit(start, end, extent, &uncooked).hit);

    // TV-0031, different-blocker-after-exit-touch: drive the real touch output.
    Kismet k(fixture.lk, *fixture.vm, world);
    CHECK(k.adopt_sequence(touch->outer, nullptr));
    auto* player = fixture.make("AliceGame.AlicePawn", nullptr, "ExitPlayer");
    CHECK(player);
    if (!player) return;
    CHECK(k.activate_event(touch, trigger, player));
    for (int i = 0; i < 4; ++i) k.tick(1.f / 30.f);
    CHECK_EQ(world.get_byte(volume, "CollisionType"), 6);
    CHECK(world.get_bool(brush, "CollideActors"));
    CHECK(world.get_bool(brush, "BlockNonZeroExtent"));
    CHECK(!world.get_bool(brush, "BlockZeroExtent"));
    CHECK_EQ(world.get_byte(first_gate, "CollisionType"), 0);
    CHECK(hit(start, end, extent).component == brush);
    CHECK(hit(start, end, extent, &uncooked).component == brush);
    CHECK(!hit(start, end, {}).hit);

    // The collider follows the actor. A later trace at the cached position
    // sees only the static level, while the component can block at its new pose.
    Vec3 moved = world.get_vec(volume, "Location");
    moved.z += 5000.f;
    world.set_vec(volume, "Location", moved);
    CHECK(!hit(start, end, extent).hit);
    CHECK(!hit(start, end, extent, &uncooked).hit);
    CHECK(hit({start.x, start.y, start.z + 5000.f}, {end.x, end.y, end.z + 5000.f},
              extent, &uncooked).component == brush);
    CHECK(hit({start.x, start.y, start.z + 5000.f},
              {end.x, end.y, end.z + 5000.f}, extent).component == brush);
    world.set_bool(volume, "bBlockActors", false);
    CHECK(!hit({start.x, start.y, start.z + 5000.f},
               {end.x, end.y, end.z + 5000.f}, extent).hit);

    // Equal hits choose the first export even when linker slots are reversed.
    auto* second_brush = get<Object*>(first_gate, "BrushComponent");
    CHECK(second_brush);
    if (!second_brush) return;
    put_bool(first_gate, "bStatic", false);
    put(second_brush, "Brush", get<Object*>(brush, "Brush"));
    world.set_vec(first_gate, "Location", moved);
    world.set_rot(first_gate, "Rotation", world.get_rot(volume, "Rotation"));
    world.set_float(first_gate, "DrawScale", world.get_float(volume, "DrawScale"));
    world.set_vec(first_gate, "DrawScale3D", world.get_vec(volume, "DrawScale3D"));
    for (auto* gate : {volume, first_gate}) {
        put_bool(gate, "bCollideActors", true);
        put_bool(gate, "bBlockActors", true);
        auto* comp = get<Object*>(gate, "BrushComponent");
        put_bool(comp, "CollideActors", true);
        put_bool(comp, "BlockActors", true);
        put_bool(comp, "BlockNonZeroExtent", true);
    }
    // Streaming can reuse linker slots out of export order. Swap only the
    // iteration slots during binding, then restore ID lookups before tracing.
    auto& slots = const_cast<std::vector<Object*>&>(fixture.lk.objects());
    std::swap(slots[volume->id], slots[first_gate->id]);
    collision.bind_moving_brushes(fixture.lk, level_name);
    std::swap(slots[volume->id], slots[first_gate->id]);
    const Vec3 from{start.x, start.y, start.z + 5000.f};
    const Vec3 to{end.x, end.y, end.z + 5000.f};
    const auto tie = [&] {
        LineTraceQuery query;
        query.context = &level_name;
        query.accept = [](const void* selected, Object* actor, Object*, CollisionSource) {
            return actor && actor->package && actor->package->name() == *static_cast<const std::string*>(selected);
        };
        return collision.line_trace(from, to, extent, nullptr, -2.f, true,
                                    SweepContact::Any, nullptr, &query);
    };
    CHECK(tie().actor == volume);

    // Remove still-live objects to model unload before their storage is freed.
    collision.remove_objects({brush});
    CHECK(!hit(from, to, extent).hit);
    CHECK(tie().actor == first_gate);
    collision.remove_objects({first_gate});
    CHECK(!tie().hit);
}

TEST(w1_jump_rise_applies_launch_velocity_before_falling_physics) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* pawn = f->make("AliceGame.AlicePawn", nullptr, "JumpRisePawn");
    CHECK(pawn);
    if (!pawn) return;

    GeometryCollisionWorld floor;
    floor.geometry.add_box({0, 0, -10}, {100, 100, 10});
    floor.geometry.finalize();
    auto* previous = collision_world();
    set_collision_world(&floor);
    world.set_vec(pawn, "Location", {0, 0, 100});
    CHECK(place_pawn_on_floor(world, pawn));
    const auto start = world.get_vec(pawn, "Location");
    const auto landings = pawn_movement_info(pawn).landings;

    // The properties at the end of the cooked DoJump call, before PlayRise.
    world.set_byte(pawn, "Physics", PHYS_Falling);
    world.set_byte(pawn, "SpecialMove", 3);
    world.set_byte(pawn, "CurrentJumpStatus", 1);
    world.set_vec(pawn, "PendingVelocity", {0, 0, 839.643f});
    world.set_vec(pawn, "Velocity", {});
    CHECK_EQ(tick_pawn(world, pawn, 1.f / 30), 0.f);
    CHECK_EQ(world.get_byte(pawn, "Physics"), PHYS_Falling);
    CHECK_EQ(world.get_vec(pawn, "Location").z, start.z);
    CHECK_EQ(world.get_vec(pawn, "Velocity").z, 0.f);
    CHECK_EQ(pawn_movement_info(pawn).landings, landings);

    // PlayRise copies the pending velocity and advances EMT_Jump to EMT_Rise.
    world.set_vec(pawn, "Velocity", world.get_vec(pawn, "PendingVelocity"));
    world.set_byte(pawn, "CurrentJumpStatus", 2);
    CHECK(tick_pawn(world, pawn, 1.f / 30) > 0.f);
    CHECK(world.get_vec(pawn, "Location").z > start.z);
    CHECK(world.get_vec(pawn, "Velocity").z > 0.f);
    CHECK_EQ(world.get_byte(pawn, "Physics"), PHYS_Falling);
    CHECK_EQ(pawn_movement_info(pawn).landings, landings);

    // A previous jump's PendingVelocity can still be set during an ordinary fall.
    world.set_byte(pawn, "SpecialMove", 0);
    world.set_vec(pawn, "Location", start);
    world.set_vec(pawn, "Velocity", {});
    tick_pawn(world, pawn, 1.f / 30);
    CHECK_EQ(world.get_byte(pawn, "Physics"), PHYS_Walking);
    CHECK_EQ(pawn_movement_info(pawn).landings, landings + 1);
    set_collision_world(previous);
}

TEST(w1_vot05_exit_simple_box_avoids_the_tree_kdop_contact) {
    if (skip_if_no_data()) return;
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    if (!dir) dir = std::getenv("AMR_PACKAGE_DIR");
    if (!dir) {
        std::puts("    SKIP: VoT_05 level package directory is not configured");
        return;
    }
    const std::string level_name = "Chapter1_W1_VoT_05";
    std::string error;
    auto level = Package::load_file(std::string(dir) + "/" + level_name + ".upk", &error);
    CHECK(level);
    if (!level) return;
    Package* cooked = level.get();
    Fixture fixture;
    CHECK(fixture.load(std::move(level)));
    if (!fixture.ok) return;
    Object* tree = fixture.lk.resolve(cooked, 1619);
    CHECK(tree);
    if (!tree) return;

    // Replay contact at f3711. This is a geometry query at the recorded
    // transform. The scene and its collision flags come from the cooked asset.
    const Vec3 start{-147916.500f, -89842.742f, -131055.609f};
    const Vec3 end{start.x, start.y - 19.5f, start.z};
    const float xy_extent = 34.f * 0.70710678f;
    const Vec3 extent{xy_extent, xy_extent, 79.f};
    const bool saved_mode = cooked_collision_flags();
    for (bool use_cooked_flags : {false, true}) {
        set_cooked_collision_flags(use_cooked_flags);
        CollisionGeometry geometry;
        const bool built = geometry.build(fixture.lk, {level_name}, &error);
        CHECK(built);
        if (!built) continue;
        const auto hit = geometry.line_trace(start, end, extent, tree, -2.f, true);
        CHECK_EQ(hit.hit, !use_cooked_flags);
        if (!use_cooked_flags && hit.hit) {
            CHECK(hit.source == CollisionSource::StaticMesh);
            CHECK_EQ(hit.time, 0.f);
        }
    }
    set_cooked_collision_flags(true);
    char path[] = "/tmp/amr-w1-tree-alc3-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd >= 0) {
        close(fd);
        LevelCollisionIdentity identity;
        const bool identified = level_collision_identity(fixture.lk, level_name, "", &identity, &error, nullptr, 3);
        CollisionGeometry packer;
        CollisionGeometry packed;
        const bool loaded = identified &&
            packer.cook_level_instanced(path, fixture.lk, level_name, identity.key, identity.sources, &error) &&
            packed.load_level_cooked(path, fixture.lk, identity.key, identity.sources, &error, 3);
        if (!loaded) std::puts(error.c_str());
        CHECK(loaded);
        if (loaded) {
            CHECK(packed.is_instanced());
            const Vec3 below{-147550.f, -90950.f, -130760.f};
            const Vec3 above{below.x, below.y, -130600.f};
            const auto ceiling = packed.line_trace(below, above, extent, tree, -2.f, true);
            CHECK(ceiling.hit);
            CHECK(ceiling.source == CollisionSource::Convex);
            CHECK(ceiling.normal.z < -.99f);
            CHECK(!packed.line_trace(start, end, extent, tree, -2.f, true).hit);
            LineTraceQuery query;
            query.complex = true;
            const auto complex = packed.line_trace(start, end, extent, tree, -2.f, true,
                                                   SweepContact::Any, nullptr, &query);
            CHECK(complex.hit);
            CHECK(complex.source == CollisionSource::StaticMesh);
            CHECK_EQ(complex.time, 0.f);
        }
        std::remove(path);
    }
    set_cooked_collision_flags(saved_mode);
}

TEST(w1_breakable_damage_types_use_exact_class_membership) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* shell = f->make("AliceGame.GameBreakableActor", nullptr, "DamageTypeShell");
    Class* damage = f->lk.find_class("Engine.DamageType");
    Class* crushed = f->lk.find_class("Engine.DmgType_Crushed");
    CHECK(shell && damage && crushed);
    if (!shell || !damage || !crushed) return;

    auto accepts = [&](Object* damage_type) {
        bool accepted = false;
        CHECK(call(world, shell, "IsValidDamageType", {{arg_object(damage_type)}},
                   nullptr, 0, [&](Function* fn, const uint8_t* parms) {
            accepted = bool_get(fn->return_prop, parms + fn->return_prop->offset);
        }));
        return accepted;
    };
    CHECK(accepts(damage));
    CHECK(accepts(nullptr));
    auto* p = prop(shell, "DamageTypes");
    CHECK(p && p->pk == PropKind::Array);
    if (!p || p->pk != PropKind::Array) return;
    auto& allowed = *reinterpret_cast<ScriptArray*>(shell->props + p->offset);
    array_resize(allowed, 2, sizeof(Object*));
    auto* entries = static_cast<Object**>(allowed.data);
    entries[0] = damage;
    entries[1] = nullptr;
    CHECK(accepts(damage));
    CHECK(!accepts(crushed));
    CHECK(accepts(nullptr));
    array_resize(allowed, 1, sizeof(Object*));
    CHECK(!accepts(nullptr));
}

TEST(w1_breakable_particle_lighting_copies_initialized_channels) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    Object* shell = f->make("AliceGame.GameBreakableActor", nullptr, "ParticleLightingShell");
    Class* emitter_class = f->lk.find_class("Engine.EmitterSpawnable");
    CHECK(shell && emitter_class);
    if (!shell || !emitter_class) return;
    Object* emitter = world.spawn(emitter_class, nullptr, {}, {}, {}, nullptr, nullptr);
    Object* component = emitter ? get<Object*>(emitter, "ParticleSystemComponent") : nullptr;
    CHECK(component);
    if (!component) return;

    auto* source = prop(shell, "ParticleLightingChannels");
    auto* destination = prop(component, "LightingChannels");
    const auto* type = source ? prop_struct_type(source) : nullptr;
    const auto* initialized = type ? type->find_prop(names().make("bInitialized")) : nullptr;
    const auto* static_channel = type ? type->find_prop(names().make("Static")) : nullptr;
    CHECK(source && destination && type && initialized && static_channel);
    if (!source || !destination || !type || !initialized || !static_channel) return;

    auto* from = shell->props + source->offset;
    auto* to = component->props + destination->offset;
    put_bool(shell, "bParticlesAcceptLights", true);
    put_bool(shell, "bParticlesAcceptDynamicLights", false);
    put_bool(component, "bAcceptsLights", false);
    put_bool(component, "bAcceptsDynamicLights", true);
    bool_set(initialized, from + initialized->offset, false);
    bool_set(static_channel, from + static_channel->offset, true);
    bool_set(static_channel, to + static_channel->offset, false);
    CHECK(call(world, shell, "SetParticlesLighting", {{arg_object(emitter)}}));
    CHECK(get_bool(component, "bAcceptsLights"));
    CHECK(!get_bool(component, "bAcceptsDynamicLights"));
    CHECK(bool_get(initialized, from + initialized->offset));
    CHECK(bool_get(initialized, to + initialized->offset));
    CHECK(bool_get(static_channel, to + static_channel->offset));
    world.destroy(emitter);
}

TEST(w1_tv0035_breakable_target_location_uses_live_render_bounds) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* shell = f->make("AliceGame.GameBreakableActor", nullptr, "TargetBoundsShell");
    auto* render = f->make("Engine.DrawSphereComponent", shell, "TargetBoundsRender");
    CHECK(shell && render);
    if (!shell || !render) return;

    const Vec3 position{-152627.59375f, -101765.2265625f, -131295.546875f};
    const Vec3 center{-152625, -101760, -131280};
    world.set_vec(shell, "Location", position);
    world.set_vec(shell, "DrawScale3D", {1, 1, 1});
    world.set_float(shell, "DrawScale", 1.f);
    const auto query = [&](bool request_alternate, Vec3 expected) {
        Vec3 result{};
        CHECK(world.event_parms(shell, "GetTargetLocation", [&](Function* fn, uint8_t* parms) {
            for (const Property* p : fn->own_props)
                if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) &&
                    p->pk == PropKind::Bool) bool_set(p, parms + p->offset, request_alternate);
        }, [&](Function* fn, const uint8_t* parms) {
            if (const auto* p = fn->return_prop) std::memcpy(&result, parms + p->offset, sizeof result);
        }));
        CHECK_NEAR(result.x, expected.x, 1e-5f);
        CHECK_NEAR(result.y, expected.y, 1e-5f);
        CHECK_NEAR(result.z, expected.z, 1e-5f);
    };
    put(shell, "RenderComponent", static_cast<Object*>(nullptr));
    query(true, position);
    put(shell, "RenderComponent", render);
    world.set_vec(render, "Translation", {center.x - position.x, center.y - position.y, center.z - position.z});
    query(false, center);
    const Vec3 published{15, 20, 25};
    put_struct_member(render, "Bounds", "Origin", &published, sizeof published);
    query(false, published);
    const Vec3 zero{};
    const Vec3 extent{8, 8, 8};
    put_struct_member(render, "Bounds", "Origin", &zero, sizeof zero);
    put_struct_member(render, "Bounds", "BoxExtent", &extent, sizeof extent);
    query(false, zero);
    put_struct_member(render, "Bounds", "BoxExtent", &zero, sizeof zero);
    world.set_rot(shell, "Rotation", {0, 16384, 0});
    world.set_float(shell, "DrawScale", 2.f);
    world.set_vec(shell, "PrePivot", {90, 40, 30});
    world.set_vec(render, "Translation", {10, 0, 0});
    put_bool(render, "AbsoluteTranslation", true);
    query(false, {0, 20, 0});
    put_bool(render, "AbsoluteRotation", true);
    put_bool(render, "AbsoluteScale", true);
    query(false, {10, 0, 0});
    const std::vector<uint8_t> before(shell->props, shell->props + shell->cls->props_size);
    CHECK(world.event_parms(shell, "RemoveDecals", {}));
    CHECK(std::memcmp(before.data(), shell->props, before.size()) == 0);
}

TEST(w1_tv0035_cooked_breakable_threshold_is_strict_and_carries_over) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* shell = f->make("AliceGame.GameBreakableActor", nullptr, "ThresholdShell");
    auto* damage_type = f->lk.find_class("Engine.DamageType");
    CHECK(shell && damage_type);
    if (!shell || !damage_type) return;

    auto* steps = prop(shell, "BreakableSteps");
    CHECK(steps);
    if (!steps) return;
    const Struct* type = nullptr;
    auto* row = grow_row(shell->props, steps, 1, &type);
    CHECK(row && type);
    if (!row || !type) return;
    const auto* threshold = type->find_prop(names().make("DamageThreshold"));
    CHECK(threshold);
    if (!threshold) return;

    const auto step = [&](int32_t index) {
        return grow_row(shell->props, steps, index, &type) + threshold->offset;
    };
    float start = 10.f;
    std::memcpy(step(0), &start, sizeof start);
    std::memcpy(step(1), &start, sizeof start);
    put(shell, "CurrentBreakableStep", int32_t(0));
    put_bool(shell, "bHidden", false);
    const auto hit = [&](int32_t packet) {
        return world.event_parms(shell, "TakeDamage", [&](Function* fn, uint8_t* parms) {
            if (const auto* p = fn->find_prop(names().make("Damage")))
                std::memcpy(parms + p->offset, &packet, sizeof packet);
            if (const auto* p = fn->find_prop(names().make("DamageType")))
                std::memcpy(parms + p->offset, &damage_type, sizeof damage_type);
        });
    };
    const auto remaining = [&](int32_t index) {
        float value = 0.f;
        std::memcpy(&value, step(index), sizeof value);
        return value;
    };
    CHECK(hit(0));
    CHECK_EQ(remaining(0), 10.f);
    CHECK(hit(2));
    CHECK_EQ(remaining(0), 8.f);
    CHECK_EQ(remaining(1), 10.f);
    for (int i = 0; i < 4; ++i) CHECK(hit(2));
    CHECK_EQ(remaining(0), 0.f);
    CHECK_EQ(get<int32_t>(shell, "CurrentBreakableStep"), 0);
    CHECK(hit(2));
    CHECK_EQ(get<int32_t>(shell, "CurrentBreakableStep"), 1);
    CHECK_EQ(remaining(1), 8.f);

    auto* player = f->make("AliceGame.AlicePlayerController", nullptr, "BreakableDelayPlayer");
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "BreakableDelayPawn");
    CHECK(player && pawn);
    if (!player || !pawn) return;
    put(player, "MyAlicePawn", pawn);
    put(shell, "APC", player);
    // BreakLastApart's cooked false branch schedules HideAndDestroy.
    put_bool(pawn, "bEnableTargetOnDestroyedActor", false);
    put_bool(shell, "bCollideActors", true);
    put_bool(shell, "bBlockActors", true);
    for (int i = 0; i < 4; ++i) CHECK(hit(2));
    CHECK_EQ(remaining(1), 0.f);
    CHECK(get_bool(shell, "bCollideActors"));
    CHECK(hit(2));
    CHECK_EQ(remaining(1), -2.f);
    CHECK(!get_bool(shell, "bCollideActors"));
    CHECK(!get_bool(shell, "bBlockActors"));
    CHECK(!get_bool(shell, "bHidden"));
    CHECK(get<Object*>(shell, "DropFactory") == nullptr);
    CHECK_NEAR(world.timer_rate(shell, names().make("HideAndDestroy"), shell), 0.1f, 1e-6);
}

static void check_breakable_contact(bool lifetime) {
    if (skip_if_no_data()) return;
    Fixture fixture;
    CHECK(fixture.load());
    if (!fixture.ok) return;
    auto* f = &fixture;
    auto& world = *f->world;
    LockRig rig = lock_rig(*f);
    auto* blade = f->make("AliceGame.VorpalBlade", nullptr, "BreakableContactBlade");
    auto* render = f->make("Engine.DrawBoxComponent", blade, "BreakableContactBounds");
    auto* shell = world.spawn(f->lk.find_class("AliceGame.GameBreakableActor"), nullptr, {},
                              {60, 0, 0}, {}, nullptr, nullptr);
    auto* game = f->make("AliceGame.AliceGameInfo", nullptr, "BreakableContactGame");
    auto* shell_component = shell ? get<Object*>(shell, "CollisionComponent") : nullptr;
    CHECK(rig.alice && rig.controller && blade && render && shell_component && game);
    if (!rig.alice || !rig.controller || !blade || !render || !shell_component || !game) return;

    auto* mesh_class = f->lk.find_class("Engine.StaticMesh");
    auto* mesh = static_cast<Object*>(nullptr);
    Vec3 local_center{}, local_extent{};
    for (auto* object : f->lk.objects()) {
        if (object && object->is_a(mesh_class) && collision_static_mesh_bounds(object, local_center, local_extent) &&
            local_extent.x > 0.f && local_extent.x < 40.f &&
            local_extent.y < 40.f && local_extent.z < 40.f) {
            mesh = object;
            break;
        }
    }
    CHECK(mesh);
    if (!mesh) return;
    put_bool(rig.controller, "bIsPlayer", true);
    put(blade, "Instigator", rig.alice);
    put(blade, "Mesh", render);
    put_bool(blade, "bMeleeWeaponAbility", true);
    put_bool(blade, "bMeleeAttackCollisionTestActive", true);
    put(blade, "WeaponMeleeRange", 300.f);
    auto* assets = prop(blade, "SelfCollisionPhysicsAsset");
    CHECK(assets);
    if (!assets) return;
    auto& array = *reinterpret_cast<ScriptArray*>(blade->props + assets->offset);
    array_resize(array, 0, prop_element_stride(prop_inner(assets)));
    put_bool(shell, "bCollideActors", true);
    put_bool(shell, "bHidden", false);
    put_bool(shell, "bCanBreakByAlice", true);
    put_bool(shell, "bCanBreakByNPC", false);
    put_bool(shell_component, "CollideActors", true);
    world.set_vec(shell, "DrawScale3D", {1, 1, 1});
    world.set_float(shell, "DrawScale", 1.f);
    world.set_vec(shell_component, "Scale3D", {1, 1, 1});
    world.set_float(shell_component, "Scale", 1.f);
    world.set_rot(shell_component, "Rotation", {});
    world.set_vec(shell_component, "Translation", {-local_center.x, -local_center.y, -local_center.z});

    auto* steps = prop(shell, "BreakableSteps");
    const Struct* type = nullptr;
    auto* row = steps ? grow_row(shell->props, steps, 0, &type) : nullptr;
    const auto* threshold = type ? type->find_prop(names().make("DamageThreshold")) : nullptr;
    CHECK(row && threshold);
    if (!row || !threshold) return;
    float remaining = 20.f;
    std::memcpy(row + threshold->offset, &remaining, sizeof remaining);
    const auto hit = [&](float weapon_center, float expected) {
        const Vec3 origin{weapon_center, 0, 0};
        const Vec3 extent{5, 5, 5};
        put_struct_member(render, "Bounds", "Origin", &origin, sizeof origin);
        put_struct_member(render, "Bounds", "BoxExtent", &extent, sizeof extent);
        weapon_melee_tick(world, blade);
        std::memcpy(&remaining, row + threshold->offset, sizeof remaining);
        CHECK_EQ(remaining, expected);
    };
    auto* previous_game = world.get_object(world.world_info(), "Game");
    world.set_object(world.world_info(), "Game", game);
    put(game, "GameDifficulty", 1.f);
    put(game, "AliceWeaponDamageMultiplier", std::array<float, 4>{1.f, 1.f, 1.f, 1.f});
    const ConfigDb config{{ConfigFile{"", "AliceWeapon.ini", "AliceWeapon", {
        ConfigSection{"AliceGame.VorpalBlade", {{"MeleeDamage[0]", "(DamageVelue[0]=5,DamageVelue[1]=5,DamageVelue[2]=5)"}}}
    }}}};
    world.set_game_config(config);
    put(blade, "WeaponLevel", int32_t(1));
    put(blade, "ComboMaxIndex", int32_t(3));
    put(blade, "CurrentComboState", uint8_t(3));
    CHECK(world.is_live(shell));
    CHECK(world.get_object(blade, "Instigator") == rig.alice);
    CHECK(world.get_object(rig.alice, "Controller") == rig.controller);
    CHECK(world.get_bool(rig.controller, "bIsPlayer"));
    CHECK(world.get_bool(shell, "bCanBreakByAlice"));
    int32_t damage = 0;
    CHECK(weapon_melee_damage(world, blade, rig.alice, nullptr, false, &damage));
    CHECK_EQ(damage, 5);
    CHECK(prop(render, "Bounds"));
    const float boundary = 60.f + ((local_center.x - local_extent.x) - local_center.x) - 5.f;
    world.set_object(shell_component, "StaticMesh", nullptr);
    hit(boundary, 20.f);
    world.set_object(shell_component, "StaticMesh", mesh);
    hit(boundary - 1.f, 20.f);
    put_bool(rig.controller, "bIsPlayer", false);
    hit(boundary, 20.f);
    put_bool(rig.controller, "bIsPlayer", true);
    hit(boundary, 15.f);
    auto* clone = f->make("AliceGame.AliceClonePawn", nullptr, "BreakableContactClone");
    CHECK(clone);
    if (clone) {
        put(blade, "Instigator", clone);
        hit(boundary, 10.f);
    }
    CHECK(!get<Object*>(blade, "MeleeAttackActorList") ||
          get<Object*>(blade, "MeleeAttackActorList")->outer != blade);
    if (!lifetime) {
        put(blade, "Instigator", rig.alice);
        put(blade, "CurrentCollisionPhysicsAssetID", int32_t(-1));
        auto* unused_asset = f->make("Engine.PhysicsAsset", nullptr, "UnselectedBreakableAsset");
        CHECK(unused_asset);
        add_object(blade, "SelfCollisionPhysicsAsset", unused_asset);
        world.set_vec(shell, "PrePivot", {10, 0, 0});
        hit(boundary - 10.f, 5.f);
        put_bool(shell_component, "AbsoluteTranslation", true);
        world.set_vec(shell, "Location", {600, 0, 0});
        // Absolute translation discards the parent's translation and pivot.
        hit(boundary - 60.f - 1.f, 5.f);
        hit(boundary - 60.f + 0.1f, 0.f);
        put(blade, "CurrentCollisionPhysicsAssetID", int32_t(100));
        // A selected but unusable asset cannot fall back to component bounds.
        hit(boundary - 60.f + 0.1f, 0.f);
    }
    if (lifetime) {
        auto* second = world.spawn(f->lk.find_class("AliceGame.GameBreakableActor"), nullptr, {},
                                   {600, 0, 0}, {}, nullptr, nullptr);
        auto* second_component = second ? get<Object*>(second, "CollisionComponent") : nullptr;
        auto* next_controller = f->make("AliceGame.AlicePlayerController", nullptr, "ReplacementController");
        CHECK(second_component && next_controller);
        if (!second_component || !next_controller) return;
        put_bool(next_controller, "bIsPlayer", true);
        put_bool(second, "bCollideActors", true);
        put_bool(second, "bCanBreakByAlice", true);
        put_bool(second_component, "CollideActors", true);
        put(second_component, "StaticMesh", mesh);
        world.set_vec(second, "DrawScale3D", {1, 1, 1});
        world.set_float(second, "DrawScale", 1.f);
        world.set_vec(second_component, "Scale3D", {1, 1, 1});
        world.set_float(second_component, "Scale", 1.f);
        world.set_rot(second_component, "Rotation", {});
        world.set_vec(second_component, "Translation", {-local_center.x, -local_center.y, -local_center.z});
        put(blade, "Instigator", rig.alice);

        // A cooked receiver can mutate the world recursively. Bind a fixture
        // receiver with the same reflected parameters to exercise those edits.
        struct DamageCallback {
            Object* pawn;
            Object* blade;
            Object* mesh;
            Object* first;
            Object* next_controller;
            int mode = 0;
            int calls = 0;
            Object* last_instigator = nullptr;
        } callback{rig.alice, blade, render, shell, next_controller};
        static DamageCallback* active = nullptr;
        active = &callback;
        auto* take_damage = f->vm->find_function(shell, names().make("TakeDamage"));
        CHECK(take_damage);
        if (!take_damage) { active = nullptr; return; }
        take_damage->func_flags |= FUNC_Native;
        take_damage->script.clear();
        CHECK(f->vm->register_native("AliceGame.GameBreakableActor.TakeDamage",
            [](Vm& vm, Frame& frame, Object* target, uint8_t*) {
                auto& context = *active;
                ++context.calls;
                (void)vm.get_int(frame);
                context.last_instigator = vm.get_object(frame);
                if (target != context.first) return;
                auto& world = *vm.world;
                if (context.mode == 1) {
                    world.destroy(context.blade);
                } else if (context.mode == 2) {
                    world.destroy(context.pawn);
                } else {
                    world.set_object(context.pawn, "Controller", context.next_controller);
                    world.set_vec(context.pawn, "Location", {600, 0, 0});
                    const Vec3 new_box{600, 0, 0};
                    put_struct_member(context.mesh, "Bounds", "Origin", &new_box, sizeof new_box);
                    world.destroy(target);
                }
            }));
        const auto place_weapon = [&](float x) {
            const Vec3 origin{x, 0, 0};
            put_struct_member(render, "Bounds", "Origin", &origin, sizeof origin);
        };
        place_weapon(boundary);
        weapon_melee_tick(world, blade);
        CHECK_EQ(callback.calls, 2);
        CHECK(callback.last_instigator == next_controller);

        // Both boxes now touch the blade. Losing the weapon or pawn in the
        // first event must prevent dispatch to the next surviving receiver.
        auto* last = world.spawn(f->lk.find_class("AliceGame.GameBreakableActor"), nullptr, {},
                                 {600, 0, 0}, {}, nullptr, nullptr);
        auto* last_component = last ? get<Object*>(last, "CollisionComponent") : nullptr;
        CHECK(last_component);
        if (!last_component) { active = nullptr; return; }
        put(last, "CollisionComponent", second_component);
        put_bool(last, "bCollideActors", true);
        put_bool(last, "bCanBreakByAlice", true);
        world.set_vec(last, "DrawScale3D", {1, 1, 1});
        world.set_float(last, "DrawScale", 1.f);
        callback.first = second;
        place_weapon(600.f);
        callback.calls = 0;
        callback.mode = 1;
        weapon_melee_tick(world, blade);
        CHECK_EQ(callback.calls, 1);
        CHECK(!world.is_live(blade));
        put_bool(blade, "bDeleteMe", false);
        callback.calls = 0;
        callback.mode = 2;
        weapon_melee_tick(world, blade);
        CHECK_EQ(callback.calls, 1);
        CHECK(!world.is_live(rig.alice));
        active = nullptr;
    }
    world.set_object(world.world_info(), "Game", previous_game);
    world.destroy(shell);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_tv0035_vorpal_breakable_contact_requires_inclusive_asset_overlap) {
    check_breakable_contact(false);
}

TEST(w1_breakable_contact_refreshes_after_recursive_damage_events) {
    check_breakable_contact(true);
}

TEST(w1_pawn_sweep_skips_based_descendants_and_safely_normalizes) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    LockRig rig = lock_rig(*f);
    auto* rider = world.spawn(f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn"), nullptr, {},
                              {150, 0, 0}, {}, nullptr, nullptr);
    auto* intermediate = f->make("Engine.Actor", nullptr, "IntermediateBase");
    CHECK(rig.alice && rider && intermediate);
    if (!rig.alice || !rider || !intermediate) return;
    for (auto* pawn : {rig.alice, rider}) {
        put_bool(pawn, "bCollideActors", true);
        put_bool(pawn, "bBlockActors", true);
    }
    CollisionHit hit;
    const auto sweep = [&] { return actor_blocking_sweep(world, rig.alice, {}, {225, 0, 0}, 34, 79, &hit); };
    CHECK(sweep());
    CHECK(hit.actor == rider);
    put(intermediate, "Base", rig.alice);
    put(rider, "Base", intermediate);
    CHECK(!sweep());
    put(rider, "Base", static_cast<Object*>(nullptr));
    world.set_vec(rider, "Location", {});
    CHECK(actor_blocking_sweep(world, rig.alice, {0.00005f, 0, 0}, {-10000, 0, 0}, 34, 79, &hit));
    CHECK_EQ(hit.time, 0.f);
    CHECK_EQ(hit.normal.x, 0.f);
    CHECK_EQ(hit.normal.y, 0.f);
    CHECK_EQ(hit.normal.z, 0.f);
    world.destroy(rider);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_attack5_slide_sweeps_wall_and_pawn) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* grunt = world.spawn(f->lk.find_class("AliceGame.AliceGameDoomGeneralPawn"), nullptr,
                                {}, {175.f, 0.f, 0.f}, {}, nullptr, nullptr);
    Object* mesh = rig.alice ? get<Object*>(rig.alice, "Mesh") : nullptr;
    Object* cylinder = rig.alice ? get<Object*>(rig.alice, "CylinderComponent") : nullptr;
    Object* grunt_cylinder = grunt ? get<Object*>(grunt, "CylinderComponent") : nullptr;
    CHECK(mesh && cylinder && grunt_cylinder);
    if (!mesh || !cylinder || !grunt_cylinder) return;
    const float radius = world.get_float(cylinder, "CollisionRadius");
    const float height = world.get_float(cylinder, "CollisionHeight");
    const float grunt_radius = world.get_float(grunt_cylinder, "CollisionRadius");
    const float grunt_height = world.get_float(grunt_cylinder, "CollisionHeight");
    for (Object* pawn : {rig.alice, grunt}) {
        world.set_bool(pawn, "bCollideActors", true);
        world.set_bool(pawn, "bBlockActors", true);
    }
    world.set_vec(grunt, "Location", {175.f, 0.f, grunt_height});
    world.set_byte(mesh, "RootMotionMode", 3);
    world.set_byte(mesh, "PreviousRMM", 3);

    enum class Obstacle { Wall, Pawn, StepAndPawn };
    for (auto obstacle : {Obstacle::Wall, Obstacle::Pawn, Obstacle::StepAndPawn}) {
        const bool wall = obstacle == Obstacle::Wall;
        GeometryCollisionWorld collision;
        collision.geometry.add_box({0, 0, -10}, {1000, 1000, 10});
        if (wall) collision.geometry.add_box({100, 0, 200}, {1, 200, 200});
        if (obstacle == Obstacle::StepAndPawn)
            collision.geometry.add_box({236, 0, 10}, {180, 200, 10});
        collision.geometry.finalize();
        set_collision_world(&collision);
        world.set_vec(rig.alice, "Location", {0.f, 0.f, height});
        world.set_byte(rig.alice, "Physics", PHYS_Walking);
        world.set_bool(rig.alice, "bSlidingToTarget", true);
        world.set_float(rig.alice, "SlideToTargetDuration", 0.04f);
        world.set_float(rig.alice, "SlideToTargetTimeAccumulated", 0.f);
        world.set_vec(rig.alice, "SlideToTargetDeltaVel", {225.f / 0.04f, 0.f, 0.f});

        // At 30 Hz the first step already exceeds either contact distance.
        // The crossing tick also sweeps the full requested velocity.
        for (int step = 0; step < 2; ++step) tick_pawn(world, rig.alice, 1.f / 30.f);
        const float stop = wall ? 99.f - radius * 0.70710678f
                                : 175.f - grunt_radius - radius * 1.001f;
        CHECK_NEAR(world.get_vec(rig.alice, "Location").x, stop, 0.5f);
        CHECK_NEAR(world.get_vec(rig.alice, "Velocity").x, 0.f, 0.1f);
        CHECK(pawn_movement_info(rig.alice).last_wall_actor == (wall ? nullptr : grunt));
        CHECK(!world.get_bool(rig.alice, "bSlidingToTarget"));
        set_collision_world(nullptr);
    }
    world.destroy(grunt);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_falling_root_motion_sweeps_wall) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* mesh = rig.alice ? get<Object*>(rig.alice, "Mesh") : nullptr;
    Object* cylinder = rig.alice ? get<Object*>(rig.alice, "CylinderComponent") : nullptr;
    CHECK(mesh && cylinder);
    if (!mesh || !cylinder) return;
    GeometryCollisionWorld collision;
    collision.geometry.add_box({100, 0, 200}, {1, 200, 200});
    collision.geometry.finalize();
    set_collision_world(&collision);
    world.set_vec(rig.alice, "Location", {0.f, 0.f, 250.f});
    world.set_byte(rig.alice, "Physics", PHYS_Falling);
    world.set_byte(mesh, "RootMotionMode", 3);
    world.set_byte(mesh, "PreviousRMM", 3);
    const Vec3 delta{225.f, 0.f, 100.f};
    put_struct_member(mesh, "RootMotionDelta", "Translation", &delta, sizeof delta);
    tick_pawn(world, rig.alice, 0.04f);
    const Vec3 location = world.get_vec(rig.alice, "Location");
    const float radius = world.get_float(cylinder, "CollisionRadius");
    CHECK_NEAR(location.x, 99.f - radius * 0.70710678f, 0.5f);
    CHECK(location.z < 250.f);
    CHECK_NEAR(world.get_vec(rig.alice, "Velocity").x, 0.f, 0.1f);
    set_collision_world(nullptr);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

// target-slot-or-stale-delta: no target clears the delta, an actor that fills
// no target slot leaves the previous delta, a matched mesh actor faces its
// stored lock-on point.
TEST(w1_tv0026_target_slot_or_stale_delta) {
    Fixture* f = ready();
    if (!f) return;
    World& world = *f->world;
    LockRig rig = lock_rig(*f);
    Object* other = world.spawn(f->lk.find_class("Engine.Emitter"), nullptr, {}, {-100, 0, 0}, {}, nullptr, nullptr);
    CHECK(rig.alice && rig.controller && rig.delta && other);
    if (!rig.alice || !rig.controller || !rig.delta || !other) return;
    put(rig.controller, "LockonModeDeltaYaw", int32_t(123));
    world.set_object(rig.controller, "TargetingActor", nullptr);
    CHECK_EQ(run_delta(*f, rig), 0);
    put(rig.controller, "LockonModeDeltaYaw", int32_t(123));
    world.set_object(rig.controller, "TargetingActor", other);
    CHECK_EQ(run_delta(*f, rig), 123);
    put_struct_member(rig.controller, "TargetSMAInfo", "Actor", &other, sizeof other);
    const Vec3 point{-100, 0, 0};
    put_struct_member(rig.controller, "TargetSMAInfo", "CollisionLockOnLoc", &point, sizeof point);
    CHECK_EQ(run_delta(*f, rig) & 65535, 32768);
    world.destroy(other);
    world.destroy(rig.controller);
    world.destroy(rig.alice);
}

TEST(w1_streamed_sublevel_reads_shared_mesh_from_cooked_retention) {
    const char* dir = std::getenv("AMR_W1_FIGHT_PACKAGES");
    const char* image = std::getenv("AMR_W1_NATIVE_RETENTION");
    if (!dir || !image || !*image) {
        std::puts("    SKIP: W1 console packages and cooked W1 NRM1 are required");
        return;
    }
    const std::string persistent = "Chapter1_W1_P";
    const std::string sublevel = "Chapter1_W1_Cin_Shrink";
    std::string error;
    NativeRetention manifest;
    const auto opened = manifest.open(image, persistent, error);
    CHECK(opened == NativeRetention::Open::Ready);
    if (opened != NativeRetention::Open::Ready) return;

    Linker lk;
    auto load = [&](const std::string& name, std::string* err) {
        return Package::load_file(std::string(dir) + "/" + name + ".upk", Package::Mode::kStream, err);
    };
    for (const char* n : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                          "AliceGame", "Chapter1_W1_P"}) {
        auto p = load(n, &error);
        CHECK(p && manifest.validate(*p, error));
        if (!p || !manifest.validate(*p, error)) return;
        lk.add_package(std::move(p));
    }
    CHECK(lk.link());
    CHECK(instantiate_all(lk, nullptr));

    Object* cat = lk.find("CH_CheshireCat.SK_CheshireCat");
    CHECK(cat && cat->package && cat->package->name() == "AliceGame");
    if (!cat || !cat->package) return;
    const auto index = size_t(cat->export_index);
    const auto startup_walk = animtree_legacy_level_selection(lk, {persistent});
    CHECK(std::find(startup_walk.begin(), startup_walk.end(), cat) == startup_walk.end());
    CHECK_EQ(cat->package->retained_native_export_bytes(index), size_t(0));

    Vm vm(lk);
    World world(lk, vm);
    const bool adopted = world.adopt_levels({persistent}, &error);
    CHECK(adopted);
    if (!adopted) return;
    Streaming streaming(lk, vm, world);
    streaming.set_loader(load);
    streaming.set_release_packages(true);
    streaming.set_native_retention(&manifest);
    const bool initialized = streaming.initialize({persistent}, &error);
    CHECK(initialized);
    if (!initialized) return;
    for (const auto& p : lk.packages()) manifest.stage(lk, *p);
    streaming.release_package_bytes();
    CHECK(cat->package->released());
    CHECK(cat->package->retained_native_export_bytes(index) > 0);

    const auto before = io_counters();
    (void)take_native_export_errors();
    CHECK(streaming.request(sublevel, true));
    streaming.tick(1);
    CHECK(streaming.level_loaded(sublevel));
    const auto later_walk = animtree_legacy_level_selection(lk, {sublevel});
    CHECK(std::find(later_walk.begin(), later_walk.end(), cat) != later_walk.end());

    SkelMesh decoded;
    CHECK(load_skeletal_mesh(lk, cat, &decoded, &error));
    CHECK(!decoded.bones.empty());
    CHECK_EQ(cat->package->retained_native_export_bytes(index), size_t(0));
    CHECK(take_native_export_errors().empty());
    CHECK_EQ(io_delta(before).native_reopens, uint64_t(0));
}

TEST(w1_tv0030_phat_collision_edits_components_independently) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameDoomGrubPawn", nullptr, "TV0030PhatPawn");
    auto* cylinder = f->make("Engine.CylinderComponent", pawn, "TV0030PhatCylinder");
    auto* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "TV0030PhatMesh");
    CHECK(pawn && cylinder && mesh);
    if (!(pawn && cylinder && mesh)) return;
    put(pawn, "CylinderComponent", cylinder);
    put(pawn, "Mesh", mesh);
    w.set_byte(pawn, "Physics", 2);
    w.set_bool(cylinder, "BlockActors", true);
    w.set_bool(cylinder, "CollideActors", true);
    w.set_bool(mesh, "BlockZeroExtent", false);
    w.set_bool(mesh, "BlockNonZeroExtent", false);
    CHECK(call(w, pawn, "EnableKynapsePawnPhysicalAssetCollision", {}));
    CHECK(!w.get_bool(cylinder, "BlockActors"));
    CHECK(w.get_bool(cylinder, "CollideActors"));
    CHECK(!w.get_bool(mesh, "BlockZeroExtent"));
    CHECK(w.get_bool(mesh, "BlockNonZeroExtent"));
    CHECK_EQ(w.get_byte(pawn, "Physics"), 2);
    put<Object*>(pawn, "CylinderComponent", nullptr);
    w.set_bool(mesh, "BlockNonZeroExtent", false);
    CHECK(call(w, pawn, "EnableKynapsePawnPhysicalAssetCollision", {}));
    CHECK(w.get_bool(mesh, "BlockNonZeroExtent"));
}

TEST(w1_tv0030_shield_rows_require_availability_and_active_state) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameMadcapPawn", nullptr, "TV0030ShieldPawn");
    CHECK(pawn);
    if (!(pawn)) return;
    Struct* rows = nullptr;
    auto* second = link(pawn, "ShieldComponentsArray", 1, &rows);
    CHECK(second && rows);
    if (!(second && rows)) return;
    auto* first = link(pawn, "ShieldComponentsArray", 0, &rows);
    auto* available = member(rows, "bAvaliable");
    auto* active = member(rows, "bInShield");
    CHECK(first && available && active);
    if (!(first && available && active)) return;
    bool_set(available, first + available->offset, true);
    bool_set(available, second + available->offset, false);
    bool_set(active, first + active->offset, false);
    bool_set(active, second + active->offset, true);
    CHECK(!npc_can_shield(w, pawn));
    npc_set_shield_active(w, pawn, -1, true);
    npc_set_shield_active(w, pawn, 2, true);
    CHECK(!npc_can_shield(w, pawn));
    npc_set_shield_active(w, pawn, 1, true);
    CHECK(!bool_get(active, second + active->offset));
    npc_set_shield_active(w, pawn, 0, true);
    CHECK(npc_is_shield_active(w, pawn, 0));
    CHECK(npc_can_shield(w, pawn));
    npc_set_shield_active(w, pawn, 0, false);
    CHECK(!npc_can_shield(w, pawn));
    CHECK(bool_get(available, first + available->offset));
}

TEST(w1_tv0030_grub_root_motion_notify_changes_the_live_mesh_not_actor_physics) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameDoomGrubPawn", nullptr, "TV0030RootPawn");
    auto* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "TV0030RootMesh");
    auto* notify = f->make("AliceGame.AliceAnimNotify_SetRootMotionMode", nullptr, "TV0030RootNotify");
    CHECK(pawn && mesh && notify);
    if (!pawn || !mesh || !notify) return;
    put(pawn, "Mesh", mesh);
    w.set_byte(pawn, "Physics", 1);
    w.set_byte(notify, "NewRMM", 3);
    CHECK(npc_native_notify(w, nullptr, notify));
    CHECK(npc_native_notify(w, pawn, notify));
    CHECK_EQ(w.get_byte(mesh, "RootMotionMode"), 3);
    CHECK_EQ(w.get_byte(pawn, "Physics"), 1);
}

TEST(w1_tv0030_npc_range_socket_draws_only_for_a_multi_entry_interval) {
    static uint32_t draws = 0;
    draws = 0;
    const auto draw = +[]() -> uint32_t { ++draws; return 7; };
    CHECK_EQ(npc_random_range_socket(3, 5, draw), 4);
    CHECK_EQ(draws, 1u);
    CHECK_EQ(npc_random_range_socket(6, 6, draw), 6);
    CHECK_EQ(npc_random_range_socket(9, 3, draw), 9);
    CHECK_EQ(draws, 1u);
}

TEST(w1_tv0030_npc_radius_and_range_notifies_skip_without_inventory) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameEyePotPawn", nullptr, "TV0030RangePawn");
    auto* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "TV0030RangeMesh");
    auto* range = f->make("AliceGame.AliceAnimNotify_NPCRangeFireLauch", nullptr, "TV0030RangeNotify");
    auto* radius = f->make("AliceGame.AliceAnimNotify_TriggerRadiusDamage", nullptr, "TV0030RadiusNotify");
    CHECK(pawn && mesh && range && radius);
    if (!pawn || !mesh || !range || !radius) return;
    put(pawn, "Mesh", mesh);
    put<Object*>(pawn, "InvManager", nullptr);
    auto* cls = f->lk.find_class("AliceGame.NPCWeapon_EyePot_Range");
    put(range, "WeaponClass", cls);
    put(radius, "WeaponClass", cls);
    const auto errors = w.event_errors().size();
    const auto notes = w.notes().size();
    CHECK(npc_native_notify(w, pawn, range));
    CHECK(npc_native_notify(w, pawn, radius));
    CHECK_EQ(w.event_errors().size(), errors);
    CHECK_EQ(w.notes().size(), notes);
}

// Hand-transcribed retail vectors (TV-0046). These invoke the same decisions
// as the live collision and projectile lanes, without requiring the packages.
TEST(w1_tv0046_vorpal_shield_lane) {
    struct Case { std::vector<int> rows; int body; MeleeLane lane; int row; };
    const Case vectors[] = {
        {{0}, 0, MeleeLane::Shield, 0}, // f111-shield-overlap-body-overlap
        {{0}, 1, MeleeLane::Shield, 0}, // f111-shield-overlap-body-miss
        {{0}, 2, MeleeLane::Shield, 0}, // f111-shield-overlap-body-unavailable
        {{1}, 0, MeleeLane::Shield, 0}, // f111-shield-tested-miss-body-overlap
        {{1}, 1, MeleeLane::Neither, -1}, // f111-both-miss
        {{2}, 0, MeleeLane::Body, -1}, // f111-unavailable-shield-body-overlap
        {{2}, 2, MeleeLane::Neither, -1}, // f111-both-unavailable
        {{1, 0, 0}, 0, MeleeLane::Shield, 1}, // f111-first-overlap-wins
        {{1, 1, 2}, 0, MeleeLane::Shield, 1}, // f111-last-usable-miss-wins
        {{2, 2}, 0, MeleeLane::Body, -1}, // f111-no-admitted-shield
    };
    for (const auto& test : vectors) {
        ShieldSelection selected;
        for (size_t i = 0; i < test.rows.size(); ++i)
            if (selected.consider(ShieldTest(test.rows[i]), int32_t(i))) break;
        const auto lane = vorpal_primary_lane(selected.test, ShieldTest(test.body));
        CHECK(lane == test.lane);
        CHECK_EQ(lane == MeleeLane::Shield ? selected.row : -1, test.row);
    }
}

TEST(w1_tv0046_strict_shield_facing_and_effect_admission) {
    CHECK(vorpal_front_angles({32768, 32768, 0}, {}, {}, 45.f, 90.f, 9.9e-05f) == true); // near-coincident-bypasses-angle
    CHECK(vorpal_front_angles({0, 32768, 0}, {}, {}, 45.f, 90.f, 0.000101f) == false); // outside-near-coincident-opposite
    CHECK(vorpal_front_angles({0, 8191, 0}, {}, {}, 45.f, 90.f, 10000.f) == true); // bLocked-yaw-inner
    CHECK(vorpal_front_angles({0, 8192, 0}, {}, {}, 45.f, 90.f, 10000.f) == false); // bLocked-yaw-outer
    CHECK(vorpal_front_angles({16381, 0, 0}, {}, {}, 45.f, 90.f, 10000.f) == true); // bLocked-pitch-inner
    CHECK(vorpal_front_angles({16382, 0, 0}, {}, {}, 45.f, 90.f, 10000.f) == false); // bLocked-pitch-outer
    CHECK(vorpal_front_angles({0, 32768, 0}, {}, {}, 180.f, 180.f, 10000.f) == false); // fallback-directly-behind
    CHECK(vorpal_shield_fx(MeleeLane::Shield, 2, false, 12) == true); // shield-fx-material-dispatch
    CHECK(vorpal_shield_fx(MeleeLane::Shield, 2, true, 12) == false); // shield-fx-suppression
    CHECK(vorpal_shield_fx(MeleeLane::Shield, 2, true, -1) == true); // skip-bit-without-package
    CHECK(vorpal_shield_fx(MeleeLane::Shield, 0, false, -1) == false); // skip-if-aux-returned-zero
    CHECK(vorpal_shield_fx(MeleeLane::Body, 2, false, -1) == false); // body-does-not-play-shield-fx
}

TEST(w1_tv0046_eyepot_trace_and_direct_contact) {
    const auto flat = npc_projectile_trace_init({}, {1400.f, 0.f, 0.f}, {1400.f, 300.f, 0.f}, 1400.f, 4000.f, true);
    CHECK_EQ(flat.destination.x, 1400.f);
    CHECK_EQ(flat.destination.y, 0.f);
    CHECK_EQ(flat.velocity.x, 1400.f);
    CHECK_EQ(flat.acceleration.x, 0.f);
    CHECK_EQ(flat.flight_time, 1.f);
    CHECK_EQ(flat.life_span, 3.f);
    const auto tall = npc_projectile_trace_init({}, {1400.f, 0.f, 0.f}, {1050.f, 300.f, 1400.f}, 1400.f, 4000.f, true);
    CHECK_EQ(tall.destination.x, 1050.f);
    CHECK_EQ(tall.destination.y, 0.f);
    CHECK_EQ(tall.destination.z, 1400.f);
    CHECK(std::abs(tall.velocity.x - 2333.3333f) < .002f);
    CHECK(std::abs(tall.acceleration.x - -2389.3333f) < .002f);
    CHECK(std::abs(tall.acceleration.z - 1792.f) < .002f);
    CHECK_EQ(tall.flight_time, 1.25f);
    CHECK_EQ(tall.life_span, 3.25f);
    CHECK(std::abs(npc_projectile_flight_time(.01f, .02f) - -.01f) < .00001f);
    CHECK(npc_projectile_direct_overlap({}, {20,0,0}, {{12,-2,-1},{18,2,1},true}));
    CHECK(!npc_projectile_direct_overlap({}, {20,0,0}, {{12,1,-1},{18,3,1},true}));
    CHECK_EQ(npc_projectile_direct_damage(8.f, 0, false), 8);
    CHECK_EQ(npc_projectile_direct_damage(8.f, 0, true), 0);
    CHECK(npc_projectile_class_admitted(false, true, true, false));
    CHECK(npc_projectile_class_admitted(false, false, false, true));
    CHECK(!npc_projectile_class_admitted(true, true, true, false));
    CHECK(!npc_projectile_class_admitted(false, false, true, false));
}

TEST(w1_tv0046_shield_box_edge_and_gap) {
    const MeleeBounds blade{{0,0,0},{4,2,2},true};
    CHECK(melee_bounds_overlap(blade, {{4,1,-1},{6,3,1},true}));
    CHECK(!melee_bounds_overlap(blade, {{4.01f,1,-1},{6,3,1},true}));
}

TEST(w1_tv0046_eyepot_component_pose) {
    auto* f = ready();
    if (!f) return;
    auto* pawn = f->make("AliceGame.AliceGameEyePotPawn", nullptr, "TV0046SocketPawn");
    auto* mesh = f->make("Engine.SkeletalMeshComponent", pawn, "TV0046SocketMesh");
    CHECK(pawn && mesh);
    if (!pawn || !mesh) return;
    auto& w = *f->world;
    w.set_vec(pawn, "Location", {100,200,300});
    w.set_rot(pawn, "Rotation", {0,16384,0});
    w.set_float(pawn, "DrawScale", 1.f);
    w.set_vec(pawn, "DrawScale3D", {1,1,1});
    w.set_float(mesh, "Scale", 1.15f);
    w.set_vec(mesh, "Scale3D", {1,1,1});
    Vec3 point{15.71178055f,0,0};
    Vec3 forward{1,0,0};
    CHECK(animtree_component_to_world(w, mesh, pawn, &point));
    CHECK(animtree_component_to_world(w, mesh, pawn, &forward, true));
    CHECK(std::abs(point.x - 100.f) < .0001f && std::abs(point.y - 218.0685476f) < .0001f &&
          std::abs(point.z - 300.f) < .0001f);
    CHECK(std::abs(forward.x) < .0001f && std::abs(forward.y / 1.15f - 1.f) < .0001f &&
          std::abs(forward.z) < .0001f);
}

TEST(w1_tv0046_exact_inventory_class_and_start_fire_veto) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameEyePotPawn", nullptr, "TV0046NotifyPawn");
    auto* inv = f->make("Engine.InventoryManager", pawn, "TV0046Inventory");
    auto* range = f->make("AliceGame.AliceAnimNotify_NPCRangeFireLauch", nullptr, "TV0046RangeNotify");
    auto* exact = f->make("AliceGame.NPCWeapon_EyePot_Range", pawn, "TV0046RangeWeapon");
    auto* wrong = f->make("AliceGame.NPCWeapon_General_Melee_Sharp1", pawn, "TV0046WrongWeapon");
    CHECK(pawn && inv && range && exact && wrong);
    if (!pawn || !inv || !range || !exact || !wrong) return;
    put(range, "WeaponClass", exact->cls);
    put(range, "RangeAttackSocketIndex", int32_t(0));
    put(exact, "CurrentRangeAttackSocketIndex", int32_t(2));
    put(wrong, "CurrentRangeAttackSocketIndex", int32_t(3));
    put(pawn, "InvManager", inv);
    put(inv, "InventoryChain", wrong);
    CHECK(npc_native_notify(w, pawn, range));
    CHECK_EQ(get<int32_t>(wrong, "CurrentRangeAttackSocketIndex"), 3);
    CHECK_EQ(get<int32_t>(exact, "CurrentRangeAttackSocketIndex"), 2);
    put(inv, "InventoryChain", exact);
    put(inv, "Instigator", pawn);
    put(exact, "Instigator", pawn);
    put(pawn, "Weapon", exact);
    w.set_bool(pawn, "bNoWeaponFiring", true);
    const auto actor_count = w.actors().size();
    const auto error_count = w.event_errors().size();
    CHECK(npc_native_notify(w, pawn, range));
    CHECK_EQ(get<int32_t>(exact, "CurrentRangeAttackSocketIndex"), 0);
    CHECK(w.get_object(pawn, "Weapon") == exact);
    CHECK_EQ(w.actors().size(), actor_count);
    CHECK_EQ(w.event_errors().size(), error_count);
}

TEST(w1_tv0046_eyepot_socket_index_draw_count) {
    static unsigned draws;
    draws = 0;
    const auto rng = +[]() -> uint32_t { ++draws; return 7; };
    CHECK_EQ(npc_random_range_socket(2, 2, rng), 2);
    CHECK_EQ(draws, 0u);
    CHECK_EQ(npc_random_range_socket(2, 4, rng), 3);
    CHECK_EQ(draws, 1u);
}

TEST(w1_tv0030_opcode31_updates_all_matching_live_rows) {
    auto* f = ready();
    if (!f) return;
    auto* pawn = f->make("AliceGame.AliceGameMadcapPawn", nullptr, "TV0030DamageRows");
    CHECK(pawn);
    if (!pawn) return;
    auto* prop = member(pawn->cls, "TakeDamageAnimArray");
    const auto* inner = prop_inner(prop);
    auto* type = prop_struct_type(inner);
    CHECK(type);
    if (!type) return;
    auto* array = reinterpret_cast<ScriptArray*>(pawn->props + prop->offset);
    array_resize(*array, 3, prop_element_stride(inner));
    const auto* strength = member(type, "DmgStrength");
    const auto* anim = member(type, "AnimIndex");
    const auto* rotation = member(type, "DamageRotationRate");
    const auto* knockback = member(type, "bKnockBack");
    const auto* physical = member(type, "bPhysicalAnim");
    CHECK(strength && anim && rotation && knockback && physical);
    if (!(strength && anim && rotation && knockback && physical)) return;
    auto get_row = [&](int i) { return static_cast<uint8_t*>(array->data) + size_t(i)*prop_element_stride(inner); };
    for (int i = 0; i < 3; ++i) {
        auto* bytes = get_row(i);
        bytes[strength->offset] = i < 2 ? 2 : 1;
        put_int(bytes + anim->offset, i == 0 ? 5 : i == 1 ? 8 : 9);
        bool_set(knockback, bytes + knockback->offset, i > 0);
        bool_set(physical, bytes + physical->offset, false);
    }
    npc_set_damage_animation(*f->world, pawn, 2, 12, {10,20,30}, true, true);
    for (int i = 0; i < 2; ++i) {
        const auto* bytes = get_row(i);
        int32_t index;
        Rot3 rate;
        std::memcpy(&index, bytes + anim->offset, sizeof index);
        std::memcpy(&rate, bytes + rotation->offset, sizeof rate);
        CHECK_EQ(index, 12);
        CHECK(rate.pitch == 10 && rate.yaw == 20 && rate.roll == 30);
        CHECK(bool_get(knockback, bytes + knockback->offset));
        CHECK(bool_get(physical, bytes + physical->offset));
    }
    int32_t still_light;
    std::memcpy(&still_light, get_row(2) + anim->offset, sizeof still_light);
    CHECK_EQ(still_light, 9);
    npc_set_damage_animation(*f->world, pawn, 1, -1, {10,20,30}, false, true);
    std::memcpy(&still_light, get_row(2) + anim->offset, sizeof still_light);
    CHECK_EQ(still_light, -1);
    CHECK(!bool_get(knockback, get_row(2) + knockback->offset));
    CHECK(bool_get(physical, get_row(2) + physical->offset));
    std::array<std::vector<uint8_t>, 3> saved;
    for (int i = 0; i < 3; ++i) saved[i].assign(get_row(i), get_row(i) + prop_element_stride(inner));
    npc_set_damage_animation(*f->world, pawn, 255, 44, {10,20,30}, true, false);
    CHECK_EQ(array->num, 3);
    for (int i = 0; i < 3; ++i) CHECK(std::memcmp(saved[i].data(), get_row(i), saved[i].size()) == 0);
}

TEST(w1_tv0030_damage_producer_interruption_and_pending_limit) {
    auto* f = ready();
    if (!f) return;
    auto* pawn = f->make("AliceGame.AliceGameEyePotPawn", nullptr, "TV0030ProducerPawn");
    auto* event = f->make("Engine.SeqEvent_AITakeDamage", nullptr, "TV0030ProducerEvent");
    CHECK(pawn && event);
    if (!pawn || !event) return;
    auto& w = *f->world;
    const bool saved = w.get_bool(w.world_info(), "bNPCBlindOn");
    w.set_bool(w.world_info(), "bNPCBlindOn", false);
    CHECK(!kynapse_damage_notification_allowed(w, pawn, 3));
    CHECK(kynapse_damage_notification_allowed(w, pawn, 2));
    auto* property = member(pawn->cls, "GeneratedEvents");
    CHECK(property);
    if (property) {
        auto* events = reinterpret_cast<ScriptArray*>(pawn->props + property->offset);
        array_resize(*events, 1, sizeof(Object*));
        static_cast<Object**>(events->data)[0] = event;
        CHECK(kynapse_damage_notification_allowed(w, pawn, 3));
    }
    w.set_bool(w.world_info(), "bNPCBlindOn", true);
    CHECK(!kynapse_damage_notification_allowed(w, pawn, 2));
    w.set_bool(w.world_info(), "bNPCBlindOn", saved);
    sphinx::MessageLane lane;
    for (int i = 0; i < 20; ++i) CHECK(lane.post_damage(1, {}, 0));
    CHECK(!lane.post_damage(1, {}, 0));
}

TEST(w1_tv0048_madcap_surface_and_radius_admission) {
    const auto a = radius_surface_ray({100,200,300});
    CHECK(a.start.x == 100.f && a.start.y == 200.f && a.start.z == 270.f);
    CHECK(a.end.x == 100.f && a.end.y == 200.f && a.end.z == 330.f);
    CHECK_EQ(a.flags, 0x2886u);
    const auto z = radius_surface_ray({});
    CHECK(z.start.z == -30.f && z.end.z == 30.f);
    const std::pair<const char*,const char*> surfaces[] = {{nullptr,"ground"},{"brush",nullptr},{"rock","stone"},{"floor","brick"}};
    std::vector<std::string> calls;
    for (const auto& pair : surfaces)
        if (radius_surface_effect_admitted(pair.first != nullptr,pair.second != nullptr))
            calls.push_back(std::string(pair.first)+"/"+pair.second);
    CHECK((calls == std::vector<std::string>{"rock/stone","floor/brick"}));
    struct Row {
        bool valid, owner, npc, allow, collision;
        std::optional<int32_t> melee, radius, damage;
        float cooldown, delta_z, extent, raw;
        int32_t npc_override;
    };
    const Row vectors[] = {
        {true, false, false, true, true, 4, std::nullopt, 12, 0.f, 109.f, 79.f, 12.f, 0}, // M06
        {true, false, false, true, true, 4, std::nullopt, std::nullopt, 0.f, 109.01f, 79.f, 12.f, 0}, // M07
        {true, false, true, true, true, std::nullopt, std::nullopt, 0, 0.f, 0.f, 79.f, 12.f, 0}, // M08
        {true, true, true, true, true, std::nullopt, std::nullopt, std::nullopt, 0.f, 0.f, 79.f, 12.f, 0}, // M09
        {true, false, true, false, true, std::nullopt, std::nullopt, std::nullopt, 0.f, 0.f, 79.f, 12.f, 0}, // M10
        {true, false, false, true, true, 1, 0, std::nullopt, -1.f, 0.f, 79.f, 12.f, 0}, // M11
        {true, false, false, true, true, 0, std::nullopt, std::nullopt, 0.f, 0.f, 79.f, 12.f, 0}, // M12
        {true, false, false, true, false, 1, 1, std::nullopt, 0.001f, 500.f, 0.f, 12.f, 0}, // M13
        {true, false, false, true, false, 1, 1, 12, 0.f, 500.f, 0.f, 12.f, 0}, // M14
        {true, false, true, true, true, std::nullopt, std::nullopt, 12, 0.f, 0.f, 79.f, 12.99f, -1}, // M15

    };
    for (const auto& test : vectors) {
        const bool ok = weapon_radius_target_admitted(test.valid, test.owner, test.npc, !test.npc,
            test.allow, test.melee, test.radius, test.cooldown, test.collision, test.delta_z, test.extent, 30.f);
        CHECK(ok == test.damage.has_value());
        if (ok && test.damage) CHECK_EQ(radius_damage_packet(test.raw,test.npc_override,test.npc),*test.damage);
    }
    const auto active = weapon_radius_tick_plan(.2f,.05f);
    CHECK(active.query && !active.reset && std::abs(active.left-.15f) < .000001f);
    const auto end = weapon_radius_tick_plan(.02f,.025f);
    CHECK(end.query && end.reset && end.left == -1.f);
    const auto off = weapon_radius_tick_plan(0.f,.02f);
    CHECK(!off.query && !off.reset && off.left == 0.f);
}

TEST(w1_tv0048_eyepot_tick_pass_and_query_geometry) {
    struct Row { bool instigator, exploding, continue_range; float left, dt;
                 ProjectilePass lane; bool next_continue; float next_left; };
    const Row vectors[] = {
        {true, false, false, 0.1f, 0.02f, ProjectilePass::Range, false, 0.1f}, // E01
        {true, true, true, 0.1f, 0.02f, ProjectilePass::RangeOnce, false, 0.1f}, // E02
        {true, true, false, 0.1f, 0.02f, ProjectilePass::Radius, false, 0.08f}, // E03
        {true, true, false, 0.01f, 0.02f, ProjectilePass::Radius, false, -1.f}, // E04
        {true, true, false, 0.f, 0.02f, ProjectilePass::None, false, -1.f}, // E05
        {false, true, true, 0.1f, 0.02f, ProjectilePass::None, true, 0.1f}, // E06
        {true, true, false, 0.1f, 0.0f, ProjectilePass::Radius, false, 0.1f}, // E07
        {true, true, false, 5e-05f, 6e-05f, ProjectilePass::None, false, -1e-05f}, // E08
        {true, true, false, -1e-05f, .02f, ProjectilePass::None, false, -1.f},

    };
    for (const auto& test : vectors) {
        const auto actual = projectile_radius_tick_plan(test.instigator,test.exploding,test.continue_range,test.left,test.dt);
        CHECK(actual.pass == test.lane && actual.continuation == test.next_continue);
        CHECK(std::abs(actual.left - test.next_left) < .000001f);
    }
    const auto range = projectile_query_sphere(false,{0,0,100},{100,0,100},50.f,200.f);
    const auto area = projectile_query_sphere(true,{0,0,100},{100,0,100},50.f,200.f);
    CHECK(range.center.x == 50.f && range.center.z == 100.f && range.radius == 100.f);
    CHECK(area.center.x == 100.f && area.center.z == 100.f && area.radius == 200.f);
    CHECK(combat_sphere_overlaps(area, {{300,0,100},{301,0,100},true}));
    CHECK(!combat_sphere_overlaps(area, {{300.01f,0,100},{301,0,100},true}));
}

TEST(w1_projectile_wall_impact_consumes_range_continuation_in_same_tick) {
    auto* f = ready();
    if (!f) return;
    auto& world = *f->world;
    auto* shooter = f->make("AliceGame.AliceGameEyePotPawn", nullptr, "RangeOnceShooter");
    auto* shot = f->make("AliceGame.PepperGrinderPrimaryProjectile", nullptr, "RangeOnceShot");
    auto* tracker_class = f->lk.find_class("AliceGame.AttackActorInfo");
    CHECK(shooter && shot && tracker_class);
    if (!shooter || !shot || !tracker_class) return;
    register_npc_projectile_natives(*f->vm);
    world.set_object(shot, "Instigator", shooter);
    auto* tracker = world.new_subobject(tracker_class, shot, nullptr);
    world.set_object(shot, "RangeAttackActorList", tracker);
    world.set_byte(shot, "Physics", 6);
    world.set_bool(shot, "bCollideWorld", true);
    world.set_bool(shot, "bWaitForEffects", true);
    world.set_float(shot, "RadiusDamageTime", .1f);
    world.set_float(shot, "CheckRadius", 50.f);
    world.set_vec(shot, "Velocity", {4000,0,0});
    const Vec3 origin{40000,40000,40000};
    world.set_vec(shot, "LastLocation", origin);
    world.set_vec(shot, "Location", origin);
    std::string why;
    auto* target = world.spawn(f->lk.find_class("AliceGame.AlicePawn"), nullptr, Name{},
                               {40060,40000,40000}, {}, nullptr, &why);
    CHECK(target);
    if (!target) return;
    put(target, "Health", int32_t(50));
    world.set_bool(target, "bCollideActors", true);
    world.set_byte(target, "PawnDamageCollisionModeFilter", 0);
    // Narrow the target so an endpoint-only sweep would miss it.
    auto* cylinder = get<Object*>(target, "CylinderComponent");
    CHECK(cylinder);
    if (!cylinder) return;
    world.set_float(cylinder, "CollisionRadius", 8.f);
    struct Wall final : GeometryCollisionWorld {
        int impacts = 0;
        bool line_trace(const Vec3& start, const Vec3& end, const Vec3&, SweepHit* hit,
                        const Object*, float, bool, SweepContact, const LineTraceQuery*) override {
            if (start.x != 40000.f || end.x < 40100.f) return false;
            ++impacts;
            if (hit) {
                hit->hit = true;
                hit->source = CollisionSource::Bsp;
                hit->location = {40100,40000,40000};
                hit->normal = {-1,0,0};
            }
            return true;
        }
    } wall;
    const auto errors = world.event_errors().size();
    auto* original = collision_world();
    set_collision_world(&wall);
    tick_npc_projectile(world, shot, .05f);
    set_collision_world(original);
    CHECK_EQ(wall.impacts, 1);
    CHECK_EQ(world.event_errors().size(), errors);
    CHECK(world.get_bool(shot, "bInExplodeDamage"));
    CHECK(!world.get_bool(shot, "bNeedRangeAttackWhenExplode"));
    CHECK(world.get_bool(shot, "bAITouch"));  // only the impact segment reaches the target
    CHECK_EQ(world.get_float(shot, "RadiusDamageLeftTime"), .1f);
    CHECK_EQ(world.get_vec(shot, "LastLocation").x, 40100.f);
    world.destroy(target);
}

TEST(w1_tv0048_eyepot_contact_and_momentum) {
    struct Row { bool npc, owner, ignored, valid, allow_npc, overlap, already_hit; Vec3 source,target,momentum;
                 std::optional<int32_t> amount; };
    const Row vectors[] = {
        {false, false, false, true, true, true, false, {100.f,0.f,100.f}, {90.f,0.f,100.f}, {1.f,0.f,0.f}, 8}, // E11
        {false, false, false, true, true, true, false, {100.f,0.f,100.f}, {190.f,0.f,100.f}, {-1.f,0.f,0.f}, 8}, // E12
        {false, false, false, true, true, true, true, {100.f,0.f,100.f}, {110.f,0.f,100.f}, {0.f,0.f,0.f}, std::nullopt}, // E13
        {true, false, false, true, true, true, false, {100.f,0.f,100.f}, {100.f,0.f,100.f}, {0.f,0.f,0.f}, 0}, // E14
        {true, true, false, true, true, true, false, {100.f,0.f,100.f}, {130.f,0.f,100.f}, {0.f,0.f,0.f}, std::nullopt}, // E15
        {true, false, false, true, false, true, false, {100.f,0.f,100.f}, {130.f,0.f,100.f}, {0.f,0.f,0.f}, std::nullopt}, // E16
        {false, false, false, true, true, false, false, {100.f,0.f,100.f}, {100.f,15.f,100.f}, {0.f,0.f,0.f}, std::nullopt}, // E17

    };
    for (const auto& r : vectors) {
        const bool allowed = projectile_contact_admitted(r.valid,r.ignored,r.owner,r.npc,!r.npc,r.allow_npc,
            combat_tracker_admits(r.already_hit ? std::optional<int32_t>(0) : std::nullopt,0.f),r.overlap);
        CHECK(allowed == r.amount.has_value());
        if (!allowed || !r.amount) continue;
        CHECK_EQ(radius_damage_packet(8.f,0,r.npc),*r.amount);
        const auto m = combat_safe_normal({r.source.x-r.target.x,r.source.y-r.target.y,r.source.z-r.target.z});
        CHECK(m.x == r.momentum.x && m.y == r.momentum.y && m.z == r.momentum.z);
    }
}

TEST(w1_tv0048_explosion_flags_and_absolute_bottom) {
    struct Row { bool wall, pepper, pawn, veto, continuation; float left; };
    const Row explosions[] = {
        {true, false, false, false, false, 0.1f}, // E18
        {true, true, false, false, true, 0.1f}, // E19
        {false, false, true, false, false, 0.1f}, // E20
        {false, false, true, true, false, -1.f}, // E21

    };
    for (const auto& r : explosions) {
        const auto plan = projectile_explosion_plan(r.wall,r.pepper,r.pawn,r.veto,.1f);
        CHECK(plan.continuation == r.continuation && plan.left == r.left);
    }
    struct Bottom {
        float pawn;
        std::optional<float> cylinder;
        float height, expected;
        uint8_t physics;
        float trace_z;
    };
    const Bottom bottoms[] = {
        {220.f, 207.f, 79.f, 128.f, 2, 108.f}, // B01
        {220.f, 207.f, 79.f, 128.f, 4, 108.f}, // B02
        {220.f, 207.f, 79.f, 128.f, 1, 28.f}, // B03
        {220.f, std::nullopt, 0.f, 220.f, 1, 120.f}, // B04
        {220.f, 207.f, 39.5f, 167.5f, 1, 67.5f}, // B05
        {220.f, 207.f, -1.f, 208.f, 0, 108.f}, // B06

    };
    for (const auto& r : bottoms) CHECK_EQ(combat_bottom_height(r.pawn,r.cylinder,r.height),r.expected);

    // Let the cooked decal routine choose its ground gap and pass the
    // resulting segment to the trace spy. The native getter is not mocked.
    auto* f = ready();
    if (!f) return;
    auto& vm = *f->vm;
    auto& world = *f->world;
    auto* pawn = f->make("AliceGame.AlicePawn", nullptr, "TV0048BottomPawn");
    auto* cylinder = f->make("Engine.CylinderComponent", pawn, "TV0048BottomCylinder");
    auto* shot = f->make("AliceGame.EyePotProjectile", nullptr, "TV0048BottomProjectile");
    const char* trace = "Engine.Actor.Trace";
    const auto old_trace = vm.native_of(static_cast<Function*>(f->lk.find(trace, "Function")));
    CHECK(pawn && cylinder && shot && old_trace);
    if (!pawn || !cylinder || !shot || !old_trace) return;
    register_npc_projectile_natives(vm);
    put_bool(shot, "bForceTraceGround", true);
    put(shot, "GroundTraceGapForFlyingPawn", 20.f);
    put(shot, "GroundTraceGapForWalkingPawn", 100.f);
    const Vec3 hit{55,75,180};
    for (const auto& r : bottoms) {
        put(pawn, "Location", Vec3{0,0,r.pawn});
        put(pawn, "Physics", r.physics);
        put(pawn, "CylinderComponent", r.cylinder ? cylinder : nullptr);
        put(cylinder, "Translation", Vec3{0,0,r.cylinder.value_or(r.pawn)-r.pawn});
        put(cylinder, "CollisionHeight", r.height);
        GroundCallerCapture capture;
        ground_caller = &capture;
        vm.register_native(trace, trace_test_ground);
        const bool ok = world.event_parms(shot, "SpawnExplosionDecal", [&](Function* fn, uint8_t* parms) {
            if (const auto* p = member(fn, "TargetActor")) put_object(parms+p->offset, pawn);
            if (const auto* p = member(fn, "HitLocation")) std::memcpy(parms+p->offset, &hit, sizeof hit);
        });
        vm.register_native(trace, old_trace);
        ground_caller = nullptr;
        CHECK(ok);
        CHECK_EQ(capture.traces, 1);
        CHECK(capture.start.x == hit.x && capture.start.y == hit.y && capture.start.z == hit.z);
        CHECK(capture.end.x == hit.x && capture.end.y == hit.y);
        CHECK_EQ(capture.end.z, r.trace_z);
    }
}

TEST(w1_tv0048_madcap_notify_existing_fork_and_retained_rumble_float) {
    auto* f = ready();
    if (!f) return;
    auto& w = *f->world;
    auto* pawn = f->make("AliceGame.AliceGameMadcapPawn",nullptr,"TV0048Madcap");
    auto* inv = f->make("Engine.InventoryManager",pawn,"TV0048Inventory");
    auto* mesh = f->make("Engine.SkeletalMeshComponent",pawn,"TV0048Mesh");
    auto* fork = f->make("AliceGame.NPCWeapon_General_Melee_Sharp1",pawn,"TV0048Fork");
    auto* notify = f->make("AliceGame.AliceAnimNotify_TriggerRadiusDamage",nullptr,"TV0048RadiusNotify");
    CHECK(pawn && inv && mesh && fork && notify);
    if (!pawn || !inv || !mesh || !fork || !notify) return;
    put(pawn,"Mesh",mesh);
    put(pawn,"InvManager",inv);
    put(inv,"Instigator",pawn);
    put(notify,"WeaponClass",fork->cls);
    put(notify,"RadiusDamageValue",12.f);
    put(notify,"RadiusDamageTime",.2f);
    put(notify,"RadiusDamageLength",150.f);
    put_bool(notify,"ActivateOnWeaponHit",true);
    w.set_weapon_hit_rumble_damage(pawn,3.f);
    const auto errors = w.event_errors().size();
    CHECK(npc_native_notify(w,pawn,notify)); // M03: empty inventory
    CHECK(!w.get_bool(fork,"bRadiusAttackCollisionTestActive"));
    CHECK_EQ(w.weapon_hit_rumble_damage(pawn),3.f);
    put(inv,"InventoryChain",fork);
    put(pawn,"Weapon",fork);
    put(fork,"Instigator",pawn);
    put(fork,"RadiusAttackLocation",Vec3{100,200,300});
    CHECK(npc_native_notify(w,pawn,notify)); // M01: active
    CHECK(w.get_bool(pawn,"ActivateRumbleOnWeaponHit"));
    CHECK(w.get_bool(fork,"bRadiusAttackCollisionTestActive"));
    CHECK_EQ(w.weapon_hit_rumble_damage(pawn),12.f);
    CHECK_EQ(w.get_vec(fork,"RadiusAttackLocation").z,300.f);
    put_bool(notify,"ActivateOnWeaponHit",false);
    w.set_weapon_hit_rumble_damage(pawn,3.f);
    CHECK(npc_native_notify(w,pawn,notify)); // M02: retains the old value
    CHECK(!w.get_bool(pawn,"ActivateRumbleOnWeaponHit"));
    CHECK(w.get_bool(fork,"bRadiusAttackCollisionTestActive"));
    CHECK_EQ(w.weapon_hit_rumble_damage(pawn),3.f);
    CHECK_EQ(w.event_errors().size(),errors);
}
