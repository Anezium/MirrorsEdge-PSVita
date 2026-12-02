#include "core/game.h"
#include "core/kismet.h"
#include "core/movement.h"
#include "core/scenario.h"
#include "core/ue_math.h"

#include "core/npc_notifies.h"
#include "core/streaming.h"
#include "core/world.h"
#include "core/weapon_contact.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>

using namespace amr;

namespace {

class Host final : public ScenarioHost {
public:
    int frame = -1;
    double now_ms() override {
        return std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool, std::string* error) override {
        return Package::load_file(path, Package::Mode::kStream, error);
    }
    bool file_exists(const std::string& path) override { return std::ifstream(path).good(); }
    void log(const std::string& line) override { std::cout << line << '\n'; }
    void error(const std::string& line) override { std::cerr << "f" << frame << " " << line << '\n'; }
};

struct Encounter {
    std::string level;
    int entry;
    bool touch;
    const char* pawn_class;
    int health;
};

Object* resolve(const ScenarioFrame& frame, const std::string& level, int id) {
    for (const auto& pkg : frame.linker->packages())
        if (pkg->name() == level) return frame.linker->resolve(pkg.get(), id);
    return nullptr;
}

bool start(const ScenarioFrame& frame, const std::string& level, int id, bool touch) {
    auto& world = *frame.world;
    auto* entry = resolve(frame, level, id);
    if (!entry || !world.kismet()) return false;
    auto* originator = touch ? world.get_object(entry, "Originator") : entry->outer;
    const std::vector<int> outputs{0};
    const bool accepted = world.kismet()->activate_event(entry, originator, frame.game->pawn, &outputs);
    std::cout << "entry f" << frame.frame << ' ' << id << ' ' << entry->path() << " accepted=" << accepted << '\n';
    return accepted;
}

bool grant_vorpal(const ScenarioFrame& frame) {
    auto& world = *frame.world;
    Object* blade = frame.linker->find_class("AliceGame.VorpalBlade");
    if (!blade) return false;
    return world.event_parms(frame.game->player_controller, "AddNewAliceWeapon",
        [&](Function* fn, uint8_t* parms) {
            for (const Property* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
                if (p->pk == PropKind::Class) put_object(parms + p->offset, blade);
                if (p->pk == PropKind::Int) put_int(parms + p->offset, 1);
            }
        });
}

void stage_alice(const ScenarioFrame& frame, Object* target, float distance, int32_t yaw_offset = 0) {
    auto& world = *frame.world;
    const auto location = world.get_vec(target, "Location");
    const auto rotation = world.get_rot(target, "Rotation");
    float forward[3];
    rot_to_vector(0, rotation.yaw + yaw_offset, forward);
    auto* alice = frame.game->pawn;
    world.set_vec(alice, "Location", {location.x + distance * forward[0],
                                     location.y + distance * forward[1], location.z});
    world.set_vec(alice, "Velocity", {});
    if (distance < 200.f) place_pawn_on_floor(world, alice);
    const Rot3 facing{0, rotation.yaw + yaw_offset + 32768, 0};
    world.set_rot(alice, "Rotation", facing);
    world.set_rot(alice, "DesiredRotation", facing);
    world.set_rot(frame.game->player_controller, "Rotation", facing);
}

// Single pose placement during the wind-up, using the previous animation
// sample to remove traversal/approach from the combat witness. The normal
// notify, shape test and damage dispatch still run on the next weapon tick.
void stage_blade_contact(const ScenarioFrame& frame, Object* target) {
    auto& world = *frame.world;
    Object* alice = frame.game->pawn;
    Object* blade = world.get_object(alice, "Weapon");
    if (!blade || !blade->is_a(frame.linker->find_class("AliceGame.VorpalBlade"))) return;
    auto component = [&](Object* actor) {
        const auto* field = world.prop_of(actor, "Mesh");
        Object* value = nullptr;
        if (field && actor->props) std::memcpy(&value, actor->props + field->offset, sizeof value);
        return value;
    };
    Object* mesh = component(blade);
    Object* target_mesh = component(target);
    auto first_asset = [&](Object* actor, const char* property) -> Object* {
        const auto* field = world.prop_of(actor, property);
        if (!field || field->pk != PropKind::Array || !actor->props) return nullptr;
        const auto& array = *reinterpret_cast<const ScriptArray*>(actor->props + field->offset);
        return array.num > 0 ? static_cast<Object**>(array.data)[0] : nullptr;
    };
    Object* attack_asset = first_asset(blade, "SelfCollisionPhysicsAsset");
    Object* target_asset = first_asset(target, "CollisionPhysicsAssets");
    if (!target_asset) target_asset = world.get_object(target_mesh, "PhysicsAsset");
    std::vector<MeleeBounds> blade_bounds, target_bounds;
    if (!weapon_melee_bounds(world, blade, mesh, attack_asset, blade_bounds, alice) ||
        !weapon_melee_bounds(world, target, target_mesh, target_asset, target_bounds)) return;
    const auto& a = blade_bounds.front();
    const auto& b = target_bounds.front();
    auto loc = world.get_vec(alice, "Location");
    loc.x += (b.min.x + b.max.x - a.min.x - a.max.x) * .5f;
    loc.y += (b.min.y + b.max.y - a.min.y - a.max.y) * .5f;
    loc.z += (b.min.z + b.max.z - a.min.z - a.max.z) * .5f;
    world.set_vec(alice, "Location", loc);
    world.set_vec(alice, "Velocity", {});
}

int32_t health(World& world, Object* pawn) {
    int32_t value{};
    if (const auto* p = world.prop_of(pawn, "Health"); p && pawn->props && p->pk == PropKind::Int)
        std::memcpy(&value, pawn->props + p->offset, sizeof value);
    return value;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) return 2;
    const bool prefix_test = argc == 3 && std::string(argv[2]) == "--verify-prefix";
    if (argc == 3 && !prefix_test) return 2;
    const std::string family = argv[1];
    const bool grub = family == "doomgrub";
    const bool madcap_intro = family == "madcap-intro";
    const bool madcap = family == "madcap" || madcap_intro;
    if (!grub && !madcap && family != "eyepot") return 2;
    const Encounter encounter = grub ? Encounter{"Chapter1_W1_VoT_06", 4099, false, "AliceGameDoomGrubPawn", 5}
        : madcap ? Encounter{"Chapter1_W1_JUNK_01", madcap_intro ? 2719 : 2730, false, "AliceGameMadcapPawn", 30}
                 : Encounter{"Chapter1_W1_TMaker_01", 2913, false, "AliceGameEyePotPawn", 50};
    const char* packages = std::getenv("AMR_PACKAGE_DIR");
    const char* coalesced = std::getenv("AMR_W1_COALESCED");
    if (!packages || !coalesced || !std::ifstream(coalesced).good() ||
        !std::ifstream(std::string(packages) + "/" + encounter.level + "_NPC.upk").good()) {
        std::cout << "W1 family cooked packages and Coalesced_INT.bin are required\n";
        return 77;
    }
    std::cout << std::unitbuf;
    Host host;
    ScenarioOptions opt;
    opt.package_dir = packages;
    opt.coalesced = coalesced;
    opt.ticks = grub ? 1700 : 580;
    if (madcap_intro) {
        std::string input_error;
        if (!parse_input_schedule("accept:181-181,accept:220-220,accept:260-260", &opt.inputs, &input_error))
            return 2;
    }
    opt.every = 30;
    opt.kismet_trace = true;
    opt.start = "w1_blade_approach";
    opt.levels = {"Chapter1_W1_P", encounter.level, encounter.level + "_S", encounter.level + "_NPC"};
    if (madcap) opt.levels.push_back("Chapter1_W1_JUNK_World");
    if (grub) {
        opt.levels.push_back("Chapter1_W1_VoT_06a");
        opt.levels.push_back("Chapter1_W1_VoT_06a_S");
    }
    const auto npc = encounter.level + "_NPC";
    bool admitted = false;
    bool spawned = false;
    bool input_ok = true;
    bool saw_grub_attack = false;
    bool saw_shield = false;
    bool complete = false;
    bool clean = true;
    int deaths = 0;
    int grub_death_outputs = 0;
    size_t next_trace = 0;
    std::string boundary;
    Object* first_pawn = nullptr;
    Object* blade_target = nullptr;
    int last_swing = -100;
    int swings = 0;
    float swing_distance = 100.f;
    int32_t swing_yaw = 0;
    std::map<Object*, int32_t> previous;
    opt.frames.begin = [&](const ScenarioFrame& frame, float*) {
        host.frame = frame.frame;
        auto& world = *frame.world;
        if (frame.frame == 0 && streaming_instance()) {
            // The fixture packages are explicitly resident. Keep spatial
            // streaming from following the staged combat inputs to other rooms.
            streaming_instance()->set_view_location({1.e8f, 1.e8f, 1.e8f});
        }
        if (frame.frame == 2) {
            if (madcap_intro) {
                // Prior-wave outputs are the inputs to this isolated intro
                // witness. Kismet, not the fixture, computes the counter.
                admitted = true;
                for (int id : {2158, 2159, 2160, 2161}) {
                    auto* prefab = resolve(frame, npc, id);
                    if (!prefab || !world.kismet()->activate_named_output_link(prefab, "NPC Dead"))
                        admitted = false;
                }
            } else {
                admitted = start(frame, npc, encounter.entry, encounter.touch);
            }
            if (!admitted || !grant_vorpal(frame)) return input_ok = false;
            // Later encounters assume the completed weapon tutorial.
            world.set_bool(frame.game->pawn, "bCanCombat", true);
        }
        if (!grub && first_pawn && frame.frame == (madcap_intro ? 255 : madcap ? 42 : 91))
            stage_alice(frame, first_pawn, madcap ? 275.f : 1350.f);
        if (grub && first_pawn && frame.frame == 117)
            stage_alice(frame, first_pawn, 285.f);
        if (grub && frame.frame == 250 && !start(frame, npc, 4114, true))
            return input_ok = false;
        if (blade_target && world.is_live(blade_target) && health(world, blade_target) > 0 &&
            frame.frame == last_swing + 5)
            stage_blade_contact(frame, blade_target);
        if (frame.frame >= (grub ? 170 : madcap ? 105 : 310) && frame.frame - last_swing >= 36) {
            blade_target = nullptr;
            for (auto* object : world.actors()) {
                if (!previous.count(object) || !world.is_live(object) || health(world, object) <= 0 ||
                    world.get_bool(object, "bHidden")) continue;
                if (!blade_target) blade_target = object;
                const bool mini_turn = grub && frame.frame >= 310 && swings % 3 == 2;
                const bool desired_target = grub ? (object->archetype->export_index == 152) == mini_turn
                                                : object == first_pawn;
                if (desired_target) {
                    blade_target = object;
                    break;
                }
            }
            if (blade_target) {
                swing_distance = 98.f + 32.f * float(swings % 3);
                swing_yaw = (swings % 4) * 16384;
                ++swings;
                stage_alice(frame, blade_target, swing_distance, swing_yaw);
                last_swing = frame.frame;
                const bool sent = world.event(frame.game->player_controller, "VorpalBladeFirePress");
                auto* weapon = world.get_object(frame.game->pawn, "Weapon");
                std::cout << "vorpal f" << frame.frame << ' ' << blade_target->path() << " dispatched=" << sent
                          << " weapon=" << (weapon ? weapon->path() : "None") << '\n';
                if (!sent) return input_ok = false;
            }
        } else if (frame.frame == last_swing + 1 &&
                   !world.event(frame.game->player_controller, "VorpalBladeFireRelease")) {
            return input_ok = false;
        }
        return true;
    };
    opt.frames.end = [&](const ScenarioFrame& frame, double) {
        auto& world = *frame.world;
        for (auto* object : world.actors()) {
            if (!object || !object->archetype || !object->archetype->package ||
                object->archetype->package->name() != npc || !object->is_a(world.pawn_class()))
                continue;
            const auto hp = health(world, object);
            if (object->archetype->export_index == (grub ? 153 : madcap ? 461 : 146)) {
                saw_grub_attack |= grub && world.get_bool(object, "bSkipBlockingCheckWithAlice");
                saw_shield |= !grub && npc_can_shield(world, object);
            }
            auto it = previous.find(object);
            if (it != previous.end() && it->second == hp) continue;
            if (it != previous.end() && it->second > 0 && hp <= 0 &&
                object->cls == frame.linker->find_class(std::string("AliceGame.") + encounter.pawn_class))
                ++deaths;
            previous[object] = hp;
            std::cout << "pawn f" << frame.frame << " " << object->cls->path() << " arch="
                      << (object->archetype->export_index + 1) << " hp=" << hp << '\n';
            if (hp == encounter.health && object->cls == frame.linker->find_class(
                    std::string("AliceGame.") + encounter.pawn_class)) {
                if (!first_pawn) first_pawn = object;
                spawned = true;
            }
        }
        for (const auto& [message, count] : world.event_errors())
            std::cerr << "boundary f" << frame.frame << ' ' << message << " (" << count << ")\n";
        clean = world.event_errors().empty();
        if (auto* kismet = world.kismet()) {
            const auto& trace = kismet->trace_lines();
            for (; next_trace < trace.size(); ++next_trace) {
                const auto& line = trace[next_trace].second;
                if (line.find("finish sequence") != std::string::npos) {
                    if (line.find("W_DoomGrub_Spawner_Seq") != std::string::npos &&
                        line.find("\"NPC Dead\"") != std::string::npos) ++grub_death_outputs;
                    const char* finish = grub ? "Doom Grub Intro Done" : madcap ? "The combat finished"
                                                                                  : "PlatformA clear";
                    complete |= line.find(finish) != std::string::npos;
                }
                if (line.find("unresolved NPC weapon preparation") != std::string::npos ||
                    line.find("unresolved shield shape") != std::string::npos) {
                    boundary = line;
                    std::cout << "fixture boundary f" << frame.frame << ' ' << line << '\n';
                    break;
                }
            }
        }
        // Stop on the first unsupported combat operation rather than
        // continuing after a dropped hit or notify.
        return clean && boundary.empty() && !(grub && complete && deaths == 4);
    };
    ScenarioStats stats;
    const int result = run_scenario(host, opt, &stats);
    std::cout << "fixture receipt ticks=" << stats.ticks_done << " family_deaths=" << deaths
              << " grub_death_outputs=" << grub_death_outputs << " attack_override=" << saw_grub_attack
              << " shields_active=" << saw_shield << " completion=" << complete << '\n';
    if (result || !admitted || !spawned || !input_ok || !clean) return 1;
    if (!prefix_test) return !(deaths > 0 && complete && boundary.empty());
    // Prefix regressions assert positive witnesses. A missing actor, a lost
    // output or a different boundary must not pass as a completed encounter.
    if (grub) return !(deaths == 4 && grub_death_outputs == 4 && saw_grub_attack);
    if (madcap_intro) return 0;
    if (madcap) return !(saw_shield && boundary.find("unresolved shield shape") != std::string::npos);
    return !(saw_shield && boundary.find("AliceAnimNotify_NPCRangeFireLauch.Notify") != std::string::npos);
}
