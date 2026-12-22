#include "world.h"

#include "audio_runtime.h"
#include "kismet.h"
#include "linker.h"
#include "player.h"
#include "props.h"
#include "removal_filter.h"

#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace amr {

// The collection of a level only frees what leaves with that level. A spawned
// actor of the persistent level would stay for the whole session once it is
// destroyed: a dead policeman holds 0.7 MB.
//
// The original frees it at its next collection. That one writes None into
// every property that refers to a destroyed actor (0x01131298, arrays
// 0x011313c0, delegates 0x0113165e), so script never keeps one alive. An
// owned part that is not an actor is an ordinary object there: a reference to
// it keeps it, and through Outer also its actor.
World::DeadActors World::collect_dead_actors(const std::vector<Object*>& used, const DeadHolder& holder) {
    DeadActors out;
    if (!delete_me_ || !actor_class_ || iterating_me_actors_ || !vm_.at_unload_safe_point()) return out;

    // What a destroyed actor owns: every object made by script beneath it.
    // An object of a package stays with its package.
    std::unordered_map<Object*, Object*> owner;  // null: not beneath a destroyed actor
    std::vector<Object*> chain;
    const auto owner_of = [&](Object* o) {
        Object* actor = nullptr;
        chain.clear();
        for (Object* at = o; at && !at->id; at = at->outer) {
            if (const auto it = owner.find(at); it != owner.end()) { actor = it->second; break; }
            chain.push_back(at);
            if (at->is_a(actor_class_) && !is_live(at)) { actor = at; break; }
        }
        for (auto* at : chain) owner.emplace(at, actor);
        return actor;
    };
    std::unordered_set<Object*> dead;
    std::unordered_map<Object*, std::vector<Object*>> parts;  // of each destroyed actor, itself included
    vm_.for_each_created([&](Object& o) {
        if (auto* actor = owner_of(&o)) {
            dead.insert(&o);
            parts[actor].push_back(&o);
        }
    });
    if (dead.empty()) return out;

    // A sound goes on after the end of its actor (0x00b707a0). The collection
    // stops it: a component of a destroyed actor counts as destroyed through
    // its Outer (0x010f4350, then 0x00b70790). A sound that ends by itself is
    // left to finish here and its actor goes at a later collection. A loop,
    // such as the wind of a dead player, would play and hold it for good.
    audio_stop_loops(*this, [&](Object* o) { return dead.count(o) != 0; });

    std::unordered_set<Object*> kept;
    std::vector<Object*> work;
    const RemovalFilter filter(dead);
    const Object* from = nullptr;
    const std::function<void(Object*)> keep = [&](Object* o) {
        if (!o || !filter.contains(o)) return;
        if (holder) holder(from, o);
        // The whole tree stays: its parts find each other by name and Outer.
        Object* actor = owner.at(o);
        if (!kept.insert(actor).second) return;
        for (auto* part : parts.at(actor)) work.push_back(part);
    };
    ReferenceCleaner layouts;
    const auto clear = [&](Object* to) {
        Object* actor = owner.at(to);
        if (to != actor) keep(to);
        else {
            const auto it = owner.find(const_cast<Object*>(from));
            if (it == owner.end() || it->second != actor) { ++out.cleared; return true; }
        }
        return false;
    };
    const auto scan = [&](Object* o) {
        from = o;
        layouts.clear_if(o->cls, o->props, filter, clear);
        keep(o->archetype);
        keep(o->outer);
        vm_.visit_latent_objects(o, keep);
    };
    for (Object* o : lk_.objects()) {
        if (!o) continue;
        scan(o);
        if (o->kind == ObjKind::ScriptStruct) {
            auto* type = static_cast<ScriptStruct*>(o);
            if (!type->defaults.empty()) layouts.clear_if(type, type->defaults.data(), filter, clear);
        }
    }
    vm_.for_each_created([&](Object& o) { if (!dead.count(&o)) scan(&o); });
    from = nullptr;
    for (auto* o : used) keep(o);
    if (kismet_) kismet_->visit_objects(keep);
    audio_visit_objects(*this, keep);
    if (local_player_) local_player_->visit_objects(keep);
    while (!work.empty()) {
        Object* o = work.back();
        work.pop_back();
        scan(o);
    }
    for (auto* actor : kept)
        for (auto* part : parts.at(actor)) dead.erase(part);

    out.kept = kept.size();
    out.actors = parts.size() - kept.size();
    out.objects = dead.size();
    if (!dead.empty()) vm_.free_objects(dead);
    return out;
}

}  // namespace amr
