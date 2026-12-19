// Real-data SP01 Kismet AI coverage: the cooked Edge_Pt2 factories must spawn
// possessed bots and the helicopter, and ticking the world must stay free of
// VM errors and missing natives. The test is gated on ME_SP01_DATA/STAGE like
// the other SP01 receipts; without retail data it passes vacuously.
#include <cstdlib>
#include <string>

#include "core/kismet.h"
#include "core/me_sp01.h"
#include "test.h"

using namespace amr;

namespace {

int live_count(World& w, const char* type) {
    auto* cls = w.linker().find_class(type);
    if (!cls) return 0;
    int count = 0;
    for (auto* actor : w.actors())
        if (actor && actor->is_a(cls) && w.is_live(actor)) ++count;
    return count;
}

}  // namespace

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
