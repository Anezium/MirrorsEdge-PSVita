// Unit cases for the natives Chapter1_W1 needed: the actor Attached list and
// BasedActors, component detach, the primitive collision notify flag, the
// particle activation/set-template state, the material instance parent and
// parameter natives, dynamic decals, the camera Project native and the morph
// actor's material duplication.
//
// Like test_world_data.cpp they use the user's unpacked packages (kDataDir) for
// the *classes*; every case builds the objects it needs (spawned actors,
// components instantiated from their class defaults) instead of relying on a
// level's content. Without the packages the cases print SKIP and pass.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/props.h"
#include "core/script.h"
#include "core/vm.h"
#include "core/world.h"
#include "test.h"

using namespace amr;

namespace {

const char* kDataDir = "/Users/anezium/vita-j0/madness-spike/amr-data/packages";

bool data_available() {
    std::FILE* f = std::fopen((std::string(kDataDir) + "/Engine.upk").c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

bool skip_if_no_data() {
    if (data_available()) return false;
    std::printf("    SKIP: %s is not present\n", kDataDir);
    return true;
}

struct W1World {
    Linker lk;
    InstanceStats inst;
    std::unique_ptr<Vm> vm;
    std::unique_ptr<World> world;
    std::vector<std::string> levels{"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};
    bool ok = false;
    std::string error;

    bool load() {
        if (!data_available()) return false;
        const char* packages[] = {"Core",     "Engine", "GameFramework", "IpDrv", "GFxUI",
                                  "Kynapse",  "AliceGame", "Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};
        for (const char* name : packages) {
            auto p = Package::load_file(std::string(kDataDir) + "/" + name + ".upk", &error);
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
        if (!world->adopt_levels(levels, &error)) return false;
        ok = true;
        return true;
    }
};

W1World& shared() {
    static W1World w;
    static bool loaded = false;
    if (!loaded) {
        loaded = true;
        w.load();
    }
    return w;
}

// --- caller bytecode (memory layout), as in test_world_data.cpp -------------
struct Caller {
    Linker& lk;
    std::vector<uint8_t> code;
    explicit Caller(Linker& l) : lk(l) {}

    uint32_t id(Object* o) const {
        const std::vector<Object*>& all = lk.objects();
        for (size_t i = 1; i < all.size(); ++i)
            if (all[i] == o) return uint32_t(i);
        return 0;
    }
    Caller& u8(uint8_t v) { code.push_back(v); return *this; }
    Caller& u16(uint16_t v) { uint8_t b[2]; std::memcpy(b, &v, 2); code.insert(code.end(), b, b + 2); return *this; }
    Caller& i32(int32_t v) { uint8_t b[4]; std::memcpy(b, &v, 4); code.insert(code.end(), b, b + 4); return *this; }
    Caller& f32(float v) { uint8_t b[4]; std::memcpy(b, &v, 4); code.insert(code.end(), b, b + 4); return *this; }
    Caller& obj(Object* o) { u8(EX_ObjectConst).i32(int32_t(id(o))).i32(0); return *this; }
    Caller& local(Object* prop) { u8(EX_LocalVariable).i32(int32_t(id(prop))).i32(0); return *this; }
    Caller& inst(Property* prop) { u8(EX_InstanceVariable).i32(int32_t(id(prop))).i32(0); return *this; }
    Caller& function(Object* fn) { u8(EX_FinalFunction).i32(int32_t(id(fn))).i32(0); return *this; }
    Caller& vec(Vec3 v) { u8(EX_VectorConst).f32(v.x).f32(v.y).f32(v.z); return *this; }
    Caller& name(Name n) { u8(EX_NameConst).i32(int32_t(n.index)).i32(n.number); return *this; }
    Caller& float_const(float v) { u8(EX_FloatConst).f32(v); return *this; }
    Caller& int_const(int32_t v) { u8(EX_IntConst).i32(v); return *this; }
    Caller& boolean(bool v) { u8(v ? EX_True : EX_False); return *this; }
    Caller& no_object() { u8(EX_NoObject); return *this; }
    Caller& end_parms() { u8(EX_EndFunctionParms); return *this; }
    Caller& int_one() { u8(EX_IntOne); return *this; }
    Caller& let() { u8(EX_Let); return *this; }
    size_t hole() { size_t at = code.size(); code.push_back(0); code.push_back(0); return at; }
    void patch(size_t at, uint16_t v) { std::memcpy(code.data() + at, &v, 2); }
};

// `ctx` is the object the argument expressions are evaluated on (the script's
// caller); it defaults to `self`. Runtime-created objects are only reachable
// through a property expression, never through an object constant.
bool call_native(Vm& vm, Function* fn, Object* self, const Caller& c, uint8_t* result,
                 std::vector<uint8_t>* locals = nullptr, Object* ctx = nullptr) {
    NativeFn nf = fn ? vm.native_of(fn) : nullptr;
    if (!nf) return false;
    Frame f;
    f.node = fn;
    f.object = ctx ? ctx : self;
    f.code = c.code.data();
    f.code_size = int32_t(c.code.size());
    f.locals = locals ? locals->data() : nullptr;
    nf(vm, f, self, result);
    return true;
}

Function* linker_function(Linker& lk, const char* path) {
    Object* o = lk.find(path);
    return o && o->kind == ObjKind::Function ? static_cast<Function*>(o) : nullptr;
}

Class* linker_class(Linker& lk, const char* path) { return lk.find_class(path); }

// A fresh object of a class, from its class defaults (Vm owns it).
Object* instance(Vm& vm, Linker& lk, const char* class_path) {
    Class* c = linker_class(lk, class_path);
    if (!c || c->intrinsic) return nullptr;  // native-only placeholder classes
    return vm.new_object(c, nullptr, names().make("W1Test"));
}

bool bool_prop(Object* o, const char* name) {
    if (!o || !o->cls || !o->props) return false;
    Property* p = o->cls->find_prop(names().make(name));
    return p && p->pk == PropKind::Bool && bool_get(p, o->props + p->offset);
}
void set_bool_prop(Object* o, const char* name, bool v) {
    if (!o || !o->cls || !o->props) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, v);
}
bool is_ref(PropKind k) {
    return k == PropKind::Object || k == PropKind::Component || k == PropKind::Class;
}
Object* object_prop(Object* o, const char* name) {
    Object* v = nullptr;
    if (!o || !o->cls || !o->props) return nullptr;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && is_ref(p->pk)) std::memcpy(&v, o->props + p->offset, sizeof v);
    return v;
}
void set_object_prop(Object* o, const char* name, Object* v) {
    if (!o || !o->cls || !o->props) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && is_ref(p->pk)) std::memcpy(o->props + p->offset, &v, sizeof v);
}
Property* prop_of(Object* o, const char* name) {
    if (!o || !o->cls) return nullptr;
    return o->cls->find_prop(names().make(name));
}

void set_float_prop(Object* o, const char* name, float v) {
    if (!o || !o->cls || !o->props) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && p->pk == PropKind::Float) std::memcpy(o->props + p->offset, &v, 4);
}

// Appends a component to an actor's Components array (test setup for the
// state the level cook produces).
void push_component(Object* actor, Object* component) {
    Property* ap = actor && actor->cls ? actor->cls->find_prop(names().make("Components")) : nullptr;
    if (!ap || ap->pk != PropKind::Array || !actor->props) return;
    auto* arr = reinterpret_cast<ScriptArray*>(actor->props + ap->offset);
    Property* inner = prop_inner(ap);
    if (!inner || inner->elem_size <= 0) return;
    array_resize(*arr, arr->num + 1, inner->elem_size);
    std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(arr->num - 1) * size_t(inner->elem_size),
                &component, sizeof component);
}

int32_t array_length(Object* o, const char* name) {
    Property* ap = o && o->cls ? o->cls->find_prop(names().make(name)) : nullptr;
    if (!ap || ap->pk != PropKind::Array || !o->props) return -1;
    return reinterpret_cast<ScriptArray*>(o->props + ap->offset)->num;
}

// CameraCache.POV for the Project case.
uint8_t* pov_base(Object* camera) {
    if (!camera || !camera->cls || !camera->props) return nullptr;
    Property* cc = camera->cls->find_prop(names().make("CameraCache"));
    if (!cc || cc->pk != PropKind::Struct || !cc->ref) return nullptr;
    Struct* cache = static_cast<Struct*>(cc->ref);
    Property* povp = cache->find_prop(names().make("POV"));
    if (!povp || povp->pk != PropKind::Struct || !povp->ref) return nullptr;
    return camera->props + cc->offset + povp->offset;
}

uint8_t* pov_field(Object* camera, const char* field) {
    uint8_t* base = pov_base(camera);
    if (!base) return nullptr;
    Property* cc = camera->cls->find_prop(names().make("CameraCache"));
    Struct* cache = static_cast<Struct*>(cc->ref);
    Property* povp = cache->find_prop(names().make("POV"));
    Struct* pov = static_cast<Struct*>(povp->ref);
    Property* p = pov->find_prop(names().make(field));
    return p ? base + p->offset : nullptr;
}

Object* spawn_actor(W1World& r, const char* class_path) {
    Class* c = linker_class(r.lk, class_path);
    if (!c || !r.world) return nullptr;
    std::string why;
    return r.world->spawn(c, nullptr, Name{}, Vec3{0, 0, 0}, Rot3{0, 0, 0}, nullptr, &why);
}

// A stand-in object for an object parameter or property: the asset classes
// (ParticleSystem, Material, StaticMesh) are native-only placeholders in this
// runtime, so an actor object carries the pointer and the property write is
// what the case checks.
Object* payload(W1World& r) { return spawn_actor(r, "Engine.CameraActor"); }

// Counts a BasedActors iteration and keeps the last actor it yielded.
struct IterResult {
    int32_t count = 0;
    Object* last = nullptr;
};

IterResult run_based_actors(W1World& r, Object* self, Class* base) {
    IterResult out;
    Function* iter = linker_function(r.lk, "Engine.Actor.BasedActors");
    Function* add = linker_function(r.lk, "Core.Object.Add_IntInt");
    if (!iter || !add) return out;
    Property* counter = nullptr;
    for (Property* p : add->own_props)
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Int) { counter = p; break; }
    Property* out_prop = nullptr;
    for (Property* p : iter->own_props)
        if ((p->prop_flags & CPF_Parm) && (p->prop_flags & CPF_OutParm) &&
            !(p->prop_flags & CPF_ReturnParm)) { out_prop = p; break; }
    if (!counter || !out_prop) return out;

    Caller c(r.lk);
    c.obj(base).local(out_prop).end_parms();
    const size_t hole = c.hole();
    c.let().local(counter).function(add).local(counter).int_one().end_parms();
    c.u8(EX_IteratorNext);
    c.patch(hole, uint16_t(c.code.size()));
    c.u8(EX_IteratorPop);

    std::vector<uint8_t> locals(64, 0);
    if (!call_native(*r.vm, iter, self, c, nullptr, &locals)) return out;
    std::memcpy(&out.count, locals.data() + counter->offset, 4);
    std::memcpy(&out.last, locals.data() + out_prop->offset, sizeof out.last);
    return out;
}

}  // namespace

// --- Actor.BasedActors ------------------------------------------------------
TEST(w1_based_actors_walks_the_attached_list) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* set_base = linker_function(r.lk, "Engine.Actor.SetBase");
    Class* actor = linker_class(r.lk, "Engine.Actor");
    Class* unrelated = linker_class(r.lk, "Engine.Volume");
    CHECK(set_base != nullptr && actor != nullptr);
    if (!set_base || !actor) return;

    Object* parent = spawn_actor(r, "Engine.CameraActor");
    Object* child = spawn_actor(r, "Engine.AmbientSound");
    Object* stranger = spawn_actor(r, "Engine.CameraActor");
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(parent && child && stranger && ctx);
    if (!parent || !child || !stranger || !ctx) return;
    Property* base_slot = prop_of(ctx, "Base");
    CHECK(base_slot != nullptr);
    if (!base_slot) return;

    // The engine fills the base's Attached list in SetBase.
    set_object_prop(ctx, "Base", parent);
    Caller sb(r.lk);
    sb.inst(base_slot).vec(Vec3{0, 0, 0}).no_object().name(names().make("None")).end_parms();
    CHECK(call_native(vm, set_base, child, sb, nullptr, nullptr, ctx));
    CHECK_EQ(array_length(parent, "Attached"), 1);
    CHECK(object_prop(child, "Base") == parent);

    IterResult all = run_based_actors(r, parent, actor);
    CHECK_EQ(all.count, 1);
    CHECK(all.last == child);

    // A BaseClass filter that the attached actor is not an instance of.
    if (unrelated) {
        IterResult filtered = run_based_actors(r, parent, unrelated);
        CHECK_EQ(filtered.count, 0);
        CHECK(filtered.last == nullptr);
    }

    // A second SetBase moves the actor to the new base's list.
    set_object_prop(ctx, "Base", stranger);
    Caller sb2(r.lk);
    sb2.inst(base_slot).vec(Vec3{0, 0, 0}).no_object().name(names().make("None")).end_parms();
    CHECK(call_native(vm, set_base, child, sb2, nullptr, nullptr, ctx));
    CHECK_EQ(array_length(parent, "Attached"), 0);
    CHECK_EQ(array_length(stranger, "Attached"), 1);
    CHECK_EQ(run_based_actors(r, parent, actor).count, 0);
    CHECK_EQ(run_based_actors(r, stranger, actor).count, 1);
}

// --- Actor.DetachComponent --------------------------------------------------
TEST(w1_detach_component_removes_and_detaches) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* detach = linker_function(r.lk, "Engine.Actor.DetachComponent");
    CHECK(detach != nullptr);
    if (!detach) return;

    Object* actor = spawn_actor(r, "Engine.CameraActor");
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    Object* component = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(actor && ctx && component);
    if (!actor || !ctx || !component) return;
    Property* slot = prop_of(ctx, "Base");
    CHECK(slot != nullptr);
    if (!slot) return;
    set_object_prop(ctx, "Base", component);
    const int32_t components_before = array_length(actor, "Components");
    CHECK(components_before >= 0);
    push_component(actor, component);
    set_object_prop(component, "Owner", actor);
    set_bool_prop(component, "bAttached", true);
    CHECK_EQ(array_length(actor, "Components"), components_before + 1);

    Caller c(r.lk);
    c.inst(slot).end_parms();
    CHECK(call_native(vm, detach, actor, c, nullptr, nullptr, ctx));
    CHECK_EQ(array_length(actor, "Components"), components_before);
    CHECK(object_prop(component, "Owner") == nullptr);
    CHECK(!bool_prop(component, "bAttached"));

    // A component that is not in the list is still detached from its owner.
    Object* other = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(other != nullptr);
    if (!other) return;
    set_object_prop(other, "Owner", actor);
    set_object_prop(ctx, "Base", other);
    Caller c2(r.lk);
    c2.inst(slot).end_parms();
    CHECK(call_native(vm, detach, actor, c2, nullptr, nullptr, ctx));
    CHECK_EQ(array_length(actor, "Components"), components_before);
}

// --- Engine.PrimitiveComponent.SetNotifyRigidBodyCollision ------------------
TEST(w1_set_notify_rigid_body_collision_writes_the_flag) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* notify = linker_function(r.lk, "Engine.PrimitiveComponent.SetNotifyRigidBodyCollision");
    CHECK(notify != nullptr);
    if (!notify) return;
    Object* component = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(component != nullptr);
    if (!component) return;
    CHECK(!bool_prop(component, "bNotifyRigidBodyCollision"));
    Caller on(r.lk);
    on.boolean(true).end_parms();
    CHECK(call_native(vm, notify, component, on, nullptr));
    CHECK(bool_prop(component, "bNotifyRigidBodyCollision"));
    Caller off(r.lk);
    off.boolean(false).end_parms();
    CHECK(call_native(vm, notify, component, off, nullptr));
    CHECK(!bool_prop(component, "bNotifyRigidBodyCollision"));
}

// --- particle activation ----------------------------------------------------
TEST(w1_particle_activate_and_set_active_flags) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* activate = linker_function(r.lk, "Engine.ParticleSystemComponent.ActivateSystem");
    Function* set_active = linker_function(r.lk, "Engine.ParticleSystemComponent.SetActive");
    Function* deactivate = linker_function(r.lk, "Engine.ParticleSystemComponent.DeactivateSystem");
    CHECK(activate && set_active && deactivate);
    if (!activate || !set_active || !deactivate) return;
    Object* psc = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    CHECK(psc != nullptr);
    if (!psc) return;

    // ActivateSystem(bFlagAsJustAttached=true) writes the activation flags.
    set_bool_prop(psc, "bIsActive", false);
    set_bool_prop(psc, "bJustAttached", false);
    set_bool_prop(psc, "bSuppressSpawning", true);
    Caller a(r.lk);
    a.boolean(true).end_parms();
    CHECK(call_native(vm, activate, psc, a, nullptr));
    CHECK(bool_prop(psc, "bIsActive"));
    CHECK(bool_prop(psc, "bJustAttached"));
    CHECK(!bool_prop(psc, "bSuppressSpawning"));
    CHECK(!bool_prop(psc, "bWasDeactivated"));

    // SetActive(false) deactivates only an active system.
    Caller off(r.lk);
    off.boolean(false).end_parms();
    CHECK(call_native(vm, set_active, psc, off, nullptr));
    CHECK(bool_prop(psc, "bSuppressSpawning"));
    CHECK(bool_prop(psc, "bWasDeactivated"));
    CHECK(bool_prop(psc, "bIsActive"));

    // SetActive(true) re-activates it and clears the deactivated flag.
    Caller on(r.lk);
    on.boolean(true).end_parms();
    CHECK(call_native(vm, set_active, psc, on, nullptr));
    CHECK(bool_prop(psc, "bIsActive"));
    CHECK(!bool_prop(psc, "bWasDeactivated"));
    CHECK(!bool_prop(psc, "bSuppressSpawning"));

    // DeactivateSystem writes the same two flags.
    Caller d(r.lk);
    d.end_parms();
    CHECK(call_native(vm, deactivate, psc, d, nullptr));
    CHECK(bool_prop(psc, "bSuppressSpawning"));
    CHECK(bool_prop(psc, "bWasDeactivated"));
}

// --- Emitter.SetTemplate and ParticleSystemComponent.SetTemplate ------------
TEST(w1_emitter_set_template_forwards_to_the_component) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* emitter_set = linker_function(r.lk, "Engine.Emitter.SetTemplate");
    Function* component_set = linker_function(r.lk, "Engine.ParticleSystemComponent.SetTemplate");
    CHECK(emitter_set && component_set);
    if (!emitter_set || !component_set) return;
    Object* emitter = spawn_actor(r, "Engine.Emitter");
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    Object* psc = instance(vm, r.lk, "Engine.ParticleSystemComponent");
    Object* effect = payload(r);
    CHECK(emitter && ctx && psc && effect);
    if (!emitter || !ctx || !psc || !effect) return;
    Property* slot = prop_of(ctx, "Base");
    CHECK(slot != nullptr);
    if (!slot) return;
    set_object_prop(ctx, "Base", effect);
    set_object_prop(emitter, "ParticleSystemComponent", psc);
    set_object_prop(psc, "Template", nullptr);
    set_bool_prop(psc, "bAutoActivate", false);
    set_bool_prop(psc, "bWasCompleted", true);

    Caller c(r.lk);
    c.inst(slot).boolean(true).end_parms();
    CHECK(call_native(vm, emitter_set, emitter, c, nullptr, nullptr, ctx));
    CHECK(object_prop(psc, "Template") == effect);
    CHECK(!bool_prop(psc, "bWasCompleted"));
    CHECK(bool_prop(emitter, "bDestroyOnSystemFinish"));

    // The component entry point takes only the template.
    Caller c2(r.lk);
    c2.no_object().end_parms();
    CHECK(call_native(vm, component_set, psc, c2, nullptr));
    CHECK(object_prop(psc, "Template") == nullptr);
}

// --- material instance parents ---------------------------------------------
TEST(w1_material_set_parent_writes_the_parent) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    struct Pair {
        const char* function;
        const char* class_path;
    } cases[] = {
        {"Engine.MaterialInstanceConstant.SetParent", "Engine.MaterialInstanceConstant"},
        {"Engine.MaterialInstanceTimeVarying.SetParent", "Engine.MaterialInstanceTimeVarying"},
        {"Engine.MaterialInstance.SetParent", "Engine.MaterialInstance"},
    };
    Object* parent = payload(r);
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(parent && ctx);
    if (!parent || !ctx) return;
    Property* slot = prop_of(ctx, "Base");
    CHECK(slot != nullptr);
    if (!slot) return;
    set_object_prop(ctx, "Base", parent);
    int registered = 0;
    for (const Pair& p : cases) {
        Function* fn = linker_function(r.lk, p.function);
        Object* self = instance(vm, r.lk, p.class_path);
        if (!fn || !self) continue;
        ++registered;
        set_object_prop(self, "Parent", nullptr);
        Caller c(r.lk);
        c.inst(slot).end_parms();
        CHECK(call_native(vm, fn, self, c, nullptr, nullptr, ctx));
        CHECK(object_prop(self, "Parent") == parent);
    }
    CHECK_EQ(registered, 3);
}

// --- material parameters ----------------------------------------------------
TEST(w1_material_parameter_natives_consume_and_miss) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* set_scalar =
        linker_function(r.lk, "Engine.MaterialInstanceConstant.SetScalarParameterValue");
    Function* get_scalar = linker_function(r.lk, "Engine.MaterialInterface.GetScalarParameterValue");
    Function* get_texture =
        linker_function(r.lk, "Engine.MaterialInterface.GetTextureParameterValue");
    CHECK(set_scalar && get_scalar && get_texture);
    if (!set_scalar || !get_scalar || !get_texture) return;
    Object* mic = instance(vm, r.lk, "Engine.MaterialInstanceConstant");
    CHECK(mic != nullptr);
    if (!mic) return;

    Caller s(r.lk);
    s.name(names().make("FadeOutAlpha")).float_const(0.25f).end_parms();
    CHECK(call_native(vm, set_scalar, mic, s, nullptr));

    // A material has no parameter set: the lookup reports false and leaves a
    // zero out value.
    Property* out_prop = nullptr;
    for (Property* p : get_scalar->own_props)
        if ((p->prop_flags & CPF_Parm) && (p->prop_flags & CPF_OutParm) &&
            !(p->prop_flags & CPF_ReturnParm)) { out_prop = p; break; }
    CHECK(out_prop != nullptr);
    if (!out_prop) return;
    float value = 42.f;
    std::vector<uint8_t> locals(64, 0);
    std::memcpy(locals.data() + out_prop->offset, &value, 4);
    uint8_t result[8] = {0};
    Caller g(r.lk);
    g.name(names().make("FadeOutTiling")).local(out_prop).end_parms();
    CHECK(call_native(vm, get_scalar, mic, g, result, &locals));
    CHECK(!bool_get(get_scalar->return_prop, result));
    float got = 1.f;
    std::memcpy(&got, locals.data() + out_prop->offset, 4);
    CHECK_NEAR(got, 42.0, 1e-6);
}

// --- Engine.DecalManager.AreDynamicDecalsEnabled ----------------------------
TEST(w1_dynamic_decals_report_enabled) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Function* fn = linker_function(r.lk, "Engine.DecalManager.AreDynamicDecalsEnabled");
    CHECK(fn != nullptr);
    if (!fn) return;
    CHECK(fn->func_flags & FUNC_Static);
    uint8_t result[8] = {0};
    Caller c(r.lk);
    c.end_parms();
    CHECK(call_native(*r.vm, fn, nullptr, c, result));
    CHECK(bool_get(fn->return_prop, result));
}

// --- AliceGame.AlicePlayerCamera.Project ------------------------------------
TEST(w1_camera_project_uses_the_pov_and_screen_extent) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* project = linker_function(r.lk, "AliceGame.AlicePlayerCamera.Project");
    CHECK(project != nullptr);
    if (!project) return;
    Object* camera = instance(vm, r.lk, "AliceGame.AlicePlayerCamera");
    CHECK(camera != nullptr);
    if (!camera) return;
    uint8_t* location = pov_field(camera, "Location");
    uint8_t* rotation = pov_field(camera, "Rotation");
    uint8_t* fov = pov_field(camera, "FOV");
    CHECK(location && rotation && fov);
    if (!location || !rotation || !fov) return;
    Vec3 origin{0, 0, 0};
    Rot3 none{0, 0, 0};
    float fov90 = 90.f;
    std::memcpy(location, &origin, sizeof origin);
    std::memcpy(rotation, &none, sizeof none);
    std::memcpy(fov, &fov90, 4);
    set_float_prop(camera, "ClipX", 960.f);
    set_float_prop(camera, "ClipY", 544.f);

    auto project_point = [&](Vec3 p, float out[4]) {
        std::memset(out, 0, 4 * sizeof(float));
        Caller c(r.lk);
        c.vec(p).end_parms();
        uint8_t result[16] = {0};
        if (call_native(vm, project, camera, c, result)) std::memcpy(out, result, 16);
    };

    // Straight ahead: the screen centre, 100 units in front.
    float centre[4];
    project_point(Vec3{100, 0, 0}, centre);
    CHECK_NEAR(centre[0], 0.0, 1e-3);
    CHECK_NEAR(centre[1], 0.0, 1e-3);
    CHECK_NEAR(centre[3], 100.0, 1e-3);  // w is the view-space distance
    CHECK(centre[2] > 0.f && centre[2] < 1.f);

    // 45 degrees to the right at 90 horizontal FOV: the right screen edge.
    float right[4];
    project_point(Vec3{100, 100, 0}, right);
    CHECK_NEAR(right[0], 480.0, 1e-2);
    CHECK_NEAR(right[1], 0.0, 1e-3);
    // Above the centre line.
    float up[4];
    project_point(Vec3{100, 0, 100}, up);
    CHECK_NEAR(up[0], 0.0, 1e-3);
    CHECK_NEAR(up[1], 480.0, 1e-2);  // 45 degrees reaches the edge on both axes
    // Behind the camera: w turns negative.
    float behind[4];
    project_point(Vec3{-100, 0, 0}, behind);
    CHECK(behind[3] < 0.f);

    // A camera that was never told its viewport size takes the runtime's
    // 960x544 surface, and the script's own ClipX/ClipY thresholds agree.
    set_float_prop(camera, "ClipX", 0.f);
    set_float_prop(camera, "ClipY", 0.f);
    float resized[4];
    project_point(Vec3{100, 100, 0}, resized);
    CHECK_NEAR(resized[0], 480.0, 1e-2);
    Property* clipx = camera->cls->find_prop(names().make("ClipX"));
    Property* clipy = camera->cls->find_prop(names().make("ClipY"));
    CHECK(clipx && clipy);
    if (clipx && clipy) {
        float sx = 0, sy = 0;
        std::memcpy(&sx, camera->props + clipx->offset, 4);
        std::memcpy(&sy, camera->props + clipy->offset, 4);
        CHECK_NEAR(sx, 960.0, 1e-6);
        CHECK_NEAR(sy, 544.0, 1e-6);
    }
}

// --- AliceGame.MorphSkeletalMeshActor.InitDuplicatedMaterial ---------------
TEST(w1_init_duplicated_material_is_idempotent) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* init =
        linker_function(r.lk, "AliceGame.MorphSkeletalMeshActor.InitDuplicatedMaterial");
    CHECK(init != nullptr);
    if (!init) return;
    Object* actor = instance(vm, r.lk, "AliceGame.MorphSkeletalMeshActor");
    CHECK(actor != nullptr);
    if (!actor) return;
    set_bool_prop(actor, "bMorphing", false);
    for (int i = 0; i < 3; ++i) {
        Caller c(r.lk);
        c.end_parms();
        CHECK(call_native(vm, init, actor, c, nullptr));
        CHECK(bool_prop(actor, "bMorphing"));
    }
}

// --- the follow-on engine natives the same W1 startup reaches --------------
TEST(w1_mesh_material_and_static_mesh_natives) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* get = linker_function(r.lk, "Engine.MeshComponent.GetMaterial");
    Function* set_mesh = linker_function(r.lk, "Engine.StaticMeshComponent.SetStaticMesh");
    CHECK(get && set_mesh);
    if (!get || !set_mesh) return;
    Object* component = instance(vm, r.lk, "Engine.StaticMeshComponent");
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(component && ctx);
    if (!component || !ctx) return;
    Property* slot = prop_of(ctx, "Base");
    CHECK(slot != nullptr);
    if (!slot) return;

    // No Materials entry: GetMaterial returns None for any index.
    uint8_t result[16] = {0};
    Caller g(r.lk);
    g.int_const(0).end_parms();
    CHECK(call_native(vm, get, component, g, result));
    CHECK(*reinterpret_cast<Object**>(result) == nullptr);

    Object* mesh = payload(r);
    CHECK(mesh != nullptr);
    if (!mesh) return;
    set_object_prop(ctx, "Base", mesh);
    Caller s(r.lk);
    s.inst(slot).boolean(false).end_parms();
    uint8_t changed[8] = {0};
    CHECK(call_native(vm, set_mesh, component, s, changed, nullptr, ctx));
    CHECK(bool_get(set_mesh->return_prop, changed));
    CHECK(object_prop(component, "StaticMesh") == mesh);

    // Re-setting the same mesh without bForce is a no-op.
    Caller s2(r.lk);
    s2.inst(slot).boolean(false).end_parms();
    uint8_t again[8] = {0};
    CHECK(call_native(vm, set_mesh, component, s2, again, nullptr, ctx));
    CHECK(!bool_get(set_mesh->return_prop, again));
}

TEST(w1_decal_material_and_kactor_phys_material) {
    if (skip_if_no_data()) return;
    W1World& r = shared();
    CHECK(r.ok);
    if (!r.ok) return;
    Vm& vm = *r.vm;
    Function* set_material = linker_function(r.lk, "Engine.DecalComponent.SetDecalMaterial");
    Function* phys = linker_function(r.lk, "Engine.KActor.GetKActorPhysMaterial");
    CHECK(set_material && phys);
    if (!set_material || !phys) return;
    Object* decal = instance(vm, r.lk, "Engine.DecalComponent");
    Object* material = payload(r);
    Object* ctx = spawn_actor(r, "Engine.CameraActor");
    CHECK(decal && material && ctx);
    if (!decal || !material || !ctx) return;
    Property* slot = prop_of(ctx, "Base");
    CHECK(slot != nullptr);
    if (!slot) return;
    set_object_prop(ctx, "Base", material);
    set_object_prop(decal, "DecalMaterial", nullptr);
    Caller c(r.lk);
    c.inst(slot).end_parms();
    CHECK(call_native(vm, set_material, decal, c, nullptr, nullptr, ctx));
    CHECK(object_prop(decal, "DecalMaterial") == material);

    Object* kactor = spawn_actor(r, "Engine.KActor");
    if (!kactor) return;
    uint8_t result[16] = {0};
    Caller p(r.lk);
    p.end_parms();
    CHECK(call_native(vm, phys, kactor, p, result));
    CHECK(*reinterpret_cast<Object**>(result) == nullptr);
}
