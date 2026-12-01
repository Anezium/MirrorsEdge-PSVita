// W1 first-fight path: the Kismet ops and natives the combat-tutorial spawn
// reaches (checkpoint save request, actor factory, FinishSequence outputs,
// Kynapse brain accessors, controller and component natives). Hand-built
// objects over the game's own classes; the persistent London level only
// provides a WorldInfo. Without the user's unpacked packages every case
// prints SKIP and passes.
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/kismet.h"
#include "core/natives_engine.h"
#include "core/natives_kynapse.h"
#include "core/package.h"
#include "core/props.h"
#include "core/vm.h"
#include "core/world.h"
#ifdef AMR_HOST_NAVIGATION
#include "core/player.h"
#include "core/script.h"
#include "core/weapon_contact.h"
#endif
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

    bool load() {
        if (!data_available()) return false;
        for (const char* n : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                              "AliceGame", "Chapter1_L1_P"}) {
            std::string err;
            auto p = Package::load_file(std::string(kDataDir) + "/" + n + ".upk", &err);
            if (!p) return false;
            lk.add_package(std::move(p));
        }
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
          size_t ret_size = 0) {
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
        return false;
    }
    if (ret_out && ret) std::memcpy(ret_out, ret, ret_size);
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

#ifdef AMR_HOST_NAVIGATION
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
    CHECK(call(world, weapon, "SendActiveMeleeAttackMessage", {{
        [](Property* p, uint8_t* at) { std::memset(at, 0, size_t(p->elem_size)); }
    }}));
    CHECK(call(world, weapon, "SendDeactiveMeleeAttackMessage", {{arg_float(0.f)}}));
    CHECK(call(world, weapon, "SendKeyPoseMeleeAttackCollisionMessage", {{arg_float(0.f)}}));
    CHECK_EQ(get<ScriptArray>(weapon, "MeleeAttackMessageArray").num, 3);

    weapon_melee_tick(world, weapon);
    CHECK(!get_bool(weapon, "bMeleeAttackCollisionTestActive"));
    CHECK(get_bool(weapon, "bNeedMeleeAttackCollisionCheckThisFrame"));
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
#endif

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

#ifdef AMR_HOST_NAVIGATION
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
    set_id(first, 9);
    set_id(second, 9);
    CHECK(with_record("IsCurAbilityCamera", second));
    set_id(second, 8);
    CHECK(!with_record("IsCurAbilityCamera", second));
    CHECK(with_record("IsCurAbilityCamera", first));
    CHECK(call(*f->world, pawn, "SetCurAbilityCameraNull", {}));
    CHECK(!with_record("IsCurAbilityCamera", first));
}
#endif
