// Kismet: see kismet.h and docs/KISMET.md. The engine order implemented here:
//   level start: USequence::Initialize registers every event of the root and
//   its nested sequences, then the level-loaded event is checked;
//   each frame: USequence::Update moves output-link impulses to the linked
//   ops' inputs, then updates the active latent ops.
#include "kismet.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <tuple>

#include "matinee.h"
#include "perf.h"
#include "props.h"
#include "streaming.h"
#include "world.h"
#include "detmath.h"

namespace amr {
namespace {

Property* prop_of(Struct* s, const char* name) {
    return s ? s->find_prop(names().make(name)) : nullptr;
}

Struct* struct_of_array(Property* p) {
    Property* inner = p ? prop_inner(p) : nullptr;
    return inner ? prop_struct_type(inner) : nullptr;
}

int32_t stride_of(Property* p) {
    Property* inner = p ? prop_inner(p) : nullptr;
    return inner ? prop_element_stride(inner) : 0;
}

bool bool_at(Property* p, uint8_t* e) { return p && bool_get(p, e + p->offset); }
void bool_put(Property* p, uint8_t* e, bool v) {
    if (p) bool_set(p, e + p->offset, v);
}
int32_t int_at(Property* p, uint8_t* e) {
    int32_t v = 0;
    if (p) std::memcpy(&v, e + p->offset, 4);
    return v;
}
void int_put(Property* p, uint8_t* e, int32_t v) {
    if (p) std::memcpy(e + p->offset, &v, 4);
}
float float_at(Property* p, uint8_t* e) {
    float v = 0;
    if (p) std::memcpy(&v, e + p->offset, 4);
    return v;
}
Object* object_at(Property* p, uint8_t* e) {
    Object* v = nullptr;
    if (p) std::memcpy(&v, e + p->offset, sizeof v);
    return v;
}
Name name_at(Property* p, uint8_t* e) {
    Name v;
    if (p) std::memcpy(&v, e + p->offset, sizeof v);
    return v;
}
std::string str_at(Property* p, uint8_t* e) {
    if (!p || p->pk != PropKind::Str) return {};
    return str_get(*reinterpret_cast<ScriptArray*>(e + p->offset));
}

bool has_class(Object* o, Class* c) {
    if (!o || !o->cls || !c) return false;
    for (Class* k = o->cls; k; k = k->super_class())
        if (k == c) return true;
    return false;
}

bool is_path(Object* o, const char* path) {
    return o && o->cls && o->cls->path() == path;
}

// Property of an instance by name (works for properties outside Engine.Actor).
uint8_t* field(Object* o, const char* name) {
    if (!o || !o->props || !o->cls) return nullptr;
    Property* p = o->cls->find_prop(names().make(name));
    return p ? o->props + p->offset : nullptr;
}
bool get_bool(Object* o, const char* name) {
    if (!o || !o->props || !o->cls) return false;
    Property* p = o->cls->find_prop(names().make(name));
    return p && p->pk == PropKind::Bool ? bool_get(p, o->props + p->offset) : false;
}
int32_t get_int(Object* o, const char* name) {
    uint8_t* a = field(o, name);
    if (!a) return 0;
    int32_t v = 0;
    std::memcpy(&v, a, 4);
    return v;
}
float get_float(Object* o, const char* name) {
    uint8_t* a = field(o, name);
    float v = 0;
    if (a) std::memcpy(&v, a, 4);
    return v;
}
Object* get_object(Object* o, const char* name) {
    uint8_t* a = field(o, name);
    Object* v = nullptr;
    if (a) std::memcpy(&v, a, sizeof v);
    return v;
}
void set_object(Object* o, const char* name, Object* v) {
    uint8_t* a = field(o, name);
    if (a) std::memcpy(a, &v, sizeof v);
}
void set_bool(Object* o, const char* name, bool v) {
    if (!o || !o->props || !o->cls) return;
    Property* p = o->cls->find_prop(names().make(name));
    if (p && p->pk == PropKind::Bool) bool_set(p, o->props + p->offset, v);
}
Name get_name(Object* o, const char* name) {
    uint8_t* a = field(o, name);
    Name v;
    if (a) std::memcpy(&v, a, sizeof v);
    return v;
}
std::string get_str(Object* o, const char* name) {
    if (!o || !o->props || !o->cls) return {};
    Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Str) return {};
    return str_get(*reinterpret_cast<ScriptArray*>(o->props + p->offset));
}

// The package name a LevelStreaming object loads.
std::string level_package_name(Object* level) {
    return level ? names().str(get_name(level, "PackageName")) : std::string();
}

// The "Levels" array of SeqAct_MultiLevelStreaming is an array of
// LevelStreamingNameCombo structs: a stale Level object pointer (None in the
// cooked level) and the LevelName the editor wrote. Return the names.
std::vector<std::string> combo_level_names(Object* op, const char* prop_name) {
    std::vector<std::string> out;
    if (!op || !op->props || !op->cls) return out;
    Property* p = op->cls->find_prop(names().make(prop_name));
    if (!p || p->pk != PropKind::Array) return out;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    if (!inner || es <= 0 || !arr->data) return out;
    Struct* st = inner->pk == PropKind::Struct ? prop_struct_type(inner) : nullptr;
    for (int32_t i = 0; i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        std::string name;
        Object* level = nullptr;
        if (st) {
            if (Property* lp = st->find_prop(names().make("Level"))) {
                if (lp->pk == PropKind::Object) std::memcpy(&level, e + lp->offset, sizeof level);
            }
            if (Property* np = st->find_prop(names().make("LevelName"))) {
                if (np->pk == PropKind::Name) {
                    Name n;
                    std::memcpy(&n, e + np->offset, sizeof n);
                    name = names().str(n);
                }
            }
        } else if (inner->pk == PropKind::Object) {
            std::memcpy(&level, e, sizeof level);
        }
        if (name.empty()) name = level_package_name(level);
        if (!name.empty()) out.push_back(name);
    }
    return out;
}

// SeqAct_LevelStreaming names one level either through the Level object or the
// editor-written LevelName.
std::string single_level_name(Object* op) {
    if (!op) return {};
    Name n = get_name(op, "LevelName");
    if (!n.none()) return names().str(n);
    return level_package_name(get_object(op, "Level"));
}

// A plain array<Name> (SeqAct_WaitForLevelsVisible.LevelNames).
std::vector<std::string> name_list(Object* op, const char* prop_name) {
    std::vector<std::string> out;
    if (!op || !op->props || !op->cls) return out;
    Property* p = op->cls->find_prop(names().make(prop_name));
    if (!p || p->pk != PropKind::Array) return out;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    if (!inner || inner->pk != PropKind::Name || es <= 0 || !arr->data) return out;
    for (int32_t i = 0; i < arr->num; ++i) {
        Name n;
        std::memcpy(&n, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof n);
        if (!n.none()) out.push_back(names().str(n));
    }
    return out;
}

std::string format_string(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return {};
    return std::string(buf, size_t(n) < sizeof buf ? size_t(n) : sizeof buf - 1);
}

std::vector<int> int_array(Object* o, const char* name) {
    std::vector<int> out;
    if (!o || !o->props || !o->cls) return out;
    Property* p = o->cls->find_prop(names().make(name));
    if (!p || p->pk != PropKind::Array) return out;
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    auto* arr = reinterpret_cast<ScriptArray*>(o->props + p->offset);
    if (!inner || inner->pk != PropKind::Int || es <= 0 || !arr->data) return out;
    for (int32_t i = 0; i < arr->num; ++i) {
        int32_t v = 0;
        std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), 4);
        out.push_back(v);
    }
    return out;
}

std::string op_label(Object* op) {
    if (!op) return "None";
    std::string cls = op->cls ? op->cls->path() : "?";
    std::string name = op->name.none() ? std::string() : names().str(op->name);
    std::string label = name.empty() ? cls : cls + " " + name;
    if (Object* parent = get_object(op, "ParentSequence"))
        if (!parent->name.none()) label += " [" + names().str(parent->name) + "]";
    return label;
}

Kismet* g_kismet = nullptr;

}  // namespace

Kismet::Kismet(Linker& lk, Vm& vm, World& world) : lk_(lk), vm_(vm), world_(world) {
    bind();
    matinee_ = std::make_unique<Matinee>(lk_, vm_, world_, *this);
}
Kismet::~Kismet() {
    if (g_kismet == this) g_kismet = nullptr;
}

void Kismet::bind() {
    seq_class_ = lk_.find_class("Engine.Sequence");
    seq_op_class_ = lk_.find_class("Engine.SequenceOp");
    seq_obj_class_ = lk_.find_class("Engine.SequenceObject");
    seq_event_class_ = lk_.find_class("Engine.SequenceEvent");
    seq_var_class_ = lk_.find_class("Engine.SequenceVariable");
    seq_var_object_class_ = lk_.find_class("Engine.SeqVar_Object");
    seq_action_class_ = lk_.find_class("Engine.SequenceAction");
    latent_class_ = lk_.find_class("Engine.SeqAct_Latent");
    interp_class_ = lk_.find_class("Engine.SeqAct_Interp");
    touch_class_ = lk_.find_class("Engine.SeqEvent_Touch");

    Struct* op = seq_op_class_;
    n_.ol_links = prop_of(op, "OutputLinks");
    n_.out_link = struct_of_array(n_.ol_links);
    n_.ol_desc = prop_of(n_.out_link, "LinkDesc");
    n_.ol_impulse = prop_of(n_.out_link, "bHasImpulse");
    n_.ol_disabled = prop_of(n_.out_link, "bDisabled");
    n_.ol_delay = prop_of(n_.out_link, "ActivateDelay");
    n_.out_input = struct_of_array(prop_of(n_.out_link, "Links"));
    n_.oi_op = prop_of(n_.out_input, "LinkedOp");
    n_.oi_input = prop_of(n_.out_input, "InputLinkIdx");
    n_.il_desc = prop_of(struct_of_array(prop_of(op, "InputLinks")), "LinkDesc");
    n_.in_link = struct_of_array(prop_of(op, "InputLinks"));
    n_.il_impulse = prop_of(n_.in_link, "bHasImpulse");
    n_.il_queued = prop_of(n_.in_link, "QueuedActivations");
    n_.il_disabled = prop_of(n_.in_link, "bDisabled");
    n_.il_op = prop_of(n_.in_link, "LinkedOp");
    n_.il_delay = prop_of(n_.in_link, "ActivateDelay");
    n_.var_link = struct_of_array(prop_of(op, "VariableLinks"));
    n_.vl_type = prop_of(n_.var_link, "ExpectedType");
    n_.vl_vars = prop_of(n_.var_link, "LinkedVariables");
    n_.vl_desc = prop_of(n_.var_link, "LinkDesc");
    n_.vl_var = prop_of(n_.var_link, "LinkVar");
    n_.vl_prop = prop_of(n_.var_link, "PropertyName");
    n_.vl_write = prop_of(n_.var_link, "bWriteable");
    n_.queued = struct_of_array(prop_of(seq_class_, "QueuedActivations"));
    n_.q_event = prop_of(n_.queued, "ActivatedEvent");
    n_.q_originator = prop_of(n_.queued, "InOriginator");
    n_.q_instigator = prop_of(n_.queued, "InInstigator");
    n_.q_indices = prop_of(n_.queued, "ActivateIndices");
    n_.q_push = prop_of(n_.queued, "bPushTop");
    n_.activate = struct_of_array(prop_of(seq_class_, "ActiveSequenceOps"));
    n_.a_activator = prop_of(n_.activate, "ActivatorOp");
    n_.a_op = prop_of(n_.activate, "Op");
    n_.a_input = prop_of(n_.activate, "InputIdx");
    n_.a_delay = prop_of(n_.activate, "RemainingDelay");
}

bool Kismet::is_a(Object* o, Class* c) const { return has_class(o, c); }
bool Kismet::latent(Object* op) const { return is_a(op, latent_class_); }

const std::vector<Object*>& Kismet::sequence_objects(Object* seq) const {
    static const std::vector<Object*> empty;
    auto it = objects_of_.find(seq);
    return it == objects_of_.end() ? empty : it->second;
}

bool Kismet::find_event(const std::string& name, Object** out) {
    auto it = remote_events_.find(name);
    if (it == remote_events_.end() || it->second.empty()) return false;
    if (out) *out = it->second.front();
    return true;
}

void Kismet::trace(const std::string& text) {
    if (!trace_on_) return;
    if (trace_lines_.size() < 4000) trace_lines_.emplace_back(frame_, text);
}

void Kismet::stop(Object* op, const std::string& why) {
    const std::string cls = op && op->cls ? op->cls->path() : "?";
    ++stops_[cls][why];
}

void Kismet::log_once(const std::string& key, const std::string& text) {
    if (log_once_[key]++ == 0) log_.push_back(text);
}

size_t Kismet::latent_count() const {
    size_t n = 0;
    for (const auto& kv : active_ops_) n += kv.second.size();
    return n;
}

// ---------------------------------------------------------------------------
// Discovery and USequence::Initialize
// ---------------------------------------------------------------------------
void Kismet::discover(const std::vector<std::string>& packages) {
    std::set<std::string> pkgs(packages.begin(), packages.end());
    if (pkgs.empty()) {
        if (world_.world_info() && world_.world_info()->package)
            pkgs.insert(world_.world_info()->package->name());
        for (Object* a : world_.actors())
            if (a && a->package) pkgs.insert(a->package->name());
    }
    if (!seq_class_) return;
    for (Object* o : lk_.objects()) {
        if (!o || o->kind != ObjKind::Object || !o->props || !o->package) continue;
        if (!pkgs.count(o->package->name())) continue;
        if (!o->is_a(seq_class_)) continue;
        if (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) continue;
        sequences_.push_back(o);
    }
    for (Object* s : sequences_) collect_objects(s);
    for (Object* s : sequences_)
        if (!get_object(s, "ParentSequence")) roots_.push_back(s);
    if (roots_.empty() && !sequences_.empty()) roots_.push_back(sequences_.front());
}

Object* Kismet::sequence_of(Object* obj) const {
    if (!obj) return nullptr;
    if (obj->is_a(seq_class_)) return obj;
    if (Object* p = get_object(obj, "ParentSequence")) return p;
    for (Object* o = obj->outer; o; o = o->outer)
        if (o->is_a(seq_class_)) return o;
    return nullptr;
}

void Kismet::register_event(Object* ev) {
    if (!ev || !ev->is_a(seq_event_class_)) return;
    events_.push_back(ev);
    world_.event(ev, "RegisterEvent");
    set_bool(ev, "bRegistered", true);
    const std::string cls = ev->cls ? ev->cls->path() : "";
    Object* originator = get_object(ev, "Originator");
    if (originator) {
        if (touch_class_ && ev->is_a(touch_class_)) {
            // The actor touch pass calls the touch check itself (CheckTouchActivate
            // with its player-only/proximity rules); the event is not put in the
            // actor's GeneratedEvents so the script Trigger.Touch path cannot
            // fire it a second time.
            touch_events_[originator].push_back(ev);
        } else {
            // Every other event is found by the actor's own TriggerEventClass
            // -> FindEventsOfClass -> ActivateEventClass path, which iterates
            // the originator's GeneratedEvents array.
            Property* p = originator->cls ? originator->cls->find_prop(names().make("GeneratedEvents"))
                                          : nullptr;
            if (p && p->pk == PropKind::Array && originator->props) {
                Property* inner = prop_inner(p);
                const int32_t es = inner ? prop_element_stride(inner) : 0;
                auto* arr = reinterpret_cast<ScriptArray*>(originator->props + p->offset);
                if (inner && inner->pk == PropKind::Object && es > 0) {
                    bool present = false;
                    for (int32_t i = 0; arr->data && i < arr->num; ++i) {
                        Object* e = nullptr;
                        std::memcpy(&e, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es),
                                    sizeof e);
                        present |= (e == ev);
                    }
                    if (!present) {
                        const int32_t at = arr->num;
                        array_resize(*arr, at + 1, es);
                        std::memcpy(static_cast<uint8_t*>(arr->data) + size_t(at) * size_t(es),
                                    &ev, sizeof ev);
                    }
                }
            }
        }
    }
    if (cls == "Engine.SeqEvent_RemoteEvent") {
        Name en = get_name(ev, "EventName");
        if (!en.none()) remote_events_[names().str(en)].push_back(ev);
    }
    trace("f" + std::to_string(frame_) + " register " + op_label(ev));
}

void Kismet::init_sequence(Object* seq) {
    if (!seq || initialized_seq_[seq]) return;
    initialized_seq_[seq] = true;
    for (Object* obj : objects_of_[seq]) {
        if (!obj) continue;
        if (obj->is_a(seq_event_class_)) {
            register_event(obj);
        } else if (obj->is_a(seq_class_)) {
            if (!objects_of_.count(obj)) collect_objects(obj);
            init_sequence(obj);
        }
    }
    set_bool(seq, "bActive", !get_object(seq, "ParentSequence"));
}

void Kismet::collect_objects(Object* s) {
    std::vector<Object*> objs;
    if (!s || !s->props) {
        objects_of_[s] = objs;
        return;
    }
    Property* p = s->cls->find_prop(names().make("SequenceObjects"));
    if (p && p->pk == PropKind::Array) {
        auto* arr = reinterpret_cast<ScriptArray*>(s->props + p->offset);
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        for (int32_t i = 0; arr->data && inner && es > 0 && i < arr->num; ++i) {
            Object* op = nullptr;
            std::memcpy(&op, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof op);
            if (op) objs.push_back(op);
        }
    }
    objects_of_[s] = objs;
}

bool Kismet::adopt_sequence(Object* seq, std::string* err) {
    if (!seq || !seq->props || !seq->is_a(seq_class_)) {
        if (err) *err = "not an Engine.Sequence instance";
        return false;
    }
    sequences_.push_back(seq);
    roots_.push_back(seq);
    collect_objects(seq);
    // Hand-built roots: the nested sequences are not in the level package scan,
    // so collect them here or their objects never reach the per-tick loop.
    for (size_t at = 0; at < sequences_.size(); ++at) {
        Object* s = sequences_[at];
        for (Object* obj : objects_of_[s])
            if (obj && obj->is_a(seq_class_) &&
                std::find(sequences_.begin(), sequences_.end(), obj) == sequences_.end()) {
                collect_objects(obj);
                sequences_.push_back(obj);
            }
    }
    init_sequence(seq);
    initialized_ = true;
    return true;
}

bool Kismet::initialize(const std::vector<std::string>& level_packages, std::string* err) {
    if (initialized_) return true;
    if (!seq_class_) {
        if (err) *err = "Engine.Sequence not loaded";
        return false;
    }
    discover(level_packages);
    if (roots_.empty()) {
        if (err) *err = "no Engine.Sequence in the level packages";
        return false;
    }
    for (Object* root : roots_) init_sequence(root);
    initialized_ = true;
    return true;
}

void Kismet::level_start() {
    if (!initialized_ || level_started_) return;
    level_started_ = true;
    Object* wi = world_.world_info();
    Object* game = wi ? get_object(wi, "Game") : nullptr;
    for (Object* root : roots_) fire_level_loaded(root, wi, game, true);
}

// Walks a sequence and its nested sequences and checks every
// SeqEvent_LevelLoaded. AWorldInfo::NotifyMatchStarted passes "loaded and
// visible" (0) at every load and "beginning of level" (1) on a new game; a
// sublevel loaded by streaming only gets 0.
void Kismet::fire_level_loaded(Object* seq, Object* wi, Object* game, bool beginning) {
    if (!seq) return;
    for (Object* ev : objects_of_[seq]) {
        if (!ev) continue;
        if (ev->is_a(seq_event_class_)) {
            const std::string cls = ev->cls ? ev->cls->path() : "";
            if (cls != "Engine.SeqEvent_LevelLoaded") continue;
            std::vector<int> indices{0};
            if (beginning) indices.push_back(1);
            activate_event(ev, wi, game, &indices);
        } else if (ev->is_a(seq_class_)) {
            fire_level_loaded(ev, wi, game, beginning);
        }
    }
}

size_t Kismet::add_level_package(const std::string& package,
                                 const std::vector<Object*>& objects) {
    if (!initialized_ || !seq_class_) return 0;
    std::vector<Object*> added;
    for (Object* o : objects) {
        if (!o || o->kind != ObjKind::Object || !o->props) continue;
        if (!o->is_a(seq_class_)) continue;
        if (o->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) continue;
        if (initialized_seq_[o]) continue;
        sequences_.push_back(o);
        added.push_back(o);
    }
    for (Object* s : added) collect_objects(s);
    for (Object* s : added)
        if (!get_object(s, "ParentSequence")) roots_.push_back(s);
    for (Object* s : added) init_sequence(s);
    Object* wi = world_.world_info();
    Object* game = wi ? get_object(wi, "Game") : nullptr;
    for (Object* s : added)
        if (!get_object(s, "ParentSequence")) fire_level_loaded(s, wi, game, false);
    if (!added.empty())
        log_once("stream:" + package,
                 "Kismet: added " + std::to_string(added.size()) + " sequence(s) and their events "
                 "from streamed level " + package);
    return added.size();
}

// ---------------------------------------------------------------------------
// Link activation
// ---------------------------------------------------------------------------
bool Kismet::fire_output(Object* op, int index) {
    if (!op || !op->props || index < 0) return false;
    Property* p = op->cls->find_prop(names().make("OutputLinks"));
    if (!p || p->pk != PropKind::Array) return false;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    if (!arr->data || es <= 0 || index >= arr->num) return false;
    uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(index) * size_t(es);
    if (bool_at(n_.ol_disabled, e)) return false;
    bool_put(n_.ol_impulse, e, true);
    return true;
}

void Kismet::process_impulses(Object* seq) {
    if (!seq || !seq->props) return;
    if (Object* parent = get_object(seq, "ParentSequence"))
        if (!get_bool(seq, "bActive") && !get_bool(parent, "bActive")) return;
    for (Object* op : objects_of_[seq]) {
        if (!op || !op->props) continue;
        if (perf::on) perf::bump(perf::kKismetScan);
        Property* p = op->cls->find_prop(names().make("OutputLinks"));
        if (!p || p->pk != PropKind::Array) continue;
        auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
        const int32_t es = stride_of(p);
        for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
            uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
            if (!bool_at(n_.ol_impulse, e)) continue;
            bool_put(n_.ol_impulse, e, false);
            const std::string desc = str_at(n_.ol_desc, e);
            Property* linksp = prop_of(n_.out_link, "Links");
            std::vector<Object*> targets;
            std::vector<int> input_idx;
            if (linksp) {
                auto* links = reinterpret_cast<ScriptArray*>(e + linksp->offset);
                const int32_t les = stride_of(linksp);
                for (int32_t k = 0; links->data && les > 0 && k < links->num; ++k) {
                    uint8_t* le = static_cast<uint8_t*>(links->data) + size_t(k) * size_t(les);
                    Object* t = object_at(n_.oi_op, le);
                    if (!t) continue;
                    targets.push_back(t);
                    input_idx.push_back(int_at(n_.oi_input, le));
                }
            }
            float delay = float_at(n_.ol_delay, e);
            if (targets.empty()) {
                trace("f" + std::to_string(frame_) + " out " + op_label(op) + " [" +
                      std::to_string(i) + "] \"" + desc + "\" (no linked op)");
                stop(op, "output \"" + desc + "\" has no linked op");
                continue;
            }
            for (size_t k = 0; k < targets.size(); ++k) {
                trace("f" + std::to_string(frame_) + " out " + op_label(op) + " [" +
                      std::to_string(i) + "] \"" + desc + "\" -> " + op_label(targets[k]) +
                      " [" + std::to_string(input_idx[k]) + "]");
                (void)delay;
                activate_input(targets[k], input_idx[k]);
            }
        }
    }
}

bool Kismet::activate_sequence(Object* seq) {
    bool old = get_bool(seq, "bActive");
    set_bool(seq, "bActive", true);
    ++activations_;
    trace("f" + std::to_string(frame_) + " activate sequence " + op_label(seq));
    if (!old) call_event(seq, "Activated");
    // USequence::ActivateInput checks the sequence's own SequenceActivated
    // events as the sequence starts.
    for (Object* obj : objects_of_[seq]) {
        if (!obj || !obj->is_a(seq_event_class_)) continue;
        if (obj->cls && obj->cls->path() == "Engine.SeqEvent_SequenceActivated")
            activate_event(obj, seq, nullptr, nullptr);
    }
    if (get_bool(seq, "bAutoActivateOutputLinks")) {
        Property* p = seq->cls->find_prop(names().make("OutputLinks"));
        if (p && p->pk == PropKind::Array) {
            auto* arr = reinterpret_cast<ScriptArray*>(seq->props + p->offset);
            if (arr->num == 0) stop(seq, "nested sequence has no output");
            for (int32_t i = 0; i < arr->num; ++i) fire_output(seq, i);
        }
    }
    return true;
}

int Kismet::player_use(Object* pawn, Object* instigator) {
    if (!pawn || !pawn->props || !pawn->cls) return 0;
    Object* ctx = nullptr;
    if (Property* cp = pawn->cls->find_prop(names().make("CurrentContextActor")))
        std::memcpy(&ctx, pawn->props + cp->offset, sizeof ctx);
    if (!ctx) return 0;
    int fired = 0;
    for (Object* ev : events_) {
        if (!ev || !ev->props || !ev->cls) continue;
        if (ev->cls->path() != "AliceGame.SeqEvent_ContextActionActivated" &&
            ev->cls->path() != "Engine.SeqEvent_Used")
            continue;
        if (get_object(ev, "Originator") != ctx) continue;
        if (activate_event(ev, ctx, instigator ? instigator : pawn, nullptr, false)) ++fired;
    }
    if (fired) {
        set_bool(pawn, "bIsDoingContextAction", false);
        set_bool(ctx, "bContextActionStarted", false);
        // EndContextAction clears the pawn's context actor after the event.
        if (Property* cp = pawn->cls->find_prop(names().make("CurrentContextActor")))
            std::memset(pawn->props + cp->offset, 0, sizeof(Object*));
    }
    return fired;
}

bool Kismet::activate_input(Object* op, int input_index) {
    if (!op || !op->props) return false;
    if (op->is_a(seq_event_class_)) return false;
    if (input_index < 0) input_index = 0;
    Property* ip = op->cls->find_prop(names().make("InputLinks"));
    if (ip && ip->pk == PropKind::Array) {
        auto* arr = reinterpret_cast<ScriptArray*>(op->props + ip->offset);
        const int32_t es = stride_of(ip);
        if (arr->data && es > 0 && input_index < arr->num) {
            uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(input_index) * size_t(es);
            if (bool_at(n_.il_disabled, e)) return false;
        }
    }
    if (op->is_a(seq_class_)) return activate_sequence(op);
    if (op->cls->find_prop(names().make("bEnabled")) && !get_bool(op, "bEnabled")) return false;
    if (!sequence_of(op)) return false;

    // SeqAct_Interp: the Play/Reverse/Stop/Pause/ChangeDir inputs act on the
    // running Matinee immediately; they are not queued like other latent ops.
    if (interp_class_ && op->is_a(interp_class_)) {
        Object* seq = sequence_of(op);
        populate_variables(op);
        set_bool(op, "bActive", true);
        if (Property* ac = op->cls->find_prop(names().make("ActivateCount")))
            if (ac->pk == PropKind::Int) {
                int32_t v = 0;
                std::memcpy(&v, op->props + ac->offset, 4);
                v += 1;
                std::memcpy(op->props + ac->offset, &v, 4);
            }
        ++activations_;
        ++op_class_counts_[op->cls ? op->cls->path() : "?"];
        trace("f" + std::to_string(frame_) + " activate " + op_label(op));
        if (!matinee_) return false;
        if (!matinee_->has_data(op)) {
            stop(op, "SeqAct_Interp has no InterpData; the outputs fire at once");
            log_once("matinee-nodata",
                     "Kismet Matinee: a SeqAct_Interp has no InterpData; its outputs fire at once");
            for (int i = 0; i < 4; ++i) fire_output(op, i);
            set_bool(op, "bActive", false);
            return true;
        }
        matinee_->activate(op, input_index);
        if (matinee_->wants_update(op) && seq) {
            bool listed = false;
            for (const ActiveOp& a : active_ops_[seq])
                if (a.op == op) listed = true;
            if (!listed) {
                ActiveOp a;
                a.op = op;
                a.input = input_index;
                a.activated_frame = frame_;
                active_ops_[seq].push_back(a);
            }
        }
        return true;
    }

    // Already running latent op: queue the input for after the current run.
    Object* seq = sequence_of(op);
    if (seq) {
        for (ActiveOp& a : active_ops_[seq])
            if (a.op == op) {
                if (Property* q = n_.il_queued) {
                    Property* ip2 = op->cls->find_prop(names().make("InputLinks"));
                    auto* arr = reinterpret_cast<ScriptArray*>(op->props + ip2->offset);
                    const int32_t es = stride_of(ip2);
                    if (arr->data && es > 0 && input_index < arr->num) {
                        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(input_index) * size_t(es);
                        int_put(q, e, int_at(q, e) + 1);
                    }
                }
                return true;
            }
    }

    populate_variables(op);
    set_bool(op, "bActive", true);
    if (Property* ac = op->cls->find_prop(names().make("ActivateCount")))
        if (ac->pk == PropKind::Int) {
            int32_t v = 0;
            std::memcpy(&v, op->props + ac->offset, 4);
            v += 1;
            std::memcpy(op->props + ac->offset, &v, 4);
        }
    ++activations_;
    ++op_class_counts_[op->cls ? op->cls->path() : "?"];
    trace("f" + std::to_string(frame_) + " activate " + op_label(op));
    if (script_override(op, "Activated")) call_event(op, "Activated");
    else run_native_activated(op, input_index);

    const bool is_latent = latent(op) || get_bool(op, "bLatentExecution");
    if (is_latent) {
        ActiveOp a;
        a.op = op;
        a.input = input_index;
        a.activated_frame = frame_;
        if (seq) active_ops_[seq].push_back(a);
    } else {
        if (get_bool(op, "bAutoActivateOutputLinks")) {
            Property* p = op->cls->find_prop(names().make("OutputLinks"));
            if (p && p->pk == PropKind::Array) {
                auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
                for (int32_t i = 0; i < arr->num; ++i) fire_output(op, i);
            }
        }
        set_bool(op, "bActive", false);
        if (script_override(op, "Deactivated")) call_event(op, "Deactivated");
    }
    return true;
}

void Kismet::run_native_activated(Object* op, int input_index) {
    if (!op || !op->cls) return;
    const std::string cls = op->cls->path();
    auto targets = [&]() { return var_objects(op, "Targets"); };
    auto play_sound = [&]() {
        // USeqAct_PlaySound (and its AliceGame.SeqAct_Speak subclass): the
        // action starts the cue, fires Out at once and stays latent for the
        // cooked cue duration, then fires Finished. The cue's Duration field is
        // the audio data's length (docs/AUDIO.md); without a cue the action
        // completes at once.
        Object* cue = get_object(op, "PlaySound");
        float duration = get_float(op, "SoundDuration");
        if (duration <= 0.f) {
            if (cue) duration = get_float(cue, "Duration");
            else {
                duration = 0.f;
                stop(op, "no SoundCue; Out and Finished fire at once");
                log_once("kismet-nosound:" + op->path(),
                         "Kismet sound action has no SoundCue; Out and Finished fire at once");
            }
        }
        duration += get_float(op, "ExtraDelay");
        if (duration < 0.f) duration = 0.f;
        if (uint8_t* a = field(op, "SoundDuration")) std::memcpy(a, &duration, 4);
        set_bool(op, "bStopped", false);
        const std::string cue_name = cue && !cue->name.none() ? names().str(cue->name) : "None";
        log_once("kismet-sound:" + cue_name,
                 "Kismet sound: " + cue_name + format_string(" (%.3f s); the action waits the "
                 "cooked cue duration, no subtitles are rendered (docs/AUDIO.md)", double(duration)));
        trace("f" + std::to_string(frame_) + " sound " + op_label(op) + " cue " + cue_name +
              format_string(" %.3f s", double(duration)));
        fire_output(op, 0);
    };
    if (cls == "Engine.SeqAct_ActivateRemoteEvent") {
        Name en = get_name(op, "EventName");
        Object* ev = nullptr;
        if (!en.none() && find_event(names().str(en), &ev)) {
            activate_event(ev, get_object(op, "Instigator"), get_object(op, "Instigator"), nullptr);
        } else if (!en.none()) {
            log_once("remote-event:" + names().str(en),
                     "Kismet remote event \"" + names().str(en) +
                         "\" has no SeqEvent_RemoteEvent in the loaded levels");
        }
    } else if (cls == "Engine.SeqAct_SetBool") {
        bool value = get_bool(op, "DefaultValue");
        std::vector<Object*> vals = named_variables(op, "Value");
        if (!vals.empty()) {
            bool ok = false;
            bool v = var_bool(vals.front(), &ok);
            if (ok) value = v;
        }
        for (Object* v : named_variables(op, "Target")) set_var_bool(v, value);
    } else if (cls == "Engine.SeqAct_Toggle") {
        for (Object* v : named_variables(op, "Target")) {
            bool ok = false;
            bool cur = var_bool(v, &ok);
            if (ok) set_var_bool(v, !cur);
        }
    } else if (cls == "Engine.SeqAct_SetPhysics") {
        Property* np = op->cls->find_prop(names().make("newPhysics"));
        uint8_t value = np ? op->props[np->offset] : 0;
        for (Object* t : targets()) {
            if (Property* p = t->cls ? t->cls->find_prop(names().make("Physics")) : nullptr)
                t->props[p->offset] = value;
        }
    } else if (cls == "Engine.SeqAct_Teleport") {
        Object* dest = nullptr;
        std::vector<Object*> d = var_objects(op, "Destination");
        if (!d.empty()) dest = d.front();
        if (dest) {
            Vec3 loc = world_.get_vec(dest, "Location");
            Rot3 rot = world_.get_rot(dest, "Rotation");
            for (Object* t : targets()) {
                Object* actor = t;
                if (actor && !has_class(actor, world_.actor_class())) actor = get_object(actor, "Pawn");
                if (!actor) continue;
                world_.set_vec(actor, "Location", loc);
                if (get_bool(op, "bUpdateRotation")) world_.set_rot(actor, "Rotation", rot);
            }
        }
    } else if (cls == "Engine.SeqAct_ToggleHidden") {
        for (Object* t : targets()) {
            bool hidden = world_.get_bool(t, "bHidden");
            world_.set_bool(t, "bHidden", !hidden);
        }
    } else if (cls == "Engine.SeqAct_CameraFade") {
        stop(op, "camera fade needs a camera; Out and Finished fire at once");
        log_once("Engine.SeqAct_CameraFade",
                 "Kismet camera fade: no camera or post-process system; Out and Finished fire "
                 "immediately");
        for (int i = 0; i < 2; ++i) fire_output(op, i);
    } else if (cls == "AliceGame.SeqAct_SwitchLand") {
        stop(op, "land/archetype switch is not simulated; Out fires as on completion");
        log_once("AliceGame.SeqAct_SwitchLand",
                 "Kismet SwitchLand: the land/archetype switch is not simulated; the output fires "
                 "as on completion");
    } else if (cls == "Engine.SeqAct_MultiLevelStreaming") {
        // ULevelStreaming::SetShouldBeLoaded for every name in Levels; the
        // latency runs in Update until the levels are loaded (and visible,
        // when bMakeVisibleAfterLoad).
        std::vector<std::string> levels = combo_level_names(op, "Levels");
        Streaming* streaming = streaming_instance();
        if (streaming) {
            bool visible = get_bool(op, "bMakeVisibleAfterLoad");
            for (const std::string& name : levels) streaming->request(name, visible);
            set_bool(op, "bStatusIsOk", false);
            if (get_bool(op, "bUnloadAllOtherLevels"))
                stop(op, "bUnloadAllOtherLevels is not simulated; the named levels only load");
        }
    } else if (cls == "Engine.SeqAct_LevelStreaming") {
        Streaming* streaming = streaming_instance();
        if (streaming) {
            const std::string name = single_level_name(op);
            if (!name.empty()) streaming->request(name, get_bool(op, "bMakeVisibleAfterLoad"));
            set_bool(op, "bStatusIsOk", false);
        }
    } else if (cls == "Engine.SeqAct_SetSoundMode") {
        stop(op, "the SoundClassesAndModes asset is absent; the sound mode is unchanged");
        log_once("Engine.SeqAct_SetSoundMode",
                 "Kismet SetSoundMode: the SoundClassesAndModes asset is not in the cook; the sound "
                 "mode is unchanged (docs/AUDIO.md)");
    } else if (cls == "Engine.SeqAct_Switch") {
        // USeqAct_Switch: Indices, when cooked, names the outputs to fire;
        // otherwise Index selects one output and advances by IncrementAmount.
        // The cooked switches in this level carry Indices (one entry each), so
        // the runtime must not auto-fire every output.
        set_bool(op, "bAutoActivateOutputLinks", false);
        const std::vector<int> indices = int_array(op, "Indices");
        const int link_count = get_int(op, "LinkCount");
        if (!indices.empty()) {
            for (int idx : indices)
                if (idx >= 0 && (link_count <= 0 || idx < link_count)) fire_output(op, idx);
        } else {
            int idx = get_int(op, "Index");
            if (idx >= 0 && (link_count <= 0 || idx < link_count)) fire_output(op, idx);
            int inc = get_int(op, "IncrementAmount");
            if (inc == 0) inc = 1;
            idx += inc;
            if (get_bool(op, "bLooping") && link_count > 0) idx %= link_count;
            if (uint8_t* a = field(op, "Index")) std::memcpy(a, &idx, 4);
        }
    } else if (cls == "Engine.SeqAct_SetBlockRigidBody") {
        // USeqAct_SetBlockRigidBody: input 0 enables, input 1 disables (the
        // cooked class has two input links and a Targets variable link). The
        // runtime writes the actors' BlockRigidBody flag; there is no physics
        // body to update (docs/KNOWN_DIVERGENCES.md).
        bool enable = input_index == 0;
        if (Property* p = op->cls->find_prop(names().make("bNewBlockRigidBody")))
            if (p->pk == PropKind::Bool) enable = bool_get(p, op->props + p->offset);
        for (Object* t : targets()) {
            if (!t || !t->props || !t->cls) continue;
            if (Property* p = t->cls->find_prop(names().make("BlockRigidBody")))
                if (p->pk == PropKind::Bool) bool_set(p, t->props + p->offset, enable);
        }
        stop(op, "no physics body exists to block; BlockRigidBody is written");
        log_once("Engine.SeqAct_SetBlockRigidBody",
                 "Kismet SetBlockRigidBody: BlockRigidBody is written; no physics body exists to "
                 "update");
    } else if (cls == "Engine.SeqAct_PlaySound" || cls == "AliceGame.SeqAct_Speak") {
        play_sound();
    } else if (cls == "Engine.SeqAct_Delay" || cls == "Engine.SeqAct_WaitForLevelsVisible") {
        // The action starts on activation; the wait or countdown runs in Update.
    } else if (cls == "AliceGame.SeqAct_Chapterpoint") {
        stop(op, "chapter point manager does not load a chapter");
        log_once("AliceGame.SeqAct_Chapterpoint",
                 "Kismet chapter point: the chapter point manager does not load a chapter; the op "
                 "is activated and logged");
    } else if (cls == "AliceGame.SeqAct_Checkpoint") {
        stop(op, "checkpoint save/load data is not implemented");
        log_once("AliceGame.SeqAct_Checkpoint",
                 "Kismet checkpoint: save/load data is not implemented; the script runs and the "
                 "checkpoint manager has no data");
    } else if (cls == "Engine.SeqAct_FinishSequence") {
        stop(op, "FinishSequence ends its sequence; there is no output to fire");
        Object* seq = sequence_of(op);
        if (seq) set_bool(seq, "bActive", false);
    } else if (cls.rfind("Engine.SeqAct_", 0) == 0 || cls.rfind("AliceGame.SeqAct_", 0) == 0) {
        stop(op, "action " + cls + " is not simulated");
    }
}

void Kismet::run_native_update(Object* op, float dt, bool* finished, bool* produced_output) {
    *finished = false;
    *produced_output = false;
    if (!op || !op->cls) {
        *finished = true;
        return;
    }
    const std::string cls = op->cls->path();
    if (cls == "Engine.SeqAct_Delay") {
        if (!get_bool(op, "bDelayActive")) {
            *finished = true;
            return;
        }
        float left = get_float(op, "RemainingTime") - dt;
        uint8_t* a = field(op, "RemainingTime");
        if (a) std::memcpy(a, &left, 4);
        if (left <= 0.f) {
            set_bool(op, "bDelayActive", false);
            for (int i = 0; i < 2; ++i)
                if (fire_output(op, i)) *produced_output = true;
            *finished = true;
        }
    } else if (cls == "Engine.SeqAct_MultiLevelStreaming") {
        Streaming* streaming = streaming_instance();
        if (!streaming) {
            stop(op, "level streaming is not simulated; levels count visible, Finished fires");
            log_once("Engine.SeqAct_MultiLevelStreaming",
                     "Kismet level streaming: the level packages are loaded whole, so the streamed "
                     "levels count as visible and Finished fires");
            fire_output(op, 0);
            *produced_output = true;
            *finished = true;
        } else {
            const std::vector<std::string> levels = combo_level_names(op, "Levels");
            const bool visible = get_bool(op, "bMakeVisibleAfterLoad");
            bool ready = streaming->all_loaded(levels) &&
                         (!visible || streaming->all_visible(levels));
            if (!ready && streaming->any_failed(levels)) {
                stop(op, "a streamed level failed to load; Finished fires to release the sequence");
                log_once("stream:" + op->path(),
                         "Kismet level streaming: a requested level failed to load; the action "
                         "completes so the sequence does not hang");
                ready = true;
            }
            if (ready) {
                set_bool(op, "bStatusIsOk", true);
                fire_output(op, 0);
                *produced_output = true;
                *finished = true;
            }
        }
    } else if (cls == "Engine.SeqAct_LevelStreaming") {
        Streaming* streaming = streaming_instance();
        if (!streaming) {
            *finished = true;
        } else {
            const std::string name = single_level_name(op);
            const bool visible = get_bool(op, "bMakeVisibleAfterLoad");
            bool ready = !name.empty() && streaming->level_loaded(name) &&
                         (!visible || streaming->level_visible(name));
            if (!ready && streaming->any_failed({name})) ready = true;
            if (ready) {
                set_bool(op, "bStatusIsOk", true);
                fire_output(op, 0);
                *produced_output = true;
                *finished = true;
            }
        }
    } else if (cls == "Engine.SeqAct_WaitForLevelsVisible") {
        Streaming* streaming = streaming_instance();
        if (!streaming) {
            stop(op, "level streaming is not simulated; levels count visible, Finished fires");
            log_once("Engine.SeqAct_WaitForLevelsVisible",
                     "Kismet WaitForLevelsVisible: every level package is loaded whole; Finished "
                     "fires on the first update");
            fire_output(op, 0);
            *produced_output = true;
            *finished = true;
        } else {
            const std::vector<std::string> names = name_list(op, "LevelNames");
            bool ready = streaming->all_visible(names);
            if (!ready && streaming->any_failed(names)) {
                stop(op, "a streamed level failed to load; Finished fires to release the sequence");
                ready = true;
            }
            if (ready) {
                fire_output(op, 0);
                *produced_output = true;
                *finished = true;
            }
        }
    } else if (cls == "Engine.SeqAct_PlaySound" || cls == "AliceGame.SeqAct_Speak") {
        if (get_bool(op, "bStopped")) {
            fire_output(op, 2);
            *produced_output = true;
            *finished = true;
            return;
        }
        float left = get_float(op, "SoundDuration") - dt;
        if (uint8_t* a = field(op, "SoundDuration")) std::memcpy(a, &left, 4);
        if (left <= 0.f) {
            fire_output(op, 1);
            *produced_output = true;
            *finished = true;
        }
    } else if (cls == "Engine.SeqAct_Interp") {
        if (!matinee_) {
            *finished = true;
            return;
        }
        bool done;
        {
            perf::Zone z(perf::kMatinee);
            done = matinee_->update(op, dt);
        }
        *finished = done;
    } else if (cls == "Engine.SeqAct_CameraFade") {
        *finished = true;
    } else if (cls == "AliceGame.SeqAct_Chapterpoint") {
        *finished = true;
    } else if (latent(op)) {
        stop(op, "latent action needs a system this runtime does not have");
        log_once("latent:" + cls, "Kismet latent action " + cls +
                                     " needs a system this runtime does not have; it completes at "
                                     "once and its outputs fire");
        Property* p = op->cls->find_prop(names().make("OutputLinks"));
        if (p && p->pk == PropKind::Array) {
            auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
            for (int32_t i = 0; i < arr->num; ++i)
                if (fire_output(op, i)) *produced_output = true;
        }
        *finished = true;
    } else {
        *finished = true;
    }
}

bool Kismet::script_override(Object* op, const char* func) const {
    if (!op) return false;
    // The sound-mode manager asset is not in the cook (docs/AUDIO.md); the
    // cooked Activated would call into that missing object. The native branch
    // logs it and fires Out.
    if (op->cls && op->cls->path() == "Engine.SeqAct_SetSoundMode") return false;
    Function* fn = const_cast<Vm&>(vm_).find_function(op, names().make(func));
    if (!fn) return false;
    return fn->outer && fn->outer != seq_op_class_ && fn->outer != seq_event_class_ &&
           fn->outer != seq_class_;
}

bool Kismet::call_event(Object* op, const char* func) { return world_.event(op, func); }

bool Kismet::call_update(Object* op, float dt, bool* returned_true) {
    Function* fn = vm_.find_function(op, names().make("Update"));
    if (!fn) return false;
    bool bool_return = fn->return_prop && fn->return_prop->pk == PropKind::Bool;
    bool ret = false;
    world_.event_parms(
        op, "Update",
        [&](Function* f, uint8_t* p) {
            for (Property* pr : f->own_props)
                if ((pr->prop_flags & CPF_Parm) && pr->pk == PropKind::Float && !(pr->prop_flags & CPF_ReturnParm)) {
                    std::memcpy(p + pr->offset, &dt, 4);
                    break;
                }
        },
        [&](Function* f, const uint8_t* p) {
            if (bool_return) ret = bool_get(f->return_prop, p + f->return_prop->offset);
        });
    if (returned_true) *returned_true = ret;
    return true;
}

// ---------------------------------------------------------------------------
// Per-tick update
// ---------------------------------------------------------------------------
void Kismet::tick(float dt) {
    if (!initialized_) return;
    const uint64_t find0 = perf::rows[perf::kFindProp].calls;
    const uint64_t name0 = perf::rows[perf::kNameMake].calls;
    ++frame_;
    for (Object* seq : sequences_) {
        if (!seq->props) continue;
        const bool root = get_object(seq, "ParentSequence") == nullptr;
        if (!root && !get_bool(seq, "bActive")) continue;
        process_impulses(seq);
    }
    for (Object* seq : sequences_) {
        auto it = active_ops_.find(seq);
        if (it == active_ops_.end()) continue;
        auto& list = it->second;
        for (size_t i = 0; i < list.size();) {
            ActiveOp& a = list[i];
            if (!a.op) {
                list.erase(list.begin() + long(i));
                continue;
            }
            if (a.activated_frame >= frame_) {
                ++i;  // activated this frame: the first update is the next one
                continue;
            }
            if (a.delay > 0.f) {
                a.delay -= dt;
                if (a.delay > 0.f) {
                    ++i;
                    continue;
                }
            }
            if (!a.started) {
                a.started = true;
                if (is_path(a.op, "Engine.SeqAct_Delay")) {
                    float d = get_float(a.op, "Duration");
                    uint8_t* rem = field(a.op, "RemainingTime");
                    if (rem) std::memcpy(rem, &d, 4);
                    set_bool(a.op, "bDelayActive", true);
                }
            }
            if (is_path(a.op, "AliceGame.SeqAct_Checkpoint") && script_override(a.op, "Update")) {
                bool ret = false;
                call_update(a.op, dt, &ret);
                if (ret || !get_bool(a.op, "bActive")) {
                    deactivate(a.op);
                    list.erase(list.begin() + long(i));
                    continue;
                }
                ++i;
                continue;
            }
            bool finished = false, produced = false;
            run_native_update(a.op, dt, &finished, &produced);
            if (finished) {
                trace("f" + std::to_string(frame_) + " finish " + op_label(a.op));
                deactivate(a.op);
                list.erase(list.begin() + long(i));
                continue;
            }
            (void)produced;
            ++i;
        }
    }
    if (perf::on) {
        perf::rows[perf::kKismetFind].calls += perf::rows[perf::kFindProp].calls - find0;
        perf::rows[perf::kKismetName].calls += perf::rows[perf::kNameMake].calls - name0;
    }
}

void Kismet::deactivate(Object* op) {
    if (!op) return;
    if (matinee_ && interp_class_ && op->is_a(interp_class_)) matinee_->detach(op);
    set_bool(op, "bActive", false);
    if (script_override(op, "Deactivated")) call_event(op, "Deactivated");
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
bool Kismet::activate_event(Object* ev, Object* originator, Object* instigator,
                            const std::vector<int>* output_indices, bool test) {
    if (!ev || !ev->props) return false;
    if (!ev->is_a(seq_event_class_)) return false;
    const bool registered = get_bool(ev, "bRegistered");
    if (!registered) return false;
    if (ev->cls && ev->cls->path() == "Engine.SeqEvent_Used" &&
        !used_check(ev, originator, instigator, true))
        return false;
    if (Property* bEnable = ev->cls->find_prop(names().make("bEnabled")))
        if (bEnable->pk == PropKind::Bool && !bool_get(bEnable, ev->props + bEnable->offset)) return false;
    const int max_trigger = get_int(ev, "MaxTriggerCount");
    const int triggers = get_int(ev, "TriggerCount");
    if (max_trigger > 0 && triggers >= max_trigger) return false;
    const float delay = get_float(ev, "ReTriggerDelay");
    if (delay > 0.f && triggers > 0) {
        const float last = get_float(ev, "ActivationTime");
        if (float(world_.time()) - last < delay) return false;
    }
    if (test) return true;

    set_object(ev, "Originator", originator);
    set_object(ev, "Instigator", instigator);
    if (uint8_t* a = field(ev, "ActivationTime")) {
        float t = float(world_.time());
        std::memcpy(a, &t, 4);
    }
    if (uint8_t* t = field(ev, "TriggerCount")) {
        int32_t v = triggers + 1;
        std::memcpy(t, &v, 4);
    }
    ++event_activations_;
    ++event_class_counts_[ev->cls ? ev->cls->path() : "?"];
    // An event fired on a nested sequence must make that sequence (and its
    // parents) active or the next update would not move its output impulses.
    for (Object* seq = sequence_of(ev); seq; seq = get_object(seq, "ParentSequence"))
        if (!get_bool(seq, "bActive")) set_bool(seq, "bActive", true);

    Property* op = ev->cls->find_prop(names().make("OutputLinks"));
    int count = 0;
    if (op && op->pk == PropKind::Array)
        count = reinterpret_cast<ScriptArray*>(ev->props + op->offset)->num;
    std::vector<int> all;
    const std::vector<int>* indices = output_indices;
    if (!indices) {
        for (int i = 0; i < count; ++i) all.push_back(i);
        indices = &all;
    }
    for (int idx : *indices) {
        if (idx < 0 || idx >= count) continue;
        std::string desc;
        if (op) {
            auto* arr = reinterpret_cast<ScriptArray*>(ev->props + op->offset);
            const int32_t es = stride_of(op);
            if (arr->data && es > 0)
                desc = str_at(n_.ol_desc, static_cast<uint8_t*>(arr->data) + size_t(idx) * size_t(es));
        }
        trace("f" + std::to_string(frame_) + " event " + op_label(ev) + " [" + std::to_string(idx) +
              "] \"" + desc + "\"");
        fire_output(ev, idx);
    }
    publish_variables(ev);
    return true;
}

bool Kismet::touch_check(Object* ev, Object* originator, Object* instigator, bool begin,
                         bool test) {
    if (!ev || !ev->props || !touch_class_ || !ev->is_a(touch_class_)) return false;
    const bool player_only = get_bool(ev, "bPlayerOnly");
    if (player_only) {
        Class* controller_class = lk_.find_class("Engine.Controller");
        Object* controller = instigator ? get_object(instigator, "Controller") : nullptr;
        if (!controller && instigator && controller_class && instigator->is_a(controller_class))
            controller = instigator;
        if (!controller || !get_object(controller, "Player")) {
            trace("f" + std::to_string(frame_) + " touch " + op_label(ev) +
                  " rejected: instigator is not a player pawn");
            return false;
        }
    }
    if (!get_bool(ev, "bAllowDeadPawns") && instigator) {
        Property* hp = instigator->cls ? instigator->cls->find_prop(names().make("Health")) : nullptr;
        if (hp && hp->pk == PropKind::Float) {
            float health = 0.f;
            std::memcpy(&health, instigator->props + hp->offset, 4);
            if (health <= 0.f) {
                trace("f" + std::to_string(frame_) + " touch " + op_label(ev) +
                      " rejected: dead pawn");
                return false;
            }
        }
    }
    auto class_list = [&](const char* prop_name, std::vector<Object*>* out) {
        Property* p = ev->cls->find_prop(names().make(prop_name));
        if (!p || p->pk != PropKind::Array) return;
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(ev->props + p->offset);
        for (int32_t i = 0; arr->data && inner && es > 0 && i < arr->num; ++i) {
            Object* cls = nullptr;
            std::memcpy(&cls, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es),
                        sizeof cls);
            if (cls) out->push_back(cls);
        }
    };
    std::vector<Object*> proximity;
    class_list("ClassProximityTypes", &proximity);
    if (!proximity.empty()) {
        bool match = false;
        for (Object* cls : proximity)
            if (instigator && cls->kind == ObjKind::Class && instigator->is_a(static_cast<Class*>(cls)))
                match = true;
        if (!match) {
            trace("f" + std::to_string(frame_) + " touch " + op_label(ev) +
                  " rejected: class proximity");
            return false;
        }
    }
    std::vector<Object*> ignored;
    class_list("IgnoredClassProximityTypes", &ignored);
    for (Object* cls : ignored)
        if (instigator && cls->kind == ObjKind::Class && instigator->is_a(static_cast<Class*>(cls)))
            return false;
    Object* activator = get_bool(ev, "bUseInstigator") ? instigator : originator;
    const std::vector<int> indices = {begin ? 0 : 1};
    const bool fired = activate_event(ev, activator, instigator, &indices, test);
    if (fired && !test) ++touch_activations_;
    return fired;
}

// USeqEvent_Used::CheckActivate: the player-only flag and class arrays are the
// touch ones; InteractDistance comes from the originator (or the pawn) and
// bAimToInteract requires the originator to be in front of the instigator.
bool Kismet::used_check(Object* ev, Object* originator, Object* instigator, bool test) {
    if (!ev || !ev->props || !ev->cls || ev->cls->path() != "Engine.SeqEvent_Used") return false;
    auto class_list = [&](const char* prop_name, std::vector<Object*>* out) {
        Property* p = ev->cls->find_prop(names().make(prop_name));
        if (!p || p->pk != PropKind::Array) return;
        Property* inner = prop_inner(p);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        auto* arr = reinterpret_cast<ScriptArray*>(ev->props + p->offset);
        for (int32_t i = 0; arr->data && inner && es > 0 && i < arr->num; ++i) {
            Object* cls = nullptr;
            std::memcpy(&cls, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), sizeof cls);
            if (cls) out->push_back(cls);
        }
    };
    if (get_bool(ev, "bPlayerOnly")) {
        Class* controller_class = lk_.find_class("Engine.Controller");
        Object* controller = instigator ? get_object(instigator, "Controller") : nullptr;
        if (!controller && instigator && controller_class && instigator->is_a(controller_class))
            controller = instigator;
        if (!controller || !get_object(controller, "Player")) {
            trace("f" + std::to_string(frame_) + " used " + op_label(ev) +
                  " rejected: instigator is not a player pawn");
            return false;
        }
    }
    std::vector<Object*> proximity;
    class_list("ClassProximityTypes", &proximity);
    if (!proximity.empty()) {
        bool match = false;
        for (Object* cls : proximity)
            if (instigator && cls->kind == ObjKind::Class && instigator->is_a(static_cast<Class*>(cls)))
                match = true;
        if (!match) return false;
    }
    std::vector<Object*> ignored;
    class_list("IgnoredClassProximityTypes", &ignored);
    for (Object* cls : ignored)
        if (instigator && cls->kind == ObjKind::Class && instigator->is_a(static_cast<Class*>(cls)))
            return false;
    if (originator && instigator) {
        const Vec3 o = world_.get_vec(originator, "Location");
        const Vec3 i = world_.get_vec(instigator, "Location");
        const float dx = o.x - i.x, dy = o.y - i.y, dz = o.z - i.z;
        const float distance = detmath::sqrt(dx * dx + dy * dy + dz * dz);
        const float interact = get_float(ev, "InteractDistance");
        if (interact > 0.f && distance > interact) {
            trace("f" + std::to_string(frame_) + " used " + op_label(ev) + " rejected: distance " +
                  format_string("%.1f > %.1f", double(distance), double(interact)));
            return false;
        }
        if (get_bool(ev, "bAimToInteract")) {
            const Rot3 r = world_.get_rot(instigator, "Rotation");
            const double yaw = double(r.yaw) * (6.28318530718 / 65536.0);
            const float fx = detmath::cos(float(yaw)), fy = detmath::sin(float(yaw));
            if (dx * fx + dy * fy < 0.f) {
                trace("f" + std::to_string(frame_) + " used " + op_label(ev) +
                      " rejected: originator is behind the instigator");
                return false;
            }
        }
    }
    if (test) return true;
    const std::vector<int> indices = {0};
    const bool fired = activate_event(ev, originator, instigator, &indices, false);
    if (fired) ++touch_activations_;
    return fired;
}

void Kismet::notify_touch(Object* originator, Object* instigator, bool begin) {
    if (!originator) return;
    auto it = touch_events_.find(originator);
    if (it == touch_events_.end()) return;
    // Copy: an activation can add events to a streamed level.
    const std::vector<Object*> events = it->second;
    for (Object* ev : events) touch_check(ev, originator, instigator, begin, false);
}

// ---------------------------------------------------------------------------
// Variables
// ---------------------------------------------------------------------------
Object* Kismet::resolve_named(Object* var) {
    if (!var) return nullptr;
    Name find = get_name(var, "FindVarName");
    if (find.none()) find = get_name(var, "VarName");
    if (find.none()) return nullptr;
    for (Object* seq = sequence_of(var); seq; seq = get_object(seq, "ParentSequence")) {
        for (Object* o : objects_of_[seq]) {
            if (!o || !o->is_a(seq_var_class_)) continue;
            Name vn = get_name(o, "VarName");
            if (!vn.none() && names().str(vn) == names().str(find)) return o;
        }
    }
    return nullptr;
}

Object* Kismet::var_object(Object* var) {
    if (!var || !var->props || !var->cls) return nullptr;
    Function* fn = vm_.find_function(var, names().make("GetObjectValue"));
    const bool own_getter = fn && fn->outer && fn->outer != seq_var_object_class_;
    if (!own_getter) {
        if (var->cls->find_prop(names().make("ObjValue"))) return get_object(var, "ObjValue");
        return nullptr;
    }
    Object* out = nullptr;
    world_.event_parms(
        var, "GetObjectValue", {},
        [&](Function* f, const uint8_t* p) {
            Property* rp = f->return_prop;
            if (!rp) {
                for (Property* pr : f->own_props)
                    if ((pr->prop_flags & (CPF_OutParm | CPF_ReturnParm)) && pr->pk == PropKind::Object) rp = pr;
            }
            if (rp && rp->pk == PropKind::Object) std::memcpy(&out, p + rp->offset, sizeof out);
        });
    return out;
}

bool Kismet::var_bool(Object* var, bool* ok) {
    *ok = false;
    if (!var) return false;
    if (Object* named = resolve_named(var)) {
        if (named != var) return var_bool(named, ok);
    }
    if (Property* p = var->cls ? var->cls->find_prop(names().make("bValue")) : nullptr) {
        int32_t v = 0;
        std::memcpy(&v, var->props + p->offset, 4);
        *ok = true;
        return v != 0;
    }
    return false;
}

bool Kismet::set_var_bool(Object* var, bool value) {
    if (!var) return false;
    if (Object* named = resolve_named(var)) {
        if (named != var) return set_var_bool(named, value);
    }
    if (Property* p = var->cls ? var->cls->find_prop(names().make("bValue")) : nullptr) {
        int32_t v = value ? 1 : 0;
        std::memcpy(var->props + p->offset, &v, 4);
        return true;
    }
    return false;
}

std::vector<Object*> Kismet::link_objects(Object* op, int link_index, int* desc_index) {
    std::vector<Object*> out;
    if (!op || !op->props) return out;
    Property* p = op->cls->find_prop(names().make("VariableLinks"));
    if (!p || p->pk != PropKind::Array) return out;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    if (!arr->data || es <= 0 || link_index < 0 || link_index >= arr->num) return out;
    uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(link_index) * size_t(es);
    if (desc_index) *desc_index = link_index;
    if (!n_.vl_vars) return out;
    auto* vars = reinterpret_cast<ScriptArray*>(e + n_.vl_vars->offset);
    const int32_t ves = stride_of(n_.vl_vars);
    for (int32_t i = 0; vars->data && ves > 0 && i < vars->num; ++i) {
        Object* v = nullptr;
        std::memcpy(&v, static_cast<uint8_t*>(vars->data) + size_t(i) * size_t(ves), sizeof v);
        if (v) out.push_back(v);
    }
    return out;
}

std::vector<Object*> Kismet::var_objects(Object* op, const char* desc) {
    std::vector<Object*> out;
    if (!op || !op->props) return out;
    Property* p = op->cls->find_prop(names().make("VariableLinks"));
    if (!p || p->pk != PropKind::Array) return out;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (desc && str_at(n_.vl_desc, e) != desc) continue;
        for (Object* v : link_objects(op, i)) {
            if (Object* o = var_object(v)) out.push_back(o);
        }
    }
    return out;
}

std::vector<int> Kismet::var_ints(Object* op, const char* desc) {
    std::vector<int> out;
    if (!op || !op->props) return out;
    Property* p = op->cls->find_prop(names().make("VariableLinks"));
    if (!p || p->pk != PropKind::Array) return out;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (desc && str_at(n_.vl_desc, e) != desc) continue;
        for (Object* v : link_objects(op, i)) {
            bool ok = false;
            bool b = var_bool(v, &ok);
            if (ok) out.push_back(b ? 1 : 0);
        }
    }
    return out;
}

std::vector<Object*> Kismet::named_variables(Object* op, const char* desc) {
    std::vector<Object*> out;
    if (!op || !op->props) return out;
    Property* p = op->cls->find_prop(names().make("VariableLinks"));
    if (!p || p->pk != PropKind::Array) return out;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (desc && str_at(n_.vl_desc, e) != desc) continue;
        for (Object* v : link_objects(op, i)) out.push_back(v);
    }
    return out;
}

void Kismet::populate_variables(Object* op) {
    if (!op || !op->props) return;
    Property* p = op->cls->find_prop(names().make("VariableLinks"));
    if (!p || p->pk != PropKind::Array) return;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (bool_at(n_.vl_write, e)) continue;  // output links are published, not read
        Name pn = name_at(n_.vl_prop, e);
        if (pn.none()) continue;
        Property* dst = op->cls->find_prop(pn);
        if (!dst) continue;
        std::vector<Object*> objs;
        std::vector<int> ints;
        std::vector<float> floats;
        std::vector<std::string> strings;
        for (Object* v : link_objects(op, i)) {
            if (dst->pk == PropKind::Array) {
                if (Object* o = var_object(v)) objs.push_back(o);
            } else if (dst->pk == PropKind::Object || dst->pk == PropKind::Class ||
                       dst->pk == PropKind::Component) {
                if (Object* o = var_object(v)) objs.push_back(o);
            } else if (dst->pk == PropKind::Bool) {
                bool ok = false;
                bool b = var_bool(v, &ok);
                if (ok) ints.push_back(b ? 1 : 0);
            } else if (dst->pk == PropKind::Int || dst->pk == PropKind::Byte) {
                bool ok = false;
                bool b = var_bool(v, &ok);
                if (ok) ints.push_back(b ? 1 : 0);
            } else if (dst->pk == PropKind::Float) {
                if (Property* fv = v->cls ? v->cls->find_prop(names().make("FloatValue")) : nullptr) {
                    float f = 0;
                    std::memcpy(&f, v->props + fv->offset, 4);
                    floats.push_back(f);
                } else {
                    bool ok = false;
                    bool b = var_bool(v, &ok);
                    if (ok) floats.push_back(b ? 1.f : 0.f);
                }
            } else if (dst->pk == PropKind::Name) {
                if (Property* nv = v->cls ? v->cls->find_prop(names().make("VarName")) : nullptr) {
                    Name n;
                    std::memcpy(&n, v->props + nv->offset, sizeof n);
                    if (!n.none()) strings.push_back(names().str(n));
                }
            } else if (dst->pk == PropKind::Str) {
                if (Property* sv = v->cls ? v->cls->find_prop(names().make("StrValue")) : nullptr)
                    strings.push_back(str_get(*reinterpret_cast<ScriptArray*>(v->props + sv->offset)));
            }
        }
        write_link_property(op, dst, objs, ints, floats, strings);
    }
}

void Kismet::write_link_property(Object* op, Property* dst, const std::vector<Object*>& objs,
                                  const std::vector<int>& ints, const std::vector<float>& floats,
                                  const std::vector<std::string>& strings) {
    if (!op || !dst || !op->props) return;
    uint8_t* a = op->props + dst->offset;
    if (dst->pk == PropKind::Array) {
        Property* inner = prop_inner(dst);
        const int32_t es = inner ? prop_element_stride(inner) : 0;
        if (!inner || es <= 0) return;
        auto* arr = reinterpret_cast<ScriptArray*>(a);
        if (inner->pk == PropKind::Object) {
            if (objs.empty()) return;
            array_resize(*arr, int32_t(objs.size()), es);
            for (size_t i = 0; i < objs.size(); ++i)
                std::memcpy(static_cast<uint8_t*>(arr->data) + i * size_t(es), &objs[i], sizeof(Object*));
        } else if (inner->pk == PropKind::Bool) {
            if (ints.empty()) return;
            array_resize(*arr, int32_t(ints.size()), es);
            for (size_t i = 0; i < ints.size(); ++i)
                bool_set(inner, static_cast<uint8_t*>(arr->data) + i * size_t(es), ints[i] != 0);
        }
    } else if (dst->pk == PropKind::Object && !objs.empty()) {
        Object* v = objs.front();
        std::memcpy(a, &v, sizeof v);
    } else if (dst->pk == PropKind::Bool && !ints.empty()) {
        bool_set(dst, a, ints.front() != 0);
    } else if ((dst->pk == PropKind::Int || dst->pk == PropKind::Byte) && !ints.empty()) {
        if (dst->pk == PropKind::Byte) *a = uint8_t(ints.front());
        else std::memcpy(a, &ints.front(), 4);
    } else if (dst->pk == PropKind::Float && !floats.empty()) {
        std::memcpy(a, &floats.front(), 4);
    } else if (dst->pk == PropKind::Name && !strings.empty()) {
        Name n = names().make(strings.front());
        std::memcpy(a, &n, sizeof n);
    } else if (dst->pk == PropKind::Str && !strings.empty()) {
        str_set(*reinterpret_cast<ScriptArray*>(a), strings.front());
    }
}

void Kismet::publish_variables(Object* op) {
    if (!op || !op->props) return;
    Property* p = op->cls->find_prop(names().make("VariableLinks"));
    if (!p || p->pk != PropKind::Array) return;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (!bool_at(n_.vl_write, e)) continue;
        const std::string desc = str_at(n_.vl_desc, e);
        Object* src = nullptr;
        if (desc == "Instigator") src = get_object(op, "Instigator");
        else if (desc == "Originator") src = get_object(op, "Originator");
        else if (Name pn = name_at(n_.vl_prop, e); !pn.none())
            if (Property* dp = op->cls->find_prop(pn))
                if (dp->pk == PropKind::Object) src = object_at(dp, op->props);
        for (Object* v : link_objects(op, i)) {
            if (src) set_object(v, "ObjValue", src);
        }
    }
}

// ---------------------------------------------------------------------------
// Activation helpers used by the natives and the tests
// ---------------------------------------------------------------------------
bool Kismet::activate_output_link(Object* op, int index) { return fire_output(op, index); }

bool Kismet::activate_named_output_link(Object* op, const std::string& desc) {
    if (!op || !op->props) return false;
    Property* p = op->cls->find_prop(names().make("OutputLinks"));
    if (!p || p->pk != PropKind::Array) return false;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (str_at(n_.ol_desc, e) == desc) return fire_output(op, i);
    }
    return false;
}

std::vector<Object*> Kismet::variables_matching(Object* op, Class* want, const std::string& desc) {
    std::vector<Object*> out;
    if (!op || !op->props) return out;
    Property* p = op->cls->find_prop(names().make("VariableLinks"));
    if (!p || p->pk != PropKind::Array) return out;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (!desc.empty() && str_at(n_.vl_desc, e) != desc) continue;
        for (Object* v : link_objects(op, i)) {
            if (want && !v->is_a(want)) continue;
            out.push_back(v);
        }
    }
    return out;
}

std::vector<Object*> Kismet::linked_ops(Object* op, Class* want, bool recurse) {
    std::vector<Object*> out;
    if (!op || !op->props) return out;
    Property* p = op->cls->find_prop(names().make("OutputLinks"));
    if (!p || p->pk != PropKind::Array) return out;
    auto* arr = reinterpret_cast<ScriptArray*>(op->props + p->offset);
    const int32_t es = stride_of(p);
    Property* linksp = prop_of(n_.out_link, "Links");
    for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
        uint8_t* e = static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es);
        if (!linksp) continue;
        auto* links = reinterpret_cast<ScriptArray*>(e + linksp->offset);
        const int32_t les = stride_of(linksp);
        for (int32_t k = 0; links->data && les > 0 && k < links->num; ++k) {
            uint8_t* le = static_cast<uint8_t*>(links->data) + size_t(k) * size_t(les);
            Object* t = object_at(n_.oi_op, le);
            if (!t) continue;
            if (!want || t->is_a(want)) out.push_back(t);
            if (recurse) {
                for (Object* r : linked_ops(t, want, true))
                    if (std::find(out.begin(), out.end(), r) == out.end()) out.push_back(r);
            }
        }
    }
    return out;
}

void Kismet::abort_for(Object* actor) {
    if (!actor) return;
    if (matinee_) matinee_->abort_for(actor);
    for (auto& kv : active_ops_) {
        for (size_t i = 0; i < kv.second.size();) {
            Object* op = kv.second[i].op;
            if (op && get_object(op, "Instigator") == actor) {
                trace("f" + std::to_string(frame_) + " abort " + op_label(op));
                deactivate(op);
                kv.second.erase(kv.second.begin() + long(i));
                continue;
            }
            ++i;
        }
    }
}

void Kismet::update_players_list(Object* var) {
    if (!var || !var->props) return;
    Property* p = var->cls ? var->cls->find_prop(names().make("Players")) : nullptr;
    if (!p || p->pk != PropKind::Array) return;
    Class* pc = lk_.find_class("Engine.PlayerController");
    if (!pc) return;
    std::vector<Object*> players;
    for (Object* a : world_.actors())
        if (a && world_.is_live(a) && a->is_a(pc)) players.push_back(a);
    auto* arr = reinterpret_cast<ScriptArray*>(var->props + p->offset);
    Property* inner = prop_inner(p);
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    if (!inner || es <= 0) return;
    array_resize(*arr, int32_t(players.size()), es);
    for (size_t i = 0; i < players.size(); ++i)
        std::memcpy(static_cast<uint8_t*>(arr->data) + i * size_t(es), &players[i], sizeof(Object*));
}

// ---------------------------------------------------------------------------
// Natives
// ---------------------------------------------------------------------------
namespace {

Kismet& K(Vm& vm, Frame& f) {
    if (!g_kismet) vm.fail(&f, "Kismet native called without a Kismet instance");
    return *g_kismet;
}

bool out_array(Vm& vm, Frame& f, uint8_t* temp, Property** out_prop, ScriptArray** arr) {
    *out_prop = nullptr;
    uint8_t* addr = vm.get_ref(f, temp, out_prop);
    *arr = reinterpret_cast<ScriptArray*>(addr);
    return addr != nullptr && *out_prop && (*out_prop)->pk == PropKind::Array;
}

void fill_object_array(ScriptArray* arr, Property* prop, const std::vector<Object*>& items) {
    Property* inner = prop ? prop_inner(prop) : nullptr;
    const int32_t es = inner ? prop_element_stride(inner) : 0;
    if (!inner || inner->pk != PropKind::Object || es <= 0 || !arr) return;
    array_resize(*arr, int32_t(items.size()), es);
    for (size_t i = 0; i < items.size(); ++i)
        std::memcpy(static_cast<uint8_t*>(arr->data) + i * size_t(es), &items[i], sizeof(Object*));
}

void n_ScriptLog(Vm& vm, Frame& f, Object*, uint8_t*) {
    std::string text = vm.get_str(f);
    bool warning = vm.get_bool(f);
    vm.finish(f);
    if (warning) text = "ScriptWarning: " + text;
    vm.log().push_back(text);
}

void n_SetEnabled(Vm& vm, Frame& f, Object* self, uint8_t*) {
    bool enabled = vm.get_bool(f);
    vm.finish(f);
    set_bool(self, "bEnabled", enabled);
}

void n_ActivateOutputLink(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    int idx = vm.get_int(f);
    vm.finish(f);
    if (r) put_bool(r, K(vm, f).activate_output_link(self, idx));
}

void n_ActivateNamedOutputLink(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    std::string desc = vm.get_str(f);
    vm.finish(f);
    if (r) put_bool(r, K(vm, f).activate_named_output_link(self, desc));
}

void n_ForceActivateInput(Vm& vm, Frame& f, Object* self, uint8_t*) {
    int idx = vm.get_int(f);
    vm.finish(f);
    K(vm, f).activate_input(self, idx);
}

void n_HasLinkedOps(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    bool with_inputs = vm.get_bool(f);
    if (!vm.last_parm_given()) with_inputs = false;
    vm.finish(f);
    Kismet& k = K(vm, f);
    bool has = !k.linked_ops(self, nullptr, false).empty();
    if (!has && with_inputs) {
        Property* p = self->cls->find_prop(names().make("InputLinks"));
        if (p && p->pk == PropKind::Array) {
            auto* arr = reinterpret_cast<ScriptArray*>(self->props + p->offset);
            has = arr->num > 0;
        }
    }
    if (r) put_bool(r, has);
}

void n_GetLinkedObjects(Vm& vm, Frame& f, Object* self, uint8_t*) {
    uint8_t temp[sizeof(ScriptArray)] = {0};
    Property* op = nullptr;
    ScriptArray* arr = nullptr;
    bool have = out_array(vm, f, temp, &op, &arr);
    Object* cls_obj = vm.get_object(f);
    bool recurse = vm.get_bool(f);
    if (!vm.last_parm_given()) recurse = false;
    vm.finish(f);
    if (!have) return;
    Class* want = cls_obj && cls_obj->kind == ObjKind::Class ? static_cast<Class*>(cls_obj) : nullptr;
    fill_object_array(arr, op, K(vm, f).linked_ops(self, want, recurse));
}

void var_list_native(Vm& vm, Frame& f, Object* self, const char* want_path) {
    uint8_t temp[sizeof(ScriptArray)] = {0};
    Property* op = nullptr;
    ScriptArray* arr = nullptr;
    bool have = out_array(vm, f, temp, &op, &arr);
    std::string desc = vm.get_str(f);
    vm.finish(f);
    if (!have) return;
    Kismet& k = K(vm, f);
    Class* want = want_path ? vm.linker().find_class(want_path) : nullptr;
    fill_object_array(arr, op, k.variables_matching(self, want, desc));
}

void n_GetObjectVars(Vm& vm, Frame& f, Object* self, uint8_t*) { var_list_native(vm, f, self, "Engine.SeqVar_Object"); }
void n_GetBoolVars(Vm& vm, Frame& f, Object* self, uint8_t*) { var_list_native(vm, f, self, "Engine.SeqVar_Bool"); }
void n_GetInterpDataVars(Vm& vm, Frame& f, Object* self, uint8_t*) { var_list_native(vm, f, self, "Engine.SeqVar_InterpData"); }

void n_LinkedVariables(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* cls_obj = vm.get_object(f);
    uint8_t temp[sizeof(Object*)] = {0};
    Property* out_prop = nullptr;
    uint8_t* out = vm.get_ref(f, temp, &out_prop);
    std::string desc = vm.get_str(f);
    vm.finish(f);
    Kismet& k = K(vm, f);
    Class* want = cls_obj && cls_obj->kind == ObjKind::Class ? static_cast<Class*>(cls_obj) : nullptr;
    std::vector<Object*> vars = k.variables_matching(self, want, desc);
    size_t next = 0;
    vm.iterate(f, [&]() -> bool {
        if (next >= vars.size()) return false;
        if (out) std::memcpy(out, &vars[next++], sizeof(Object*));
        return true;
    });
}

void n_PopulateLinkedVariableValues(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    K(vm, f).populate_variables(self);
}
void n_PublishLinkedVariableValues(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    K(vm, f).publish_variables(self);
}

// AActor::FindEventsOfClass (script): the engine walks the actor's
// GeneratedEvents array; the cooked script filter returns nothing for the
// instance arrays this runtime builds, so the native answers from the Kismet
// event registry with the same conditions (class, enabled, trigger count,
// originator).
void n_FindEventsOfClass(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* cls_obj = vm.get_object(f);
    uint8_t temp[sizeof(ScriptArray)] = {0};
    Property* out_prop = nullptr;
    ScriptArray* arr = nullptr;
    bool have = out_array(vm, f, temp, &out_prop, &arr);
    bool include_disabled = vm.get_bool(f);
    if (!vm.last_parm_given()) include_disabled = false;
    vm.finish(f);
    Kismet& k = K(vm, f);
    Class* want = cls_obj && cls_obj->kind == ObjKind::Class ? static_cast<Class*>(cls_obj) : nullptr;
    std::vector<Object*> found;
    for (Object* ev : k.events()) {
        if (!ev || !ev->props || !ev->cls) continue;
        if (self && get_object(ev, "Originator") != self) continue;
        if (want && !ev->is_a(want)) continue;
        if (!include_disabled && !get_bool(ev, "bEnabled")) continue;
        const int max = get_int(ev, "MaxTriggerCount");
        if (max > 0 && get_int(ev, "TriggerCount") >= max) continue;
        found.push_back(ev);
    }
    if (have) fill_object_array(arr, out_prop, found);
    if (r) put_bool(r, !found.empty());
}

void n_CheckActivate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* originator = vm.get_object(f);
    Object* instigator = vm.get_object(f);
    bool test = vm.get_bool(f);
    if (!vm.last_parm_given()) test = false;
    std::vector<int> indices;
    bool have_indices = false;
    {
        uint8_t temp[sizeof(ScriptArray)] = {0};
        Property* arr_prop = nullptr;
        auto* arr = reinterpret_cast<ScriptArray*>(vm.get_ref(f, temp, &arr_prop));
        have_indices = f.parm_buffer || vm.last_parm_given();
        if (have_indices && arr_prop && arr_prop->pk == PropKind::Array && arr) {
            Property* inner = prop_inner(arr_prop);
            const int32_t es = inner ? prop_element_stride(inner) : 0;
            for (int32_t i = 0; arr->data && es > 0 && i < arr->num; ++i) {
                int32_t v = 0;
                std::memcpy(&v, static_cast<uint8_t*>(arr->data) + size_t(i) * size_t(es), 4);
                indices.push_back(v);
            }
        }
        if (arr_prop) prop_destroy(arr_prop, temp);
    }
    // bPushTop is the fifth (optional) parameter. Queue priority is not
    // modeled here, but the cooked caller still serializes its empty slot.
    vm.get_bool(f);
    vm.finish(f);
    // SUB_826C2390 passes a null index list for an empty array (all outputs).
    bool ok = K(vm, f).activate_event(self, originator, instigator,
                                     have_indices && !indices.empty() ? &indices : nullptr, test);
    if (r) put_bool(r, ok);
}

void n_CheckTouchActivate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* originator = vm.get_object(f);
    Object* instigator = vm.get_object(f);
    bool test = vm.get_bool(f);
    if (!vm.last_parm_given()) test = false;
    vm.finish(f);
    bool ok = K(vm, f).touch_check(self, originator, instigator, true, test);
    if (r) put_bool(r, ok);
}

void n_CheckUnTouchActivate(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    Object* originator = vm.get_object(f);
    Object* instigator = vm.get_object(f);
    bool test = vm.get_bool(f);
    if (!vm.last_parm_given()) test = false;
    vm.finish(f);
    bool ok = K(vm, f).touch_check(self, originator, instigator, false, test);
    if (r) put_bool(r, ok);
}

void n_ResetDelayActive(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    float d = get_float(self, "Duration");
    if (uint8_t* a = field(self, "RemainingTime")) std::memcpy(a, &d, 4);
    set_bool(self, "bDelayActive", true);
}

void n_AbortFor(Vm& vm, Frame& f, Object*, uint8_t*) {
    Object* actor = vm.get_object(f);
    vm.finish(f);
    K(vm, f).abort_for(actor);
}

void n_InterpSetPosition(Vm& vm, Frame& f, Object* self, uint8_t* r) {
    float pos = vm.get_float(f);
    bool jump = vm.get_bool(f);
    if (!vm.last_parm_given()) jump = false;
    vm.finish(f);
    Kismet& k = K(vm, f);
    if (k.matinee()) k.matinee()->set_position(self, pos, jump);
    if (r) put_bool(r, true);
}
void n_InterpStop(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    Kismet& k = K(vm, f);
    if (k.matinee()) k.matinee()->stop_input(self);
    set_bool(self, "bActive", false);
}
void n_InterpAddPlayer(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* pc = vm.get_object(f);
    vm.finish(f);
    Kismet& k = K(vm, f);
    if (k.matinee()) k.matinee()->add_player_to_director_tracks(self, pc);
}

void n_UpdatePlayersList(Vm& vm, Frame& f, Object* self, uint8_t*) {
    vm.finish(f);
    K(vm, f).update_players_list(self);
}

void n_FindSeqObjectsByClass(Vm& vm, Frame& f, Object* self, uint8_t*) {
    Object* cls_obj = vm.get_object(f);
    bool recursive = vm.get_bool(f);
    uint8_t temp[sizeof(ScriptArray)] = {0};
    Property* op = nullptr;
    ScriptArray* arr = nullptr;
    bool have = out_array(vm, f, temp, &op, &arr);
    vm.finish(f);
    if (!have) return;
    Class* want = cls_obj && cls_obj->kind == ObjKind::Class ? static_cast<Class*>(cls_obj) : nullptr;
    Kismet& k = K(vm, f);
    std::vector<Object*> found;
    for (Object* s : k.sequences()) {
        for (Object* o : k.sequence_objects(s)) {
            if (!o || (want && !o->is_a(want))) continue;
            found.push_back(o);
        }
        if (!recursive) break;  // FindSeqObjectsByClass(DesiredClass, bRecursive, ...)
    }
    // DesiredClass/bRecursive are on the sequence object itself; nested
    // sequences are visited when bRecursive is set.
    if (!recursive) {
        found.clear();
        for (Object* o : k.sequence_objects(self))
            if (o && (!want || o->is_a(want))) found.push_back(o);
    }
    fill_object_array(arr, op, found);
}

void n_FindSeqObjectsByName(Vm& vm, Frame& f, Object* self, uint8_t*) {
    std::string name = vm.get_str(f);
    bool check_comment = vm.get_bool(f);
    uint8_t temp[sizeof(ScriptArray)] = {0};
    Property* op = nullptr;
    ScriptArray* arr = nullptr;
    bool have = out_array(vm, f, temp, &op, &arr);
    bool recursive = vm.get_bool(f);
    if (!vm.last_parm_given()) recursive = false;
    vm.finish(f);
    if (!have) return;
    Kismet& k = K(vm, f);
    std::vector<Object*> found;
    for (Object* s : k.sequences()) {
        for (Object* o : k.sequence_objects(s)) {
            if (!o) continue;
            std::string n = o->name.none() ? std::string() : names().str(o->name);
            std::string c = get_str(o, "ObjComment");
            if (n == name || (check_comment && c == name)) found.push_back(o);
        }
        if (!recursive) break;
    }
    if (!recursive) {
        found.clear();
        for (Object* o : k.sequence_objects(self)) {
            if (!o) continue;
            std::string n = o->name.none() ? std::string() : names().str(o->name);
            std::string c = get_str(o, "ObjComment");
            if (n == name || (check_comment && c == name)) found.push_back(o);
        }
    }
    fill_object_array(arr, op, found);
}

}  // namespace

void Kismet::register_natives() {
    struct E { const char* path; NativeFn fn; };
    static const E table[] = {
        {"Engine.SequenceObject.ScriptLog", n_ScriptLog},
        {"Engine.Sequence.SetEnabled", n_SetEnabled},
        {"Engine.Sequence.FindSeqObjectsByClass", n_FindSeqObjectsByClass},
        {"Engine.Sequence.FindSeqObjectsByName", n_FindSeqObjectsByName},
        {"Engine.SequenceOp.ActivateOutputLink", n_ActivateOutputLink},
        {"Engine.SequenceOp.ActivateNamedOutputLink", n_ActivateNamedOutputLink},
        {"Engine.SequenceOp.ForceActivateInput", n_ForceActivateInput},
        {"Engine.SequenceOp.HasLinkedOps", n_HasLinkedOps},
        {"Engine.SequenceOp.GetLinkedObjects", n_GetLinkedObjects},
        {"Engine.SequenceOp.GetObjectVars", n_GetObjectVars},
        {"Engine.SequenceOp.GetBoolVars", n_GetBoolVars},
        {"Engine.SequenceOp.GetInterpDataVars", n_GetInterpDataVars},
        {"Engine.SequenceOp.LinkedVariables", n_LinkedVariables},
        {"Engine.SequenceOp.PopulateLinkedVariableValues", n_PopulateLinkedVariableValues},
        {"Engine.SequenceOp.PublishLinkedVariableValues", n_PublishLinkedVariableValues},
        {"Engine.Actor.FindEventsOfClass", n_FindEventsOfClass},
        {"Engine.SequenceEvent.CheckActivate", n_CheckActivate},
        {"Engine.SeqEvent_Touch.CheckTouchActivate", n_CheckTouchActivate},
        {"Engine.SeqEvent_Touch.CheckUnTouchActivate", n_CheckUnTouchActivate},
        {"Engine.SeqAct_Delay.ResetDelayActive", n_ResetDelayActive},
        {"Engine.SeqAct_Latent.AbortFor", n_AbortFor},
        {"Engine.SeqAct_Interp.SetPosition", n_InterpSetPosition},
        {"Engine.SeqAct_Interp.Stop", n_InterpStop},
        {"Engine.SeqAct_Interp.AddPlayerToDirectorTracks", n_InterpAddPlayer},
        {"Engine.SeqVar_Player.UpdatePlayersList", n_UpdatePlayersList},
    };
    for (const E& e : table)
        if (!vm_.register_native(e.path, e.fn)) log_.push_back(std::string("kismet native not found: ") + e.path);
    // FindEventsOfClass has a script body in this cook but its filter returns
    // nothing for the instance GeneratedEvents this runtime builds. The engine
    // function is the C++ event scan, so the registered native replaces the
    // script body (as the audio shim does for SeqAct_PlaySound.Activated).
    if (Object* o = lk_.find("Engine.Actor.FindEventsOfClass", "Function")) {
        Function* fn = static_cast<Function*>(o);
        fn->func_flags |= FUNC_Native;
        if (Class* actor = lk_.find_class("Engine.Actor"))
            actor->funcs[name_key(fn->name)] = fn;
    }
}

// ---------------------------------------------------------------------------
// Host hooks
// ---------------------------------------------------------------------------
void register_kismet_natives(Vm& vm, World& world, bool trace) {
    static std::unique_ptr<Kismet> owned;
    owned = std::make_unique<Kismet>(vm.linker(), vm, world);
    g_kismet = owned.get();
    g_kismet->set_trace(trace);
    g_kismet->register_natives();
}

Kismet* kismet_instance() { return g_kismet; }

void kismet_level_start() {
    if (!g_kismet) return;
    std::string err;
    g_kismet->initialize({}, &err);
    g_kismet->level_start();
}

void kismet_tick(float dt) {
    if (g_kismet) g_kismet->tick(dt);
}

std::vector<std::string> Kismet::touch_trace() const {
    std::vector<std::string> out;
    for (const auto& t : trace_lines_) {
        const std::string& s = t.second;
        if (s.find("register ") != std::string::npos) continue;
        if (s.find("Touch") == std::string::npos && s.find("ToggleHidden") == std::string::npos &&
            s.find("touch ") == std::string::npos)
            continue;
        out.push_back(s);
    }
    return out;
}

void kismet_print_summary() {
    if (!g_kismet) return;
    g_kismet->print_summary();
}

std::string kismet_matinee_report() {
    if (!g_kismet || !g_kismet->matinee()) return std::string();
    return g_kismet->matinee()->summary_line();
}

void Kismet::print_summary() const {
    if (trace_on_) {
        std::printf("kismet trace (%zu lines, frame 0 = level start):\n", trace_lines_.size());
        for (const auto& t : trace_lines_) std::printf("  %s\n", t.second.c_str());
    }
    size_t objects = 0;
    for (const auto& kv : objects_of_) objects += kv.second.size();
    std::printf("kismet: %zu sequences (%zu root), %zu objects, %zu events registered, %zu latent now\n",
                sequences_.size(), roots_.size(), objects, events_.size(), latent_count());
    std::printf("kismet: %d op activations, %d event activations, %d frames\n", activations_,
                event_activations_, frame_);
    std::vector<std::tuple<int, std::string, std::string>> rows;
    for (const auto& cls : stops_)
        for (const auto& why : cls.second) rows.emplace_back(why.second, cls.first, why.first);
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        if (std::get<0>(a) != std::get<0>(b)) return std::get<0>(a) > std::get<0>(b);
        if (std::get<1>(a) != std::get<1>(b)) return std::get<1>(a) < std::get<1>(b);
        return std::get<2>(a) < std::get<2>(b);
    });
    std::printf("kismet stops (ranked):\n");
    if (rows.empty()) std::printf("  none\n");
    for (const auto& r : rows)
        std::printf("  %5d  %-42s %s\n", std::get<0>(r), std::get<1>(r).c_str(), std::get<2>(r).c_str());
    if (matinee_) matinee_->print_summary();
    for (const std::string& l : log_) std::printf("  | %s\n", l.c_str());
}

}  // namespace amr
