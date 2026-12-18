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

    // The cooked Pt2 graphs wire AIMoveToActor actions; the latent move kind
    // must be part of the sequence object set rather than falling through to
    // the generic no-op completion.
    auto* move_base = w.linker().find_class("Engine.SeqAct_AIMoveToActor");
    CHECK(move_base);
    int moves = 0;
    for (auto* seq : k.sequences())
        for (auto* node : k.sequence_objects(seq))
            if (move_base && node && node->cls && node->is_a(move_base)) ++moves;
    CHECK(moves >= 1);

    for (const auto& err : w.event_errors()) std::printf("    event-error %dx %s\n", err.second, err.first.c_str());
    for (const auto& miss : rt.vm->missing_natives()) std::printf("    missing-native %s\n", miss.c_str());
    CHECK(w.event_errors().empty());
    CHECK(rt.vm->missing_natives().empty());
}
