// Real-data SP01 Kismet AI coverage: the cooked Edge_Pt2 factories must spawn
// possessed bots and the helicopter, and ticking the world must stay free of
// VM errors and missing natives. The test is gated on ME_SP01_DATA/STAGE like
// the other SP01 receipts; without retail data it passes vacuously.
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

#include "core/kismet.h"
#include "core/me_sp01.h"
#include "test.h"

using namespace amr;

namespace {

int read_int_prop(World& w, Object* o, const char* name) {
    Property* p = w.prop_of(o, name);
    int v = 0;
    if (p && p->pk == PropKind::Int) std::memcpy(&v, o->props + p->offset, 4);
    return v;
}

int live_count(World& w, const char* type) {
    auto* cls = w.linker().find_class(type);
    if (!cls) return 0;
    int count = 0;
    for (auto* actor : w.actors())
        if (actor && actor->is_a(cls) && w.is_live(actor)) ++count;
    return count;
}

}  // namespace

TEST(me_sp01_playable_start_and_pause_reload) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    CHECK(game.error.empty());
    auto& w = session.scene.world;
    bool supers = false;
    session.set_action_observer([&](Object* node, int) {
        if (node && node->cls == rt.linker.find_class("TdGame.SeqAct_TdSupersMessage")) supers = true;
    });
    std::string why;
    if (!session.advance_to_playable_start(why)) throw std::runtime_error(why);
    auto pawn = [&] { return w.get_object(game.player_controller, "Pawn"); };
    auto* rooftop = pawn();
    CHECK(rooftop && rooftop != game.pawn);
    CHECK(session.active_checkpoint() == "After_Intro");
    CHECK(!session.scene.collision.level("Edge_Pt1_CS"));
    const auto pos = w.get_vec(rooftop, "Location");
    std::printf("    After_Intro %.2f %.2f %.2f\n", pos.x, pos.y, pos.z);
    CHECK(std::abs(pos.x - 19309.4f) < 1.f && std::abs(pos.y + 3009.49f) < 1.f);
    CHECK(std::abs(pos.z - 8520.f) < 5.f);
    PadSample pad;
    pad.dt = 1.f / 60;
    pad.ly = 0;
    for (int i = 0; i < 180; ++i) CHECK(session.tick(pad));
    CHECK(supers);
    CHECK(pawn() == rooftop);
    CHECK(w.get_vec(rooftop, "Location").x < pos.x - 100.f);
    for (const auto& e : w.event_errors()) std::printf("    error %s\n", e.first.c_str());
    for (const auto& n : w.vm().missing_natives()) std::printf("    missing %s\n", n.c_str());
    CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::Objectives);
    CHECK(session.press_hud(MeHudKey::Circle) == MeHudAction::Resume);
    const auto key = names().make("XboxTypeS_A");
    CHECK(update_input_key_level(game.player_input, key, InputKeyEvent::Pressed));
    CHECK(session.press_hud(MeHudKey::Start) == MeHudAction::Pause);
    session.press_hud(MeHudKey::Down);
    CHECK(session.press_hud(MeHudKey::Cross) == MeHudAction::LastCheckpoint);
    CHECK(hud.state().menu == MeHudMenu::None);
    CHECK(!input_key_is_down(game.player_input, key));
    CHECK(w.is_live(pawn()) && pawn() != rooftop);
    CHECK(std::abs(w.get_vec(pawn(), "Location").x - pos.x) < 1.f);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}

TEST(me_sp01_td_factories_spawn_possessed_bots_and_helicopter) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    const auto game = session.start();
    CHECK(game.error.empty());
    auto& w = session.scene.world;
    auto& k = *w.kismet();

    // The cooked Pt2 support sequence carries the SWAT/cop factories: 21
    // TdActorFactory actions plus one TdHelicopterFactory. All of them must
    // accept activation input 0 (the retail epilogue wiring).
    auto* base = w.linker().find_class("Engine.SeqAct_ActorFactory");
    auto* td_base = w.linker().find_class("TdGame.SeqAct_TdActorFactory");
    auto* heli_base = w.linker().find_class("TdGame.SeqAct_TdHelicopterFactory");
    CHECK(base && td_base && heli_base);
    int found = 0, td_found = 0, heli_found = 0, accepted = 0;
    for (auto* seq : k.sequences()) {
        for (auto* node : k.sequence_objects(seq)) {
            if (!base || !node || !node->cls || !node->is_a(base)) continue;
            ++found;
            if (td_base && node->is_a(td_base)) ++td_found;
            if (heli_base && node->is_a(heli_base)) ++heli_found;
            accepted += k.activate_input(node, 0) ? 1 : 0;
        }
    }
    CHECK(found == 22);
    CHECK(td_found == 21);
    CHECK(heli_found == 1);
    CHECK(accepted == found);

    PadSample pad;
    pad.dt = 1.f / 60;
    for (int i = 0; i < 240; ++i) CHECK(session.tick(pad));

    // Every spawned pair is a live pawn possessed by its AI controller, and
    // the pawn back-reference agrees.
    CHECK(!k.spawned().empty());
    int possessed = 0;
    for (const auto& pair : k.spawned()) {
        CHECK(pair.pawn && w.is_live(pair.pawn));
        if (!pair.pawn || !pair.controller) continue;
        if (w.get_object(pair.controller, "Pawn") == pair.pawn &&
            w.get_object(pair.pawn, "Controller") == pair.controller)
            ++possessed;
    }
    CHECK(possessed == int(k.spawned().size()));
    CHECK(live_count(w, "TdGame.TdBotPawn") >= 20);
    CHECK(live_count(w, "TdGame.TdAIController") >= 20);
    CHECK(live_count(w, "TdGame.TdVehicle_Helicopter") >= 1);
    CHECK(live_count(w, "TdGame.TdAI_HeliController") >= 1);

    // The cooked Pt2 graphs wire AIMoveToActor actions; verify activation,
    // LatentActors tracking, and Input 1 ("Abort") cancellation.
    auto* move_base = w.linker().find_class("Engine.SeqAct_AIMoveToActor");
    CHECK(move_base);
    Object* move_node = nullptr;
    int moves = 0;
    for (auto* seq : k.sequences())
        for (auto* node : k.sequence_objects(seq))
            if (move_base && node && node->cls && node->is_a(move_base)) {
                if (!move_node) move_node = node;
                ++moves;
            }
    CHECK(moves >= 1);
    if (move_node) {
        CHECK(k.activate_input(move_node, 1));  // Abort input link
        CHECK(w.get_bool(move_node, "bAborted"));
        if (Property* lp = w.prop_of(move_node, "LatentActors"); lp && lp->pk == PropKind::Array) {
            const auto* arr = reinterpret_cast<const ScriptArray*>(move_node->props + lp->offset);
            CHECK(arr->num == 0);
        }
    }

    // Verify Engine.Pawn.IsValidEnemyTargetFor uses `self` as the target Pawn
    // and arg 0 as the querier's PlayerReplicationInfo (not a Pawn).
    Object* bot = nullptr;
    auto* bot_cls = w.linker().find_class("TdGame.TdBotPawn");
    for (const auto& pair : k.spawned())
        if (pair.pawn && bot_cls && pair.pawn->is_a(bot_cls)) {
            bot = pair.pawn;
            break;
        }
    CHECK(bot != nullptr && game.pawn != nullptr);
    if (bot && game.pawn) {
        Object* player_pri = w.get_object(game.pawn, "PlayerReplicationInfo");
        if (!player_pri && w.local_player() && w.local_player()->controller())
            player_pri = w.get_object(w.local_player()->controller(), "PlayerReplicationInfo");
        Function* fn_valid = w.linker().find_function(bot->cls, names().make("IsValidEnemyTargetFor"));
        CHECK(fn_valid != nullptr);
        auto call_valid = [&](Object* target_pawn, Object* pri, bool no_pri_is_enemy) -> bool {
            std::vector<uint8_t> parms(size_t(fn_valid->props_size), 0);
            Property* ret_prop = nullptr;
            for (Property* p : fn_valid->own_props) {
                if (!(p->prop_flags & CPF_Parm)) continue;
                if (p->prop_flags & CPF_ReturnParm) {
                    ret_prop = p;
                    continue;
                }
                if (p->pk == PropKind::Object) std::memcpy(parms.data() + p->offset, &pri, sizeof pri);
                else if (p->pk == PropKind::Bool) bool_set(p, parms.data() + p->offset, no_pri_is_enemy);
            }
            rt.vm->call(target_pawn, fn_valid, parms.data(), true);
            return ret_prop && bool_get(ret_prop, parms.data() + ret_prop->offset);
        };
        if (fn_valid) {
            // Bot with player's PRI (and bNoPRIisEnemy=true when bot has no PRI) must be a valid enemy.
            CHECK(call_valid(bot, player_pri, true));
            CHECK(call_valid(bot, nullptr, true));
            CHECK(!call_valid(bot, nullptr, false));
            // Player pawn must not be a valid enemy target for its own PRI.
            if (player_pri) CHECK(!call_valid(game.pawn, player_pri, true));
        }
    }

    for (const auto& err : w.event_errors()) std::printf("    event-error %dx %s\n", err.second, err.first.c_str());
    for (const auto& miss : rt.vm->missing_natives()) std::printf("    missing-native %s\n", miss.c_str());
    CHECK(w.event_errors().empty());
    CHECK(rt.vm->missing_natives().empty());
}

// Behavioral coverage for the AI combat natives: once a bot faces the player
// inside its weapon's combat range, the per-tick enemy tracking on the AI
// controller must produce the distances/directions the scripts consume, and
// the firing-state classification must follow the PC rules (combat range at
// 800 units with the default combat weapon table).
TEST(me_sp01_bot_combat_distances_and_firing_state) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    const auto game = session.start();
    CHECK(game.error.empty());
    auto& w = session.scene.world;
    auto& k = *w.kismet();

    auto* base = w.linker().find_class("Engine.SeqAct_ActorFactory");
    for (auto* seq : k.sequences())
        for (auto* node : k.sequence_objects(seq))
            if (base && node && node->cls && node->is_a(base)) k.activate_input(node, 0);

    PadSample pad;
    pad.dt = 1.f / 60;
    for (int i = 0; i < 120; ++i) CHECK(session.tick(pad));

    Object* bot = nullptr, *ctrl = nullptr;
    auto* bot_cls = w.linker().find_class("TdGame.TdBotPawn");
    for (const auto& pair : k.spawned())
        if (pair.pawn && pair.controller && bot_cls && pair.pawn->is_a(bot_cls)) {
            bot = pair.pawn;
            ctrl = pair.controller;
            break;
        }
    CHECK(bot != nullptr && ctrl != nullptr && game.pawn != nullptr);
    if (!bot || !ctrl || !game.pawn) return;

    // The factory spawn chain must equip the bots: SetupTemplate is designed
    // by retail as a multi-phase setup re-invoked from streaming completion
    // callbacks, ending with the inventory, weapon selection and combat
    // senses populated.
    int teams = 0, weapons = 0, total = 0, fully_setup = 0;
    for (const auto& pair : k.spawned()) {
        if (!pair.controller) continue;
        ++total;
        if (w.get_object(pair.controller, "Team")) ++teams;
        if (w.get_object(pair.pawn, "MyWeapon") || w.get_object(pair.pawn, "Weapon")) ++weapons;
        if (read_int_prop(w, pair.pawn, "SetupTemplateCount") >= 4) ++fully_setup;
    }
    std::printf("    combat-setup controllers=%d teams=%d weapons=%d setup-complete=%d\n",
                total, teams, weapons, fully_setup);
    CHECK(total >= 20);
    CHECK(weapons >= 20);
    CHECK(teams >= 1);
    CHECK(fully_setup >= 20);

    // Put the bot 800 units in front of the player (inside the default
    // CombatRange_Max=3000, outside the 240000 near threshold squared) and
    // make the player its enemy.
    const Vec3 pp = w.get_vec(game.pawn, "Location");
    w.set_vec(bot, "Location", {pp.x + 800.f, pp.y, pp.z});
    w.set_object(ctrl, "Enemy", game.pawn);
    for (int i = 0; i < 30; ++i) CHECK(session.tick(pad));

    const float dist_sq = w.get_float(ctrl, "EnemyDistanceSq");
    const float dist = w.get_float(ctrl, "EnemyDistance");
    const float dist2d = w.get_float(ctrl, "EnemyDistance2d");
    const Vec3 dir = w.get_vec(ctrl, "EnemyDir");
    std::printf("    enemy-tracking sq=%.1f dist=%.1f dist2d=%.1f dir=(%.3f,%.3f,%.3f) mood=%d range=%d\n",
                dist_sq, dist, dist2d, dir.x, dir.y, dir.z,
                int(w.get_byte(bot, "FiringMood")), int(w.get_byte(bot, "FiringRange")));
    std::printf("    burst min=%d max=%d delay=(%.2f,%.2f)\n",
                read_int_prop(w, bot, "CurrentBurstMin"), read_int_prop(w, bot, "CurrentBurstMax"),
                w.get_float(bot, "BurstDelayMin"), w.get_float(bot, "BurstDelayMax"));

    // The enemy vector maintenance runs in PostSuperTick every tick.
    CHECK(dist_sq > 700.f*700.f && dist_sq < 900.f*900.f);
    CHECK(dist > 700.f && dist < 900.f);
    CHECK(dist2d > 700.f && dist2d < 900.f);
    // Direction bot -> enemy is -X here, normalized.
    CHECK(dir.x < -0.95f);
    CHECK(dir.z > -0.2f && dir.z < 0.2f);
    // The firing-state classification populated the burst table from the
    // equipped weapon.
    CHECK(read_int_prop(w, bot, "CurrentBurstMin") >= 1);
    CHECK(read_int_prop(w, bot, "CurrentBurstMax") >= read_int_prop(w, bot, "CurrentBurstMin"));
    CHECK(w.get_float(bot, "BurstDelayMin") > 0.f);

    for (const auto& err : w.event_errors()) std::printf("    event-error %dx %s\n", err.second, err.first.c_str());
    for (const auto& miss : rt.vm->missing_natives()) std::printf("    missing-native %s\n", miss.c_str());
    CHECK(w.event_errors().empty());
    CHECK(rt.vm->missing_natives().empty());
}

// Behavioral coverage for the retail combat damage loop: a spawned bot must
// take script-driven damage through the cooked TakeDamage chain, die when its
// health is exhausted, and Faith must regenerate health after avoiding damage
// long enough, exactly as the TdPlayerPawn script drives it.
TEST(me_sp01_bot_damage_death_and_player_regen) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const std::string root(stage);
    const auto levels = sp01::read_levels(root + "/zone0.levels");
    MeRuntime rt;
    sp01::boot(rt, data, root + "/plain", levels, "FRA");
    sp01::Session session(rt);
    session.prepare(levels, root);
    const auto game = session.start();
    CHECK(game.error.empty());
    auto& w = session.scene.world;
    auto& k = *w.kismet();

    auto* base = w.linker().find_class("Engine.SeqAct_ActorFactory");
    for (auto* seq : k.sequences())
        for (auto* node : k.sequence_objects(seq))
            if (base && node && node->cls && node->is_a(base)) k.activate_input(node, 0);

    PadSample pad;
    pad.dt = 1.f / 60;
    for (int i = 0; i < 120; ++i) CHECK(session.tick(pad));
    Object* bot = nullptr, *ctrl = nullptr;
    auto* bot_cls = w.linker().find_class("TdGame.TdBotPawn");
    for (const auto& pair : k.spawned())
        if (pair.pawn && pair.controller && bot_cls && pair.pawn->is_a(bot_cls)) {
            bot = pair.pawn;
            ctrl = pair.controller;
            break;
        }
    CHECK(bot && ctrl && game.pawn);
    if (!bot || !ctrl || !game.pawn) return;

    Object* dmg_type = w.linker().find_class("Engine.DamageType");
    Object* player_ctrl = w.get_object(game.pawn, "Controller");
    auto deal_damage = [&](Object* victim, int amount) {
        const Vec3 loc = w.get_vec(victim, "Location");
        return w.event_parms(victim, "TakeDamage", [&](Function* fn, uint8_t* parms) {
            for (Property* p : fn->own_props) {
                if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
                const std::string pn = names().str(p->name);
                if ((pn == "Damage" || pn == "DamageAmount") && p->pk == PropKind::Int) {
                    std::memcpy(parms + p->offset, &amount, sizeof amount);
                } else if (pn == "EventInstigator" && p->pk == PropKind::Object) {
                    std::memcpy(parms + p->offset, &player_ctrl, sizeof player_ctrl);
                } else if (pn == "InstigatedBy" && p->pk == PropKind::Object) {
                    // UE3 TakeDamage's InstigatedBy is the instigating Controller;
                    // the script dereferences it as one (InstigatedBy.Pawn).
                    std::memcpy(parms + p->offset, &player_ctrl, sizeof player_ctrl);
                } else if (pn == "HitLocation" && p->pk == PropKind::Struct) {
                    std::memcpy(parms + p->offset, &loc, sizeof loc);
                } else if (pn == "DamageType" && (p->pk == PropKind::Object || p->pk == PropKind::Class)) {
                    std::memcpy(parms + p->offset, &dmg_type, sizeof dmg_type);
                }
            }
        });
    };

    // Non-lethal damage reduces the bot's scripted health.
    const int health0 = read_int_prop(w, bot, "Health");
    CHECK(health0 > 0);
    CHECK(deal_damage(bot, 10));
    int health1 = read_int_prop(w, bot, "Health");
    std::printf("    bot-damage before=%d after10=%d dead=%d\n", health0, health1,
                int(w.get_bool(bot, "bIsDead")));
    CHECK(health1 < health0);

    // Lethal damage kills the bot through the cooked Died chain.
    CHECK(deal_damage(bot, 100000));
    for (int i = 0; i < 30; ++i) CHECK(session.tick(pad));
    const int health2 = read_int_prop(w, bot, "Health");
    const bool dead = w.get_bool(bot, "bIsDead") || health2 <= 0 || !w.is_live(bot);
    std::printf("    bot-death health=%d bIsDead=%d live=%d\n", health2,
                int(w.get_bool(bot, "bIsDead")), int(w.is_live(bot)));
    CHECK(dead);

    // Faith: scripted damage then regeneration over the following seconds.
    const int player_health0 = read_int_prop(w, game.pawn, "Health");
    CHECK(player_health0 > 0);
    CHECK(deal_damage(game.pawn, 30));
    const int player_health1 = read_int_prop(w, game.pawn, "Health");
    std::printf("    player-damage before=%d after=%d\n", player_health0, player_health1);
    CHECK(player_health1 < player_health0);
    for (int i = 0; i < 60 * 8; ++i) CHECK(session.tick(pad));
    const int player_health2 = read_int_prop(w, game.pawn, "Health");
    std::printf("    player-regen after8s=%d (was %d)\n", player_health2, player_health1);
    CHECK(player_health2 > player_health1);

    // Verify TdHudEffectManager.DisplayHit consumes all 3 cooked parameters
    // (HitDir, Damage, DamageType) cleanly (the SP01 fall-damage path) and
    // records live HUD hit_flash telemetry.
    if (Object* hud_obj = w.get_object(player_ctrl, "myHUD")) {
        if (Object* mgr = w.get_object(hud_obj, "EffectManager")) {
            CHECK(w.event_parms(mgr, "DisplayHit", [&](Function* fn, uint8_t* parms) {
                const Vec3 dir{0.f, 0.f, 1.f};
                const int32_t dmg = 40;
                const uint8_t kind = 1;
                for (Property* p : fn->own_props) {
                    if (!(p->prop_flags & CPF_Parm) || (p->prop_flags & CPF_ReturnParm)) continue;
                    const std::string pn = names().str(p->name);
                    if (pn == "HitDir" && p->pk == PropKind::Struct) std::memcpy(parms + p->offset, &dir, sizeof dir);
                    else if (pn == "Damage" && p->pk == PropKind::Int) std::memcpy(parms + p->offset, &dmg, sizeof dmg);
                    else if (pn == "DamageType" && p->pk == PropKind::Byte) *(parms + p->offset) = kind;
                }
            }));
            const auto tele = session.hud_telemetry();
            CHECK(tele.hit_flash > 0.5f);
            CHECK(!tele.reaction_active);
        }
    }

    for (const auto& err : w.event_errors()) std::printf("    event-error %dx %s\n", err.second, err.first.c_str());
    for (const auto& miss : rt.vm->missing_natives()) std::printf("    missing-native %s\n", miss.c_str());
    CHECK(w.event_errors().empty());
    CHECK(rt.vm->missing_natives().empty());
}
