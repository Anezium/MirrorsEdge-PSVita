#include "activation_timing.h"
#include "world.h"
#include "animtree.h"
#include "kismet.h"
#include "perf.h"
#include "streaming.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "movement.h"
#include "player.h"

namespace amr {
namespace {

// Native-only Engine.Level has no linked properties in this runtime, but the
// cooked script reads the world through `Outer.WorldInfo`, which the compiler
// emitted as Engine.Actor.WorldInfo (the only WorldInfo property in the
// packages). Give each level object a buffer large enough for that property and
// write the adopted WorldInfo there, so `Outer.WorldInfo.TimeDilation` and
// friends resolve as they do in the engine.
void set_level_world_info(Class* actor_class, Object* level, Object* world_info) {
    if (!level || !level->cls || !actor_class || !world_info) return;
    // Only the native-only Level class needs this: a class with a linked
    // WorldInfo property keeps its own storage.
    if (level->cls->find_prop(names().make("WorldInfo"))) return;
    Property* p = actor_class->find_prop(names().make("WorldInfo"));
    if (!p || p->pk != PropKind::Object) return;
    const int32_t have = std::max(level->cls->props_size, 0);
    const int32_t need = p->offset + int32_t(sizeof(Object*));
    uint8_t* buf = static_cast<uint8_t*>(std::calloc(1, size_t(std::max(have, need))));
    if (!buf) return;
    if (level->props && have > 0) std::memcpy(buf, level->props, size_t(have));
    std::free(level->props);
    level->props = buf;
    std::memcpy(buf + p->offset, &world_info, sizeof world_info);
}

}  // namespace

namespace {
// Parameter block of one host-driven call: events take a float, an object or
// a name, so the block stays on the stack; a large one falls back to a heap
// buffer. Each call owns its frame, so a nested event cannot move a running
// callee's parameters.
struct ParmBuf {
    uint8_t small[256];
    std::vector<uint8_t> heap;
    uint8_t* data = small;
    explicit ParmBuf(int32_t bytes) {
        const size_t need = size_t(std::max(bytes, 16));
        if (need <= sizeof small) {
            std::memset(small, 0, need);
        } else {
            heap.assign(need, 0);
            data = heap.data();
        }
    }
};

// Class ancestry is immutable after linking, so an iterator's per-actor test
// can be bound per (class, base) pair instead of walking the super chain once
// per actor per scan. A destroyed linker frees its classes and a new one can
// reuse those addresses with another layout, so the table never survives a
// generation change.
struct AncestryEntry {
    const Class* cls = nullptr;
    const Class* base = nullptr;
    uint8_t result = 0;
};
AncestryEntry g_ancestry[512];
uint64_t g_ancestry_generation = ~0ull;
}  // namespace

bool class_is_a(const Class* cls, const Class* base) {
    if (!cls || !base) return false;
    const uint64_t generation = linker_generation();
    if (g_ancestry_generation != generation) {
        for (AncestryEntry& e : g_ancestry) e = AncestryEntry{};
        g_ancestry_generation = generation;
    }
    const uintptr_t key = ((uintptr_t(cls) >> 4) * 2654435761u) ^ (uintptr_t(base) >> 4);
    AncestryEntry& e = g_ancestry[(key ^ (key >> 9)) & 511];
    if (e.cls == cls && e.base == base) return e.result != 0;
    bool result = false;
    for (const Class* k = cls; k; k = k->super_class())
        if (k == base) { result = true; break; }
    e.cls = cls;
    e.base = base;
    e.result = result ? 1 : 0;
    return result;
}

World::World(Linker& lk, Vm& vm) : lk_(lk), vm_(vm) {
    actor_class_ = lk.find_class("Engine.Actor");
    pawn_class_ = lk.find_class("Engine.Pawn");
    vm.world = this;
    // The properties the every-actor paths read, resolved once: the class
    // layout never changes after linking. The kind check keeps the fast paths
    // below equivalent to get_bool/get_float (which reject a different kind).
    auto pick = [&](const char* n, PropKind k) {
        Property* p = prop(n);
        return p && p->pk == k ? p : nullptr;
    };
    delete_me_ = pick("bDeleteMe", PropKind::Bool);
    tick_disabled_ = pick("bTickIsDisabled", PropKind::Bool);
    life_span_ = pick("LifeSpan", PropKind::Float);
    timers_prop_ = prop("Timers");
    static_prop_ = pick("bStatic", PropKind::Bool);
    no_delete_prop_ = pick("bNoDelete", PropKind::Bool);
    Object* ts = lk.find("Engine.Actor.TimerData", "ScriptStruct");
    if (ts && ts->kind == ObjKind::ScriptStruct) {
        timer_struct_ = static_cast<Struct*>(ts);
        auto f = [&](const char* n) { return timer_struct_->find_prop(names().make(n)); };
        t_loop_ = f("bLoop");
        t_paused_ = f("bPaused");
        t_func_ = f("FuncName");
        t_rate_ = f("Rate");
        t_count_ = f("Count");
        t_dilation_ = f("TimerTimeDilation");
        t_obj_ = f("TimerObj");
    }
}

// ---------------------------------------------------------------------------
// Property helpers
// ---------------------------------------------------------------------------
Property* World::prop(const char* name) {
    auto it = props_.find(name);
    if (it != props_.end() && it->second.text == name) return it->second.prop;
    Property* p = actor_class_ ? actor_class_->find_prop(names().make(name)) : nullptr;
    props_[name] = PropMemo{name, p};
    return p;
}

uint8_t* World::field(Object* o, const char* name, PropKind kind) {
    Property* p = prop_of(o, name);
    if (!o || !o->props || !p || p->pk != kind) return nullptr;
    return o->props + p->offset;
}

// Engine.Actor's layout is shared by every actor, but properties declared by a
// subclass (Pawn.GroundSpeed, PlayerController.PlayerInput, ...) only exist on
// that class's objects, so look them up on the object's own class. The class
// chain puts a property at the same offset on every class that inherits it.
Property* World::prop_of(Object* o, const char* name) {
    if (perf::on) perf::bump(perf::kPropOf);
    if (!o || !o->cls) return nullptr;
    const size_t slot = (size_t(reinterpret_cast<uintptr_t>(o->cls) >> 4) ^
                         (size_t(reinterpret_cast<uintptr_t>(name) >> 3) * 2654435761u)) &
                        (prop_of_cache_.size() - 1);
    PropOfEntry& e = prop_of_cache_[slot];
    if (e.cls == o->cls && e.name == name && e.text == name) return e.prop;
    Property* p = o->cls->find_prop(names().make(name));
    e.cls = o->cls;
    e.name = name;
    e.text = name;
    e.prop = p;
    return p;
}

bool World::get_bool(Object* o, const char* n) {
    Property* p = prop_of(o, n);
    if (!o || !o->props || !p || p->pk != PropKind::Bool) return false;
    return bool_get(p, o->props + p->offset);
}
void World::set_bool(Object* o, const char* n, bool v) {
    Property* p = prop_of(o, n);
    if (!o || !o->props || !p || p->pk != PropKind::Bool) return;
    bool_set(p, o->props + p->offset, v);
}
uint8_t World::get_byte(Object* o, const char* n) {
    uint8_t* a = field(o, n, PropKind::Byte);
    return a ? *a : 0;
}
void World::set_byte(Object* o, const char* n, uint8_t v) {
    if (uint8_t* a = field(o, n, PropKind::Byte)) *a = v;
}
float World::get_float(Object* o, const char* n) {
    float v = 0;
    if (uint8_t* a = field(o, n, PropKind::Float)) std::memcpy(&v, a, 4);
    return v;
}
void World::set_float(Object* o, const char* n, float v) {
    if (uint8_t* a = field(o, n, PropKind::Float)) std::memcpy(a, &v, 4);
}
Object* World::get_object(Object* o, const char* n) {
    Object* v = nullptr;
    if (uint8_t* a = field(o, n, PropKind::Object)) std::memcpy(&v, a, sizeof v);
    return v;
}
void World::set_object(Object* o, const char* n, Object* v) {
    if (uint8_t* a = field(o, n, PropKind::Object)) std::memcpy(a, &v, sizeof v);
}
Name World::get_name(Object* o, const char* n) {
    Name v;
    if (uint8_t* a = field(o, n, PropKind::Name)) std::memcpy(&v, a, sizeof v);
    return v;
}
void World::set_name(Object* o, const char* n, Name v) {
    if (uint8_t* a = field(o, n, PropKind::Name)) std::memcpy(a, &v, sizeof v);
}
Vec3 World::get_vec(Object* o, const char* n) {
    Vec3 v{};
    if (uint8_t* a = field(o, n, PropKind::Struct)) std::memcpy(&v, a, sizeof v);
    return v;
}
void World::set_vec(Object* o, const char* n, const Vec3& v) {
    if (uint8_t* a = field(o, n, PropKind::Struct)) std::memcpy(a, &v, sizeof v);
}
Rot3 World::get_rot(Object* o, const char* n) {
    Rot3 v{};
    if (uint8_t* a = field(o, n, PropKind::Struct)) std::memcpy(&v, a, sizeof v);
    return v;
}
void World::set_rot(Object* o, const char* n, const Rot3& v) {
    if (uint8_t* a = field(o, n, PropKind::Struct)) std::memcpy(a, &v, sizeof v);
}

bool World::event(Object* o, const char* name, void (*fill)(Function*, uint8_t*, const void*),
                  const void* arg) {
    if (!o) return false;
    Function* fn = vm_.find_function(o, names().make(name));
    if (!fn) return false;
    return dispatch_event(o, fn, name, fill, arg);
}

bool World::dispatch_event(Object* o, Function* fn, const char* name,
                           void (*fill)(Function*, uint8_t*, const void*), const void* arg) {
    ParmBuf parms(fn->props_size);
    if (fill) fill(fn, parms.data, arg);
    bool ok = true;
    try {
        vm_.call(o, fn, parms.data);
    } catch (const VmError& e) {
        ok = false;
        std::string key = std::string(name) + ": " + e.message.substr(0, e.message.find(" in "));
        ++event_errors_[key];
    }
    for (Property* p : fn->own_props)
        if (prop_owns_memory(p)) prop_destroy(p, parms.data + p->offset);
    return ok;
}

bool World::event_parms(Object* o, const char* name,
                        const std::function<void(Function*, uint8_t*)>& fill,
                        const std::function<void(Function*, const uint8_t*)>& read) {
    if (!o) return false;
    Function* fn = vm_.find_function(o, names().make(name));
    if (!fn) return false;
    ParmBuf parms(fn->props_size);
    if (fill) fill(fn, parms.data);
    bool ok = true;
    try {
        vm_.call(o, fn, parms.data);
    } catch (const VmError& e) {
        ok = false;
        std::string key = std::string(name) + ": " + e.message.substr(0, e.message.find(" in "));
        ++event_errors_[key];
    }
    if (ok && read) read(fn, parms.data);
    for (Property* p : fn->own_props)
        if (prop_owns_memory(p)) prop_destroy(p, parms.data + p->offset);
    return ok;
}

static void fill_first_float(Function* fn, uint8_t* parms, const void* arg) {
    for (Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Float) {
            std::memcpy(parms + p->offset, arg, 4);
            return;
        }
}
static void fill_first_object(Function* fn, uint8_t* parms, const void* arg) {
    for (Property* p : fn->own_props)
        if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Object) {
            std::memcpy(parms + p->offset, arg, sizeof(Object*));
            return;
        }
}

// ---------------------------------------------------------------------------
// Level and lifetime
// ---------------------------------------------------------------------------
const std::vector<Class*>& World::actor_classes() const {
    if (actor_classes_.size() != actors_.size()) {
        actor_classes_.resize(actors_.size());
        for (size_t i = 0; i < actors_.size(); ++i)
            actor_classes_[i] = actors_[i] ? actors_[i]->cls : nullptr;
    }
    return actor_classes_;
}

bool World::adopt_levels(const std::vector<std::string>& packages, std::string* err) {
    if (!actor_class_) {
        if (err) *err = "Engine.Actor not loaded";
        return false;
    }
    Class* wi_class = lk_.find_class("Engine.WorldInfo");
    for (const std::string& pkg : packages) {
        for (Object* o : lk_.objects()) {
            if (!o || o->kind != ObjKind::Object || !o->props || !o->package) continue;
            if (o->package->name() != pkg || (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject))) continue;
            if (!o->is_a(actor_class_)) continue;
            if (!world_info_ && wi_class && o->is_a(wi_class)) world_info_ = o;
            actors_.push_back(o);
            actor_class_slots_.clear();
            if (actor_classes_.capacity() < actors_.capacity())
                actor_classes_.reserve(actors_.capacity());
            actor_classes_.push_back(o->cls);
        }
    }
    if (!world_info_) {
        if (err) *err = "no WorldInfo in the level packages";
        return false;
    }
    // ULevel::WorldInfo is a transient native field set at level load; the
    // cooked export leaves it None. Every level object an adopted actor lives
    // in gets the pointer, so `Outer.WorldInfo` reads resolve.
    std::vector<Object*> levels;
    Class* level_class = world_info_->outer ? world_info_->outer->cls : nullptr;
    for (Object* a : actors_) {
        Object* level = a ? a->outer : nullptr;
        if (!level || !level->cls || level == world_info_) continue;
        if (level_class && level->cls != level_class) continue;
        if (std::find(levels.begin(), levels.end(), level) == levels.end()) levels.push_back(level);
    }
    for (Object* level : levels) set_level_world_info(actor_class_, level, world_info_);
    for (Object* a : actors_) set_object(a, "WorldInfo", world_info_);
    return true;
}

void World::begin_play() {
    // The starting LevelStreamingVolumes load their sublevels before the
    // world routes BeginPlay, as the engine's map load does; their actors then
    // take part in the same PreBeginPlay/PostBeginPlay pass.
    streaming_level_start();
    std::vector<Object*> list = actors_;
    for (Object* a : list)
        if (is_live(a)) event(a, "PreBeginPlay");
    for (Object* a : list) {
        if (!is_live(a)) continue;
        event(a, "PostBeginPlay");
        if (is_live(a)) event(a, "SetInitialState");
    }
    kismet_level_start();
    begun_play_ = true;
}

size_t World::adopt_streamed_level(Object* level, const std::vector<Object*>& actors) {
    if (level) set_level_world_info(actor_class_, level, world_info_);
    size_t added = 0;
    for (Object* a : actors) {
        if (!a || !a->props || !a->cls) continue;
        set_object(a, "WorldInfo", world_info_);
        if (std::find(actors_.begin(), actors_.end(), a) != actors_.end()) continue;
        actors_.push_back(a);
        actor_class_slots_.clear();
        if (actor_classes_.capacity() < actors_.capacity()) actor_classes_.reserve(actors_.capacity());
        actor_classes_.push_back(a->cls);
        ++added;
        if (begun_play_) {
            ActivationCounter timer(activation_timing ? &activation_timing->callbacks : nullptr);
            event(a, "PreBeginPlay");
            if (!is_live(a)) continue;
            event(a, "PostBeginPlay");
            if (is_live(a)) event(a, "SetInitialState");
        }
    }
    return added;
}

void World::note_once(const std::string& text) {
    if (notes_.insert(text).second) vm_.log().push_back(text);
}

Object* World::next_actor_of_class(const Class* base, size_t* next) const {
    if (!base) return *next < actors_.size() ? actors_[(*next)++] : nullptr;
    auto it = actor_class_slots_.find(base);
    if (it == actor_class_slots_.end()) {
        std::vector<size_t> slots;
        const auto& classes = actor_classes();
        for (size_t i = 0; i < actors_.size(); ++i)
            if (class_is_a(classes[i], base)) slots.push_back(i);
        it = actor_class_slots_.emplace(base, std::move(slots)).first;
    }
    const auto& slots = it->second;
    auto found = std::lower_bound(slots.begin(), slots.end(), *next);
    if (found == slots.end()) { *next = actors_.size(); return nullptr; }
    *next = *found + 1;
    return actors_[*found];
}

bool World::is_live(const Object* a) const {
    if (!a || !a->props) return false;
    return !(delete_me_ && bool_get(delete_me_, a->props + delete_me_->offset));
}

Object* World::game_engine() {
    if (!game_engine_) {
        Class* c = lk_.find_class("AliceGame.AliceGameEngine");
        if (!c) c = lk_.find_class("Engine.GameEngine");
        if (c && !c->intrinsic) game_engine_ = vm_.new_object(c, nullptr, names().make("GameEngine"));
    }
    return game_engine_;
}

Object* World::spawn(Class* cls, Object* owner, Name tag, const Vec3& loc, const Rot3& rot,
                     Object* tmpl, std::string* why) {
    auto refuse = [&](const char* m) -> Object* {
        if (why) *why = m;
        return nullptr;
    };
    if (!cls || cls->kind != ObjKind::Class) return refuse("no class");
    bool is_actor = false;
    for (Class* c = cls; c; c = c->super_class()) is_actor |= c == actor_class_;
    if (!is_actor) return refuse("not an actor class");
    if (cls->class_flags & 0x00000001u) return refuse("abstract class");  // CLASS_Abstract
    Object* defaults = cls->cdo;
    if (!defaults || !defaults->props) return refuse("class has no defaults");
    if (begun_play_ && (get_bool(defaults, "bStatic") || get_bool(defaults, "bNoDelete")))
        return refuse("class is bStatic or bNoDelete");
    if (tmpl && tmpl->cls != cls) return refuse("template class does not match");

    Object* a = vm_.new_object(cls, world_info_ ? world_info_->outer : nullptr, Name{});
    if (a->name.none())
        a->name = names().make(names().str(cls->name) + "_" + std::to_string(spawn_count_++));
    // Core.Object.Outer is a separate script property; Vm::new_object sets the
    // C++ outer used for paths only. The cooked script reads `Outer` (e.g.
    // PlayerInput.Outer.HandleWalking), so keep the two in step here.
    if (a->props) {
        if (Property* op = cls->find_prop(names().make("Outer")))
            if (op->pk == PropKind::Object) {
                Object* outer = a->outer;
                std::memcpy(a->props + op->offset, &outer, sizeof outer);
            }
    }
    if (tmpl && tmpl->props) {
        for (Property* p : cls->all_props) prop_copy(p, a->props + p->offset, tmpl->props + p->offset);
        a->archetype = tmpl;
    }
    if (get_name(a, "Tag").none()) set_name(a, "Tag", tag.none() ? cls->name : tag);
    if (!tag.none()) set_name(a, "Tag", tag);
    set_float(a, "CreationTime", float(time_));
    set_object(a, "WorldInfo", world_info_);
    set_vec(a, "Location", loc);
    set_rot(a, "Rotation", rot);
    actors_.push_back(a);
    actor_class_slots_.clear();
    // Grow with actors_ so a burst of spawns reallocates the class list no
    // more often than the actor list it shadows.
    if (actor_classes_.capacity() < actors_.capacity()) actor_classes_.reserve(actors_.capacity());
    actor_classes_.push_back(a->cls);
    if (owner) {
        set_object(a, "Owner", owner);
        event(owner, "GainedChild", fill_first_object, &a);
    }
    if (begun_play_) {
        event(a, "PreBeginPlay");
        if (!is_live(a)) return refuse("destroyed in PreBeginPlay");
        event(a, "PostBeginPlay");
        if (!is_live(a)) return refuse("destroyed in PostBeginPlay");
        event(a, "SetInitialState");
    }
    return a;
}

bool World::destroy(Object* a) {
    if (!a || !a->props) return false;
    if (!is_live(a)) return true;
    auto flag = [&](Property* p) {
        return p && bool_get(p, a->props + p->offset);
    };
    if (flag(static_prop_) || flag(no_delete_prop_)) return false;
    event(a, "Destroyed");
    if (Object* owner = get_object(a, "Owner")) event(owner, "LostChild", fill_first_object, &a);
    set_bool(a, "bDeleteMe", true);
    clear_all_timers(a, nullptr);
    // actors_ never holds an object twice, so one slot leaves both lists.
    const size_t at = size_t(std::find(actors_.begin(), actors_.end(), a) - actors_.begin());
    if (at < actors_.size() && actor_classes_.size() == actors_.size())
        actor_classes_.erase(actor_classes_.begin() + std::ptrdiff_t(at));
    actor_class_slots_.clear();
    actors_.erase(std::remove(actors_.begin(), actors_.end(), a), actors_.end());
    return true;
}

// ---------------------------------------------------------------------------
// Tick
// ---------------------------------------------------------------------------
void World::set_world_time(float dt) {
    time_ += dt;
    if (!world_info_) return;
    set_float(world_info_, "TimeSeconds", float(time_));
    set_float(world_info_, "RealTimeSeconds", float(time_));
    set_float(world_info_, "DeltaSeconds", dt);
}

void World::tick(float dt) {
    perf::TickProbeScope tick_probe;
    perf::TickAllocScope tick_allocations;
    perf::Zone tick_zone(perf::kTick);
    ++frame_;
    // The engine updates streaming requests before the actor ticks: a level
    // requested last frame is loaded and its actors join the world here.
    {
        perf::Zone z(perf::kStreaming);
        streaming_tick(frame_);
    }
    set_world_time(dt);
    // One snapshot per frame, as before; the buffer is reused so a tick does
    // not allocate it again.
    {
    perf::ExclusiveZone iteration(perf::kActorIteration);
    tick_list_ = actors_;
    for (Object* a : tick_list_) {
        if (!is_live(a)) continue;
        const bool ticking = !(tick_disabled_ && a->props &&
                               bool_get(tick_disabled_, a->props + tick_disabled_->offset));
        if (ticking) {
            perf::Zone z(perf::kActorEvents);
            const auto target = vm_.tick_target(a);
            if (target.fn && !target.empty)
                dispatch_event(a, target.fn, "Tick", fill_first_float, &dt);
        }
        if (!is_live(a)) continue;
        // APawn's Tick override runs the pawn physics after the script Tick
        // event and before the state code, as AActor::TickAuthoritative does.
        if (ticking && pawn_class_) {
            auto it = is_pawn_.find(a->cls);
            bool pawn;
            if (it == is_pawn_.end()) {
                pawn = a->is_a(pawn_class_);
                is_pawn_.emplace(a->cls, pawn);
            } else {
                pawn = it->second;
            }
            if (pawn) {
                perf::Zone z(perf::kPawn);
                tick_pawn(*this, a, dt);
            }
        }
        if (!is_live(a)) continue;
        try {
            perf::Zone z(perf::kState);
            vm_.process_state(a, dt);
        } catch (const VmError& e) {
            ++event_errors_["state code: " + e.message.substr(0, e.message.find(" in "))];
            vm_.state_of(a).code_offset = -1;
        }
        if (!is_live(a)) continue;
        {
            perf::Zone z(perf::kTimers);
            update_timers(a, dt);
        }
        if (!is_live(a)) continue;
        float life = 0.f;
        if (life_span_ && a->props) std::memcpy(&life, a->props + life_span_->offset, 4);
        if (life != 0.f) {
            life -= dt;
            std::memcpy(a->props + life_span_->offset, &life, 4);
            if (life <= 0.0001f) destroy(a);
        }
    }
    }
    // The local player's PlayerTick runs after the world's actor ticks: the
    // viewport tick drives it, and the move it produces is integrated by the
    // next frame's pawn physics. Engine.PlayerController.PlayerTick reads the
    // input and writes Pawn.Acceleration through PlayerMove/ProcessMove.
    if (local_player_) {
        perf::Zone z(perf::kPlayer);
        local_player_->tick(dt);
    }
    {
        perf::Zone z(perf::kAnimTree);
        animtree_world_tick(*this, dt);
    }
    {
        perf::Zone z(perf::kKismet);
        kismet_tick(dt);
    }
}

// AActor::UpdateTimers.
void World::update_timers(Object* actor, float dt) {
    Property* tp = timers_prop_;
    if (!tp || !timer_struct_ || !actor->props) return;
    auto* arr = reinterpret_cast<ScriptArray*>(actor->props + tp->offset);
    const int32_t es = tp->ref ? static_cast<Property*>(tp->ref)->elem_size : 0;
    if (arr->num == 0 || es == 0) return;
    auto el = [&](int32_t i) { return static_cast<uint8_t*>(arr->data) + i * es; };
    auto getf = [](uint8_t* e, Property* p) { float v; std::memcpy(&v, e + p->offset, 4); return v; };
    auto setf = [](uint8_t* e, Property* p, float v) { std::memcpy(e + p->offset, &v, 4); };
    auto remove_at = [&](int32_t i) {
        std::memmove(el(i), el(i + 1), size_t((arr->num - i - 1) * es));
        array_resize(*arr, arr->num - 1, es);
    };
    for (int32_t i = 0; i < arr->num; ++i)
        if (!bool_get(t_paused_, el(i) + t_paused_->offset))
            setf(el(i), t_count_, getf(el(i), t_count_) + dt * getf(el(i), t_dilation_));
    for (int32_t i = 0; i < arr->num && is_live(actor); ++i) {
        Object* obj;
        std::memcpy(&obj, el(i) + t_obj_->offset, sizeof obj);
        const float rate = getf(el(i), t_rate_);
        const float count = getf(el(i), t_count_);
        if (rate == 0.f || !obj) {
            remove_at(i--);
            continue;
        }
        if (!(rate < count)) continue;
        const bool loop = bool_get(t_loop_, el(i) + t_loop_->offset);
        int32_t calls = loop ? int32_t(count / rate) : 1;
        Name func;
        std::memcpy(&func, el(i) + t_func_->offset, sizeof func);
        Function* fn = vm_.find_function(obj, func);
        bool remove = !fn || !loop;
        if (!fn) ++event_errors_["timer function not found: " + names().str(func)];
        if (!remove) setf(el(i), t_count_, count - float(calls) * rate);
        if (fn) {
            while (calls-- > 0) {
                ParmBuf parms(fn->props_size);
                try {
                    vm_.call(obj, fn, parms.data);
                } catch (const VmError& e) {
                    ++event_errors_["timer " + names().str(func) + ": " +
                                    e.message.substr(0, e.message.find(" in "))];
                }
                if (!is_live(actor)) return;
                if (i >= arr->num) break;  // the callee shrank the array
                if (getf(el(i), t_rate_) == 0.f) { remove = true; break; }
                if (getf(el(i), t_count_) == 0.f) remove = false;  // re-armed by SetTimer
            }
        }
        if (remove && i < arr->num) remove_at(i--);
    }
}

// ---------------------------------------------------------------------------
// Timers API (AActor::SetTimer and friends)
// ---------------------------------------------------------------------------
void World::set_timer(Object* actor, float rate, bool loop, Name func, Object* obj) {
    Property* tp = timers_prop_;
    if (!tp || !timer_struct_ || !actor || !actor->props) return;
    if (get_bool(actor, "bStatic")) {
        ++event_errors_["SetTimer on a bStatic actor"];
        return;
    }
    if (!obj) obj = actor;
    auto* arr = reinterpret_cast<ScriptArray*>(actor->props + tp->offset);
    const int32_t es = static_cast<Property*>(tp->ref)->elem_size;
    for (int32_t i = 0; i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + i * es;
        Name n;
        Object* o;
        std::memcpy(&n, e + t_func_->offset, sizeof n);
        std::memcpy(&o, e + t_obj_->offset, sizeof o);
        if (n == func && o == obj) {
            float zero = 0.f;
            if (rate == 0.f) {
                std::memcpy(e + t_rate_->offset, &zero, 4);
            } else {
                bool_set(t_loop_, e + t_loop_->offset, loop);
                std::memcpy(e + t_rate_->offset, &rate, 4);
                std::memcpy(e + t_count_->offset, &zero, 4);
            }
            bool_set(t_paused_, e + t_paused_->offset, false);
            return;
        }
    }
    array_resize(*arr, arr->num + 1, es);
    uint8_t* e = static_cast<uint8_t*>(arr->data) + (arr->num - 1) * es;
    std::memset(e, 0, size_t(es));
    float one = 1.f;
    std::memcpy(e + t_obj_->offset, &obj, sizeof obj);
    std::memcpy(e + t_func_->offset, &func, sizeof func);
    bool_set(t_loop_, e + t_loop_->offset, loop);
    std::memcpy(e + t_rate_->offset, &rate, 4);
    std::memcpy(e + t_dilation_->offset, &one, 4);
}

template <class F>
static void for_matching(World& w, Property* tp, Object* actor, Name func, bool any_func, Object* obj,
                         Property* t_func, Property* t_obj, F fn) {
    if (!tp || !actor || !actor->props) return;
    if (!obj) obj = actor;
    auto* arr = reinterpret_cast<ScriptArray*>(actor->props + tp->offset);
    const int32_t es = static_cast<Property*>(tp->ref)->elem_size;
    for (int32_t i = 0; i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + i * es;
        Name n;
        Object* o;
        std::memcpy(&n, e + t_func->offset, sizeof n);
        std::memcpy(&o, e + t_obj->offset, sizeof o);
        if ((any_func || n == func) && o == obj && fn(e)) return;
    }
    (void)w;
}

void World::clear_timer(Object* actor, Name func, Object* obj) {
    float zero = 0.f;
    for_matching(*this, timers_prop_, actor, func, false, obj, t_func_, t_obj_, [&](uint8_t* e) {
        std::memcpy(e + t_rate_->offset, &zero, 4);
        return false;
    });
}
void World::clear_all_timers(Object* actor, Object* obj) {
    float zero = 0.f;
    for_matching(*this, timers_prop_, actor, Name{}, true, obj, t_func_, t_obj_, [&](uint8_t* e) {
        std::memcpy(e + t_rate_->offset, &zero, 4);
        return false;
    });
}
void World::pause_timer(Object* actor, bool pause, Name func, Object* obj) {
    for_matching(*this, timers_prop_, actor, func, false, obj, t_func_, t_obj_, [&](uint8_t* e) {
        bool_set(t_paused_, e + t_paused_->offset, pause);
        return false;
    });
}
bool World::is_timer_active(Object* actor, Name func, Object* obj) {
    bool active = false;
    for_matching(*this, timers_prop_, actor, func, false, obj, t_func_, t_obj_, [&](uint8_t* e) {
        float r;
        std::memcpy(&r, e + t_rate_->offset, 4);
        active = r > 0.f;  // a cleared timer (rate 0) waits for removal
        return true;
    });
    return active;
}
float World::timer_count(Object* actor, Name func, Object* obj) {
    float c = -1.f;
    for_matching(*this, timers_prop_, actor, func, false, obj, t_func_, t_obj_, [&](uint8_t* e) {
        std::memcpy(&c, e + t_count_->offset, 4);
        return true;
    });
    return c;
}
float World::timer_rate(Object* actor, Name func, Object* obj) {
    float r = 0.f;
    for_matching(*this, timers_prop_, actor, func, false, obj, t_func_, t_obj_, [&](uint8_t* e) {
        std::memcpy(&r, e + t_rate_->offset, 4);
        return true;
    });
    return r;
}

// ---------------------------------------------------------------------------
// Natives
// ---------------------------------------------------------------------------
namespace {

World& W(Vm& vm, Frame& f) {
    if (!vm.world) vm.fail(&f, "engine native called without a World");
    return *vm.world;
}

// P_GET_NAME_OPTX(inTimerFunc, NAME_Timer) and P_GET_OBJECT_OPTX(inObj, NULL).
void timer_args(Vm& vm, Frame& f, Name* func, Object** obj) {
    static const Name kTimer = names().make("Timer");
    *func = vm.get_name(f);
    if (!vm.last_parm_given()) *func = kTimer;
    *obj = vm.get_object(f);
}

void n_SetTimer(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float rate = vm.get_float(f);
    bool loop = vm.get_bool(f);
    Name func;
    Object* obj;
    timer_args(vm, f, &func, &obj);
    vm.finish(f);
    W(vm, f).set_timer(self, rate, loop, func, obj);
}
void n_ClearTimer(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Name func;
    Object* obj;
    timer_args(vm, f, &func, &obj);
    vm.finish(f);
    W(vm, f).clear_timer(self, func, obj);
}
void n_ClearAllTimers(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* obj = vm.get_object(f);
    vm.finish(f);
    W(vm, f).clear_all_timers(self, obj);
}
void n_PauseTimer(Vm& vm, Frame& f, Object* self, uint8_t*) {
    bool pause = vm.get_bool(f);
    Name func;
    Object* obj;
    timer_args(vm, f, &func, &obj);
    vm.finish(f);
    W(vm, f).pause_timer(self, pause, func, obj);
}
void n_IsTimerActive(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name func;
    Object* obj;
    timer_args(vm, f, &func, &obj);
    vm.finish(f);
    if (r) put_bool(r, W(vm, f).is_timer_active(self, func, obj));
}
void n_GetTimerCount(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name func;
    Object* obj;
    timer_args(vm, f, &func, &obj);
    vm.finish(f);
    if (r) put_float(r, W(vm, f).timer_count(self, func, obj));
}
void n_GetTimerRate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Name func;
    Object* obj;
    timer_args(vm, f, &func, &obj);
    vm.finish(f);
    if (r) put_float(r, W(vm, f).timer_rate(self, func, obj));
}

// Spawn(class, opt Owner, opt Tag, opt Location = self.Location,
//       opt Rotation = self.Rotation, opt ActorTemplate, opt bNoCollisionFail)
void n_Spawn(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    World& w = W(vm, f);
    Object* cls = vm.get_object(f);
    Object* owner = vm.get_object(f);
    Name tag = vm.get_name(f);
    Vec3 loc{};
    vm.get_struct(f, &loc, sizeof loc);
    if (!vm.last_parm_given()) loc = w.get_vec(self, "Location");
    Rot3 rot{};
    vm.get_struct(f, &rot, sizeof rot);
    if (!vm.last_parm_given()) rot = w.get_rot(self, "Rotation");
    Object* tmpl = vm.get_object(f);
    vm.get_bool(f);  // bNoCollisionFail: no collision checks yet
    vm.finish(f);
    std::string why;
    Object* a = (cls && cls->kind == ObjKind::Class)
                    ? w.spawn(static_cast<Class*>(cls), owner, tag, loc, rot, tmpl, &why)
                    : nullptr;
    if (!a) vm.log().push_back("Spawn " + (cls ? cls->path() : std::string("None")) + " failed: " + why);
    if (r) put_object(r, a);
}

void n_Destroy(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    vm.finish(f);
    bool ok = W(vm, f).destroy(self);
    if (r) put_bool(r, ok);
}

// Sleep(float Seconds): latent; done when the remaining time drops under
// half a frame (execPollSleep).
void n_Sleep(Vm& vm, Frame& f, Object* self, uint8_t*) {
    float seconds = vm.get_float(f);
    vm.finish(f);
    float left = seconds;
    vm.state_of(self).latent = [left](float dt) mutable {
        left -= dt;
        return left < 0.5f * dt;
    };
}

void n_GetWorldInfo(Vm& vm, Frame& f, Object*, uint8_t* r) {
    vm.finish(f);
    if (r) put_object(r, W(vm, f).world_info());
}

}  // namespace

void World::register_natives() {
    struct E { const char* path; NativeFn fn; };
    static const E table[] = {
        {"Engine.Actor.SetTimer", n_SetTimer},
        {"Engine.Actor.ClearTimer", n_ClearTimer},
        {"Engine.Actor.ClearAllTimers", n_ClearAllTimers},
        {"Engine.Actor.PauseTimer", n_PauseTimer},
        {"Engine.Actor.IsTimerActive", n_IsTimerActive},
        {"Engine.Actor.GetTimerCount", n_GetTimerCount},
        {"Engine.Actor.GetTimerRate", n_GetTimerRate},
        {"Engine.Actor.Spawn", n_Spawn},
        {"Engine.Actor.Destroy", n_Destroy},
        {"Engine.Actor.Sleep", n_Sleep},
        {"Engine.Engine.GetCurrentWorldInfo", n_GetWorldInfo},
        {"Engine.UIScene.GetWorldInfo", n_GetWorldInfo},
        {"Engine.SequenceObject.GetWorldInfo", n_GetWorldInfo},
        {"Engine.WorldInfo.GetWorldInfo", n_GetWorldInfo},
    };
    for (const E& e : table)
        if (!vm_.register_native(e.path, e.fn)) vm_.log().push_back(std::string("world native not found: ") + e.path);
}


void World::remove_level(const std::unordered_set<Object*>& removed) {
    const auto list = actors_;
    for (Object* a : list) {
        Object* base = get_object(a, "Base");
        if (base && (removed.count(a) || removed.count(base))) {
            event(base, "Detach", fill_first_object, &a);
            Property* attached = prop_of(base, "Attached");
            if (attached && attached->pk == PropKind::Array && base->props) {
                auto& list = *reinterpret_cast<ScriptArray*>(base->props + attached->offset);
                const Property* inner = prop_inner(attached);
                const int32_t stride = inner ? prop_element_stride(inner) : 0;
                if (stride == sizeof(Object*)) {
                    auto** items = static_cast<Object**>(list.data);
                    int32_t count = 0;
                    for (int32_t i = 0; i < list.num; ++i) if (items[i] != a) items[count++] = items[i];
                    array_resize(list, count, stride);
                }
            }
            set_object(a, "Base", nullptr);
            event(a, "BaseChange");
        }
        if (!removed.count(a)) continue;
        // Unloading is an engine lifetime operation, including bStatic/bNoDelete.
        event(a, "Destroyed");
        if (Object* owner = get_object(a, "Owner")) event(owner, "LostChild", fill_first_object, &a);
        set_bool(a, "bDeleteMe", true);
        clear_all_timers(a, nullptr);
        Property* components = prop_of(a, "Components");
        if (components && components->pk == PropKind::Array) {
            auto& list = *reinterpret_cast<ScriptArray*>(a->props + components->offset);
            const Property* inner = prop_inner(components);
            const int32_t stride = inner ? prop_element_stride(inner) : 0;
            std::vector<Object*> detach;
            if (stride == sizeof(Object*) && list.num > 0) {
                auto** items = static_cast<Object**>(list.data); detach.assign(items, items + list.num);
            }
            // This is a final native operation, not a script event. Apply its
            // Owner/bAttached/Components effects directly (n_DetachComponent).
            for (Object* component : detach) {
                set_object(component, "Owner", nullptr);
                set_bool(component, "bAttached", false);
            }
            array_free(list);
        }
    }
    actor_class_slots_.clear();
    actors_.erase(std::remove_if(actors_.begin(), actors_.end(),
        [&](Object* a) { return removed.count(a); }), actors_.end());
    actor_classes_.clear();
    tick_list_.clear();
}

}  // namespace amr
