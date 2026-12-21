#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <sstream>
#include <stdexcept>

#include "core/kismet.h"
#include "core/me_placement.h"
#include "core/me_sp01.h"
#include "core/movement.h"
#include "test.h"

using namespace amr;
using namespace amr::campaign;

TEST(me_campaign_story_chain_and_explicit_start) {
    auto* edge = chapter_for_id("sp01a");
    CHECK(edge && edge == chapter_for_map("Edge_p"));
    CHECK(edge->title == "The Edge" && edge->default_checkpoint == "Edge_Start");
    auto* flight = chapter_for_map(edge->completion.map);
    CHECK(flight && flight == chapter_for_id("SP01b") && flight->title == "Flight");
    CHECK(flight->default_checkpoint == "Start" && edge->completion.checkpoint == "Start");
    CHECK(flight->checkpoint("START")->zone == 0 && flight->checkpoint("ChaseFlyby")->zone == 1);
    CHECK(flight->checkpoint("ofFICE")->zone == 2 && !flight->checkpoint("Edge_Start"));
    CHECK(flight->assets == Levels{"FX_TextureGeneric"});
    auto* jack = chapter_for_map(flight->completion.map);
    CHECK(jack && jack == chapter_for_id("SP02") && jack == chapter_for_map("stormdrain_P"));
    CHECK(jack->title == "Jacknife" && jack->checkpoint("cAnAlS")->zone == 0);
    CHECK(jack->default_checkpoint == "Canals" && flight->completion.checkpoint == "Canals");
    CHECK(jack->assets == Levels({"FX_TextureGeneric", "A_VO_SP_Static"}));
    CHECK(jack->completion.map == "Cranes_p" && jack->completion.checkpoint == "SP03_Start");
    CHECK(!chapter_for_map("Cranes_p") && !chapter_for_id("SP03"));
}

TEST(me_campaign_authored_sets_and_unloads) {
    auto verify = [](const char* id, size_t count, size_t groups, const std::vector<size_t>& sizes) {
        const auto& spec = *chapter_for_id(id);
        CHECK_EQ(spec.sublevels.size(), count);
        CHECK_EQ(spec.unload_groups.size(), groups);
        CHECK_EQ(spec.zones.size(), sizes.size());
        CHECK_EQ(std::set<std::string>(spec.sublevels.begin(), spec.sublevels.end()).size(), count);
        for (const auto& group : spec.unload_groups) {
            CHECK_EQ(std::set<std::string>(group.begin(), group.end()).size(), group.size());
            for (const auto& name : group) CHECK(spec.sublevel(name));
        }
        for (size_t i = 0; i < sizes.size(); ++i) {
            const auto& zone = spec.zones.at(i);
            CHECK_EQ(zone.size(), sizes[i]);
            CHECK_EQ(std::set<std::string>(zone.begin(), zone.end()).size(), zone.size());
            CHECK(zone.front() == spec.persistent);
            const auto packages = chapter_packages(zone);
            CHECK_EQ(packages.size(), 8 + spec.assets.size() + zone.size());
            CHECK(std::equal(spec.assets.begin(), spec.assets.end(), packages.begin() + 8));
            CHECK(std::equal(zone.rbegin(), zone.rend(), packages.rbegin()));
        }
    };
    verify("SP01a", 23, 2, {19, 17, 15});
    verify("SP01b", 57, 7, {15, 21, 18, 17, 18, 17, 18, 18, 16});
    verify("SP02", 68, 10, {16, 21, 17, 16, 13, 20, 21, 18, 23, 17, 16});
}

TEST(me_campaign_manifest_rejects_non_authored_sets) {
    const auto& zone = chapter_for_map("Escape_p")->zones[0];
    auto read = [](const Levels& levels) {
        std::stringstream input;
        for (const auto& level : levels) input << level << "\r\n";
        return read_chapter_levels(input);
    };
    Levels reversed = zone;
    std::reverse(reversed.begin() + 1, reversed.end());
    CHECK(read(reversed) == zone);
    auto reject = [&](const Levels& levels) {
        bool rejected = false;
        try { read(levels); } catch (const std::runtime_error&) { rejected = true; }
        CHECK(rejected);
    };
    reject({});
    reject({"Escape_p"});
    reject({"Cranes_p", "Cranes_bac"});
    std::swap(reversed.front(), reversed.back());
    reject(reversed);
    for (const char* bad : {"Escape_Unknown", "../Escape_Intro", "Escape_Intro\\file", "Escape_Intro.upk",
                            "Stormdrain_bac", "Escape_Off", "Escape_p", "escape_p", "FX_TextureGeneric",
                            "Escape_Intro", "eScApE_InTrO"}) {
        auto levels = zone;
        levels[1] = bad;
        reject(levels);
    }
}

namespace {
namespace fs = std::filesystem;

// Cook against this exact core revision in a private scratch directory.
// The expanded PC package stage is read-only.
struct Scratch {
    fs::path root = fs::temp_directory_path() /
        ("me-campaign-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch() {
        if (!fs::create_directory(root)) throw std::runtime_error("campaign scratch directory exists");
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

void cook(Linker& lk, const Levels& levels, const fs::path& dir) {
    fs::create_directories(dir);
    LevelCollisionSourceHashes hashes;
    for (const auto& level : levels) {
        LevelCollisionIdentity id;
        std::string why;
        CollisionGeometry mesh, brushes;
        if (!level_collision_identity(lk, level, "", &id, &why, &hashes, 3) ||
            !mesh.cook_level_instanced((dir / (level + ".alc")).string(), lk, level, id.key, id.sources, &why) ||
            mesh.stats().bad_exports || mesh.stats().missing_meshes || !brushes.build_me_volumes(lk, level, &why))
            throw std::runtime_error(level + ": " + why);
        if (!brushes.triangle_count()) continue;
        me_volume_key(id.key);
        if (!brushes.save_level_instanced((dir / (level + ".volumes.alc")).string(), lk, id.key, id.sources, &why))
            throw std::runtime_error(level + ": " + why);
    }
}

void live(const char* map, const char* point, int hz, int ticks, bool resume = false) try {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* plain = std::getenv("ME_CAMPAIGN_PLAIN");
    if (!data || !plain) {
        std::printf("    SKIP %s/%s requires ME_SP01_DATA and ME_CAMPAIGN_PLAIN\n", map, point);
        return;
    }
    const auto& chapter = *chapter_for_map(map);
    const auto& target = chapter.zones.at(chapter.checkpoint(point)->zone);
    const auto& levels = resume ? chapter.zones.front() : target;
    Scratch scratch;
    auto prepare = [&](const Levels& zone, const Levels& arriving, const char* directory) {
        MeRuntime cooker;
        sp01::boot(cooker, data, plain, zone, "INT");
        World world(cooker.linker, *cooker.vm);
        instance_me_meshes(world);
        std::string why;
        if (!world.adopt_levels(zone, &why)) throw std::runtime_error(why);
        prepare_collision_cook(world);
        cook(cooker.linker, arriving, scratch.root / directory);
    };
    prepare(levels, levels, "zone0");
    if (resume) {
        Levels arriving;
        fs::create_directory(scratch.root / "plain");
        for (const auto& name : target) {
            if (std::find(levels.begin(), levels.end(), name) != levels.end()) continue;
            arriving.push_back(name);
            const auto file = name + ".upk";
            fs::copy_file(fs::path(plain) / file, scratch.root / "plain" / file);
        }
        prepare(target, arriving, "zone2");
    }
    MeRuntime rt;
    sp01::boot(rt, data, plain, levels, "INT");
    sp01::Session session(rt);
    session.prepare(levels, scratch.root.string());
    auto& w = session.scene.world;
    const auto boot_actors = w.actors().size();
    for (const auto& cp : chapter.checkpoints) {
        auto* start = sp01::checkpoint(w, cp.name);
        CHECK(start && sp01::restore_levels(w, start) == chapter.zones[cp.zone]);
    }
    CHECK_EQ(session.scene.collision.size(), levels.size());
    CHECK(collision_world() == &session.scene.collision);
    for (const auto& level : levels)
        CHECK(bool(session.scene.volumes.level(level)) ==
              (std::find(chapter.volume_levels.begin(), chapter.volume_levels.end(), level) != chapter.volume_levels.end()));
    int tick = 0;
    const bool trace = std::getenv("ME_CAMPAIGN_TRACE") != nullptr;
    w.kismet()->set_trace(trace);
    session.set_action_observer([&](Object* op, int pin) {
        if (!op || !op->package || !op->cls) return;
        if (trace || op->cls->name == names().make("SeqAct_TdCrowdSpawner") ||
            op->cls->name == names().make("SeqAct_ChangeCollision"))
            std::printf("campaign tick=%d %s#%d %s pin=%d\n", tick, op->package->name().c_str(),
                        op->export_index + 1, op->cls->path().c_str(), pin);
    });
    const auto game = session.start();
    if (!game.error.empty()) throw std::runtime_error(game.error);
    CHECK(game.pawn && game.player_start == sp01::checkpoint(w, resume ? chapter.default_checkpoint : point));
    std::string error;
    CHECK(session.advance_to_playable_start(error));
    CHECK(!session.resume_checkpoint("not_a_checkpoint", error));
    if (resume) {
        std::string why;
        if (!session.resume_checkpoint(NameTable::lower(point), why)) throw std::runtime_error(why);
        CHECK(!session.changes.empty());
        CHECK_EQ(session.scene.collision.size(), target.size());
        for (const auto& level : target) CHECK(session.scene.collision.level(level));
    }
    CHECK(session.active_checkpoint() == point);
    PadSample pad;
    pad.dt = 1.f / hz;
    PlayerCameraPOV view;
    auto* cls = rt.linker.find_class("TdGame.TdPlayerPawn");
    while (tick < ticks) {
        ++tick;
        std::string why;
        const bool ok = session.tick(pad);
        if (!session.player_view(view, why) || !ok) {
            for (const auto& e : w.event_errors()) std::printf("event %s\n", e.first.c_str());
            for (const auto& n : rt.vm->missing_natives()) std::printf("missing %s\n", n.c_str());
            throw std::runtime_error(std::string(point) + " tick " + std::to_string(tick) + ": " + why);
        }
        auto* pawn = w.get_object(game.player_controller, "Pawn");
        CHECK(w.is_live(pawn) && pawn->is_a(cls));
        CHECK(std::isfinite(view.fov) && view.fov > 0 && std::isfinite(view.location.x) &&
              std::isfinite(view.location.y) && std::isfinite(view.location.z));
    }
    CHECK_EQ(w.local_player()->ticks(), ticks);
    CHECK(w.event_errors().empty() && rt.vm->missing_natives().empty());
    CHECK(!session.streaming->stats().failed && !session.streaming->stats().tags_failed);
    std::printf("%s/%s resume=%d hz=%d ticks=%d boot_actors=%zu collision=%zu fov=%.2f "
                "activations=%d errors=%zu missing=%zu\n",
                map, point, int(resume), hz, ticks, boot_actors, session.scene.collision.size(), view.fov,
                int(w.kismet()->activations()), w.event_errors().size(), rt.vm->missing_natives().size());
    // Kismet can stop an action without raising a VM error. Report those
    // separately, before injecting the completion action.
    if (trace) {
        w.kismet()->print_summary();
        for (const auto& line : w.kismet()->trace_lines())
            std::printf("frame=%d %s\n", line.first, line.second.c_str());
    } else {
        for (const auto& line : w.kismet()->log())
            if (line.find("Kismet ") == 0 || line.find("Matinee: ") == 0) std::printf("%s\n", line.c_str());
    }
    CHECK(!session.level_completed());
    for (auto* op : rt.linker.objects()) {
        if (!op || op->package != w.world_info()->package || !op->cls ||
            op->cls->name != names().make("SeqAct_TdLevelCompleted")) continue;
        CHECK(w.kismet()->activate_input(op, 0));
        break;
    }
    CHECK(session.level_completed() == &chapter.completion);
    CHECK(w.event_errors().empty() && rt.vm->missing_natives().empty());
} catch (const std::exception& e) {
    std::printf("    %s/%s at %d Hz failed: %s\n", map, point, hz, e.what());
    CHECK(false);
}
}  // namespace

TEST(me_campaign_flight_start_30) { live("Escape_p", "Start", 30, 120); }
TEST(me_campaign_flight_start_60) { live("Escape_p", "Start", 60, 120); }
TEST(me_campaign_flight_office) { live("Escape_p", "Office", 60, 60); }
TEST(me_campaign_resume_office) { live("Escape_p", "Office", 60, 60, true); }
TEST(me_campaign_jacknife_canals_30) { live("Stormdrain_p", "Canals", 30, 120); }
TEST(me_campaign_jacknife_canals_60) { live("Stormdrain_p", "Canals", 60, 120); }
