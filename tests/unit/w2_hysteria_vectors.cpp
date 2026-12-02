#include "w2_hysteria_vectors.h"

#include "core/game.h"
#include "core/kismet.h"
#include "core/npc_notifies.h"
#include "core/props.h"
#include "core/scenario.h"
#include "core/ui_bridge.h"
#include "core/weapon_contact.h"
#include "core/world.h"

#include <array>
#include <cmath>
#include <cstring>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace amr {
namespace {

void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

template<class T>
T& scalar(World& w, Object* o, const char* name, PropKind kind) {
    auto* p = w.prop_of(o, name);
    check(p && p->pk == kind && p->elem_size == sizeof(T), name);
    return *reinterpret_cast<T*>(o->props + p->offset);
}

Object* exported(const ScenarioFrame& f, const char* package, int number) {
    for (const auto& pkg : f.linker->packages())
        if (pkg->name() == package) {
            Object* o = f.linker->resolve(pkg.get(), number);
            check(o && o->props, "missing cooked vector export");
            return o;
        }
    throw std::runtime_error("missing cooked vector package");
}

void tick(World& w, Object* pawn, float dt) {
    check(w.event_parms(pawn, "CheckHysteriaMode", [&](Function* fn, uint8_t* parms) {
        for (auto* p : fn->own_props)
            if ((p->prop_flags & CPF_Parm) && p->pk == PropKind::Float)
                put_float(parms + p->offset, dt);
    }), "cooked CheckHysteriaMode failed");
}

struct StateRestore {
    Object* actor;
    StateFrame* prior;
    StateFrame staged;
    StateRestore(World& w, Object* a, State* state) : actor(a), prior(a->state) {
        staged.owner = const_cast<Vm*>(&w.vm());
        staged.state = state;
        staged.next_owner = prior;
        actor->state = &staged;
    }
    ~StateRestore() { actor->state = prior; }
};

constexpr std::array<const char*, 7> state_fields{
    "bInHysteriaMode", "bHysteriaPlaying", "bHysteriaTriggered", "bEverAboveRetriggerHealth",
    "bCanHysteriaRetrigger", "bMatchHysteriaModeCondition", "bDeferredLeaveHysteriaMode",
};

bool found(const std::string& line, const char* needle) { return line.find(needle) != std::string::npos; }

void verify_script_tick(const ScenarioFrame& f, Object* manager, Object* horse, std::istream& row) {
    auto& w = *f.world;
    Object* pawn = f.game->pawn;
    int health = 0;
    bool permission, enable, anytime, cinematic, cheat, dead, horse_combo;
    float left, duration, delta;
    int counter;
    row >> health >> permission >> enable >> anytime >> cinematic >> cheat >> dead >> horse_combo
        >> left >> duration >> delta >> counter;
    std::array<bool, 7> inputs{}, expect{};
    for (bool& bit : inputs) row >> bit;
    for (bool& bit : expect) row >> bit;
    float want_left;
    int want_counter;
    std::string want_event;
    row >> want_left >> want_counter;
    check(bool(row), "malformed tick vector");

    scalar<int32_t>(w, pawn, "Health", PropKind::Int) = health;
    w.set_bool(pawn, "bCanHysteria", permission);
    w.set_bool(pawn, "bEnableHysteria", enable);
    w.set_bool(pawn, "bActivateHysterialAnytime", anytime);
    w.set_float(pawn, "HysteriaLeftTime", left);
    w.set_float(pawn, "HysteriaDuration", duration);
    scalar<int32_t>(w, pawn, "HysteriaClockCounter", PropKind::Int) = counter;
    w.set_bool(manager, "bCanHysteria", cheat);
    w.set_bool(f.game->player_input, "bDisableInputInCinematic", cinematic);
    for (size_t i = 0; i < inputs.size(); ++i) w.set_bool(pawn, state_fields[i], inputs[i]);
    w.set_bool(pawn, "bOnQuitHysteriaMode", false);

    w.set_byte(horse, "CurrentComboState", 3);
    w.set_object(pawn, "Weapon", horse_combo ? horse : nullptr);
    auto* dead_state = dead ? f.linker->find("AliceGame.AlicePlayerController.Dead", "State") : nullptr;
    check(!dead || (dead_state && dead_state->kind == ObjKind::State), "missing cooked Dead state");
    const auto* old_state = w.script_state(f.game->player_controller);
    StateRestore control(w, f.game->player_controller,
                         dead_state ? static_cast<State*>(dead_state) : old_state ? old_state->state : nullptr);

    auto* evt = exported(f, "Chapter1_W2_RR_02_S", 995);
    scalar<int32_t>(w, evt, "TriggerCount", PropKind::Int) = 0;
    const auto& trace = w.kismet()->trace_lines();
    const auto begin = trace.size();
    tick(w, pawn, delta);
    for (size_t i = 0; i < expect.size(); ++i) check(w.get_bool(pawn, state_fields[i]) == expect[i], state_fields[i]);
    check(w.get_float(pawn, "HysteriaLeftTime") == want_left, "incorrect remaining time");
    const int32_t actual_counter = scalar<int32_t>(w, pawn, "HysteriaClockCounter", PropKind::Int);
    if (actual_counter != want_counter)
        throw std::runtime_error("incorrect clock counter " + std::to_string(actual_counter) +
                                 ", expected " + std::to_string(want_counter));
    std::vector<std::string> logical;
    bool finished = false;
    for (size_t i = begin; i < trace.size(); ++i) {
        const auto& line = trace[i].second;
        if (found(line, "HUD HysteriaReady")) logical.emplace_back("HysteriaReady");
        if (found(line, "HUD CancelHysteriaReady")) logical.emplace_back("CancelHysteriaReady");
        if (auto pos = line.find("HUD CancelHysteriaCount "); pos != std::string::npos)
            logical.push_back("CancelHysteriaCount:" + line.substr(pos + std::strlen("HUD CancelHysteriaCount ")));
        if (found(line, "EC_Hysteria.Started")) {
            check(found(line, "active=0 playing=0"), "Started not before active and playing");
            logical.emplace_back("EC_Hysteria.Started");
        }
        if (found(line, "EC_Hysteria.Finished")) {
            check(found(line, "active=1"), "Finished not before active was cleared");
            if (inputs[1] && found(line, "playing=0")) logical.emplace_back("StopHysteriaMode");
            logical.emplace_back("EC_Hysteria.Finished");
            finished = true;
        }
    }
    if (!finished && inputs[0] && inputs[1] && !expect[1])
        logical.emplace_back("StopHysteriaMode");
    std::vector<std::string> expected;
    while (row >> want_event) expected.push_back(want_event);
    if (expected != logical) {
        for (const auto& line : logical) std::cerr << "logical " << line << '\n';
        throw std::runtime_error("wrong ordered logical events");
    }
}

struct NotifyRow { Object* notify; float time; };
std::vector<NotifyRow> clip_notifies(World& w, Object* clip) {
    Property* p = w.prop_of(clip, "Notifies");
    auto* inner = prop_inner(p);
    auto* type = prop_struct_type(inner);
    check(p && p->pk == PropKind::Array && inner && type, "missing clip notify array");
    const auto& a = *reinterpret_cast<ScriptArray*>(clip->props + p->offset);
    auto* time = type->find_prop(names().make("Time"));
    auto* notify = type->find_prop(names().make("Notify"));
    check(time && notify, "invalid clip notify structure");
    std::vector<NotifyRow> rows;
    for (int i = 0; i < a.num; ++i) {
        uint8_t* entry = static_cast<uint8_t*>(a.data) + size_t(i) * prop_element_stride(inner);
        NotifyRow row{};
        std::memcpy(&row.notify, entry + notify->offset, sizeof row.notify);
        std::memcpy(&row.time, entry + time->offset, sizeof row.time);
        if (row.notify) rows.push_back(row);
    }
    return rows;
}

void check_radius(World& w, Object* dummy, const std::string& socket, float sec, float reach,
                  float damage, int knockback, int strength, float interval, int hits) {
    check(w.get_bool(dummy, "bRadiusAttackCollisionTestActive"), "dummy radius not active");
    check(names().str(w.get_name(dummy, "RadiusAttackSocket")) == socket &&
          w.get_float(dummy, "RadiusDamageLeftTime") == sec &&
          w.get_float(dummy, "RadiusDamageLength") == reach &&
          w.get_float(dummy, "RadiusDamageValue") == damage &&
          scalar<int32_t>(w, dummy, "CurrentKnockBackParamID", PropKind::Int) == knockback &&
          w.get_byte(dummy, "CurrentDamageStrength") == strength &&
          w.get_float(dummy, "RadiusDamageRetriggerTime") == interval &&
          scalar<int32_t>(w, dummy, "RadiusDamageMaxTriggerCount", PropKind::Int) == hits, "wrong dummy radius arguments");
}

void check_slomo(World& w, uint64_t before, World::SlomoSubmission want) {
    const auto actual = w.last_slomo_submission();
    check(w.slomo_submissions() == before + 1 && actual.min_scale == want.min_scale &&
          actual.decrease == want.decrease && actual.freeze == want.freeze &&
          actual.increase == want.increase && actual.priority == want.priority, "wrong slomo submission");
}

void verify_radius(const ScenarioFrame& f, std::istream& row, Object* dummy) {
    auto& w = *f.world;
    auto* pawn = f.game->pawn;
    bool owned, old_rumble, new_rumble, old_active, new_active;
    row >> owned >> old_rumble >> new_rumble >> old_active >> new_active;
    check(bool(row), "malformed native vector");
    w.set_object(pawn, "DummyWeapon", owned ? dummy : nullptr);
    w.set_bool(pawn, "ActivateRumbleOnWeaponHit", old_rumble);
    w.set_bool(dummy, "bRadiusAttackCollisionTestActive", old_active);
    w.set_bool(dummy, "bMeleeAttackCollisionTestActive", true);
    w.set_weapon_hit_rumble_damage(pawn, 12.f);
    auto* previous = w.get_object(dummy, "RadiusAttackActorList");
    const auto submissions = w.slomo_submissions();
    const auto& trace = w.kismet()->trace_lines();
    const size_t start = trace.size();
    check(w.event_parms(pawn, "TriggerEnterHysteriaRadiusDamage", {}, {}, true), "native Hysteria call failed");
    check(w.get_bool(pawn, "ActivateRumbleOnWeaponHit") == new_rumble &&
          w.weapon_hit_rumble_damage(pawn) == 12.f &&
          w.get_bool(dummy, "bRadiusAttackCollisionTestActive") == new_active &&
          w.get_bool(dummy, "bMeleeAttackCollisionTestActive"), "radius flag write clobbered an unrelated field");
    if (owned) {
        std::string socket;
        float sec, reach, damage, interval;
        int knockback, strength, hits;
        World::SlomoSubmission want;
        row >> socket >> sec >> reach >> damage >> knockback >> strength >> interval >> hits
            >> want.min_scale >> want.decrease >> want.freeze >> want.increase >> want.priority;
        check(bool(row), "missing native setup vector");
        check_radius(w, dummy, socket, sec, reach, damage, knockback, strength, interval, hits);
        check_slomo(w, submissions, want);
        auto* tracker = w.get_object(dummy, "RadiusAttackActorList");
        check(tracker && tracker->outer == dummy && tracker != w.get_object(dummy, "MeleeAttackActorList"),
              "radius tracker is not separately weapon-owned");
        int order = 0;
        for (size_t i = start; i < trace.size(); ++i) {
            const auto& line = trace[i].second;
            if (found(line, "Hysteria native dispatched radius light"))
                check(++order == 1, "light out of order");
            if (found(line, "Alice dummy weapon initial radius ray"))
                check(++order == 2, "surface ray out of order");
            if (found(line, "Hysteria native submitted slomo"))
                check(++order == 3, "slomo out of order");
        }
        check(order == 3, "missing native dispatch stages");
    } else {
        check(trace.size() == start && w.slomo_submissions() == submissions &&
              w.get_object(dummy, "RadiusAttackActorList") == previous, "null dummy dispatched an effect");
    }
    w.set_object(pawn, "DummyWeapon", dummy);
}

void verify_clip(const ScenarioFrame& f, Object* dummy, std::istream& row) {
    auto& w = *f.world;
    int clip_id, radial_id, slomo_id, knockback, hits;
    float radial_time, slomo_time, effect_time, sec, reach;
    std::string name, weapon, socket, strength;
    bool attached, damage_authored;
    World::SlomoSubmission want;
    row >> clip_id >> name >> radial_id >> radial_time >> weapon >> socket >> sec >> reach
        >> damage_authored >> knockback >> strength >> hits >> slomo_id >> slomo_time
        >> want.min_scale >> want.decrease >> want.freeze >> want.increase >> effect_time >> attached;
    check(bool(row) && !damage_authored && strength == "EDSTR_Heavy", "invalid cooked clip vector");
    auto* clip = exported(f, "AliceGame", clip_id);
    check(names().str(w.get_name(clip, "SequenceName")) == name, "wrong sequence name");
    Object *radial = nullptr, *slomo = nullptr, *particle = nullptr;
    for (const auto& item : clip_notifies(w, clip)) {
        auto* notify = item.notify;
        if (notify->export_index == radial_id - 1) {
            check(item.time == radial_time, "wrong radial notify time");
            radial = notify;
        } else if (notify->export_index == slomo_id - 1) {
            check(item.time == slomo_time, "wrong slomo notify time");
            slomo = notify;
        } else if (item.time == effect_time) {
            particle = notify;
        }
    }
    check(radial && slomo && particle, "missing cooked Hysteria notify");
    check(w.get_bool(particle, "bAttach") == attached, "wrong Hysteria particle attachment");
    for (auto* notify : {radial, slomo}) {
        auto* selected = scalar<Object*>(w, notify, "WeaponClass", PropKind::Class);
        check(selected && selected->path() == "AliceGame." + weapon, "wrong authored weapon selection");
    }
    check(w.get_float(radial, "RadiusDamageValue") == w.get_float(radial->cls->cdo, "RadiusDamageValue"),
          "unexpected authored radius damage override");
    auto* equipped = w.get_object(f.game->pawn, "Weapon");
    check(npc_native_notify(w, f.game->pawn, radial), "clip radius dispatch failed");
    check_radius(w, dummy, socket, sec, reach, w.get_float(radial->cls->cdo, "RadiusDamageValue"),
                 knockback, 3, w.get_float(radial, "RetriggerTime"), hits);
    const auto slomo_before = w.slomo_submissions();
    want.priority = w.get_byte(slomo, "Priority");
    check(alice_melee_prediction_notify(w, f.game->pawn, slomo), "clip slomo dispatch failed");
    check_slomo(w, slomo_before, want);
    check(w.get_object(f.game->pawn, "Weapon") == equipped, "clip replaced Alice's equipped weapon");
    w.set_object(f.game->pawn, "DummyWeapon", nullptr);
    check(alice_melee_prediction_notify(w, f.game->pawn, slomo) &&
          w.slomo_submissions() == slomo_before + 1,
          "missing authored dummy fell back to the equipped weapon");
    w.set_object(f.game->pawn, "DummyWeapon", dummy);
}

}  // namespace

Object* stage_hysteria_manager(const ScenarioFrame& f) {
    auto& w = *f.world;
    auto* manager = w.get_object(f.game->player_controller, "CheatManager");
    if (!manager) {
        // Test the retail guard with its cooked CDO, rather than bypassing
        // it in EntryHysteriaMode. The offline startup leaves this slot null.
        manager = w.new_subobject(f.linker->find_class("AliceGame.AliceCheatManager"),
                                  f.game->player_controller);
        check(manager && w.get_bool(manager, "bCanHysteria"), "missing authored Hysteria guard");
        w.set_object(f.game->player_controller, "CheatManager", manager);
    }
    return manager;
}

void run_hysteria_vectors(const ScenarioFrame& f) {
    auto& w = *f.world;
    auto* pawn = f.game->pawn;
    auto* manager = stage_hysteria_manager(f);
    auto* dummy = w.get_object(pawn, "DummyWeapon");
    auto* equipped = w.get_object(pawn, "Weapon");
    auto* horse = w.new_subobject(f.linker->find_class("AliceGame.HobbyHorse"), pawn);
    check(dummy && horse, "missing weapon fixtures");
    // TV-0030 uses the generic CDO, not the live W2 Coalesced threshold.
    auto* cdo = pawn->cls->cdo;
    w.set_float(pawn, "TriggrHealth", 20.f);
    w.set_float(pawn, "ReactiveHealth", 50.f);
    std::string line;
    unsigned count = 0, failures = 0;
    while (std::getline(std::cin, line)) {
        std::istringstream row(line);
        std::string rule, id;
        row >> rule >> id;
        try {
            if (rule == "press") {
                int health;
                bool active, anytime, prior, expected;
                row >> health >> active >> anytime >> prior >> expected;
                check(bool(row), "invalid press vector");
                scalar<int32_t>(w, pawn, "Health", PropKind::Int) = health;
                w.set_bool(pawn, "bInHysteriaMode", active);
                w.set_bool(pawn, "bActivateHysterialAnytime", anytime);
                w.set_bool(pawn, "bHysteriaTriggered", prior);
                check(w.event(pawn, "TriggerHysteria"), "cooked TriggerHysteria failed");
                check(w.get_bool(pawn, "bHysteriaTriggered") == expected &&
                      w.get_bool(pawn, "bInHysteriaMode") == active, "press did not preserve the separate phase");
            } else if (rule == "tick") {
                verify_script_tick(f, manager, horse, row);
            } else if (rule == "native") {
                verify_radius(f, row, dummy);
            } else if (rule == "clip") {
                verify_clip(f, dummy, row);
            } else throw std::runtime_error("unknown Hysteria vector rule");
        } catch (const std::exception& e) {
            std::cerr << "TV-0030 " << id << " FAIL " << e.what() << '\n';
            ++failures;
            continue;
        }
        std::cout << "TV-0030 " << id << " PASS\n";
        ++count;
    }
    check(count == 31 && !failures, "incomplete TV-0030 Hysteria matrix");
    w.set_object(pawn, "Weapon", equipped);
    w.set_bool(pawn, "bCanHysteria", false);
    w.set_bool(pawn, "bInHysteriaMode", false);
    w.set_bool(pawn, "bHysteriaPlaying", false);
    w.set_bool(dummy, "bRadiusAttackCollisionTestActive", false);
    w.set_bool(dummy, "bMeleeAttackCollisionTestActive", false);
    w.set_float(dummy, "RadiusDamageLeftTime", -1.f);
    scalar<int32_t>(w, pawn, "Health", PropKind::Int) = 100;
    w.set_float(pawn, "TriggrHealth", w.get_float(cdo, "TriggrHealth"));
    w.set_float(pawn, "ReactiveHealth", w.get_float(cdo, "ReactiveHealth"));
}

}  // namespace amr
