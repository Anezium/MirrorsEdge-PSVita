#include "core/perf.h"
#include <algorithm>
#include <chrono>
#include <thread>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

#include "core/actor_collision.h"
#include "core/anim.h"
#include "core/animtree.h"
#include "core/audio_runtime.h"
#include "core/audio_ring.h"
#include "core/body_blob.h"
#include "core/kismet.h"
#include "core/level_collision.h"
#include "core/me_ai.h"
#include "core/me_sp01.h"
#include "core/me_matinee.h"
#include "core/me_navigation.h"
#include "core/particle_source.h"
#include "core/me_parkour.h"
#include "core/me_save.h"
#include "core/natives_engine.h"
#include "core/scene_binding.h"
#include "core/skelmesh.h"
#include "core/ue_math.h"
#include "temp_dir.h"
#include "test.h"
#include "arrival_trace.h"
#include "host/me_aircraft.h"
#include "vita/me_sp01_vita.h"
#include "vita/scene_file.h"
#include "vita/scene_prefetch.h"
#include "vita/frame_pipeline.h"
#include "vita/scene_app.h"
#include "read_progress.h"

using namespace amr;
using namespace amr::vita;

namespace {

void check_navigation_list(World& w, bool pt2) {
    auto* nav = w.linker().find_class("Engine.NavigationPoint");
    std::unordered_set<Object*> missing;
    for (auto* a : w.actors())
        if (w.is_live(a) && a->is_a(nav)) missing.insert(a);
    CHECK_EQ(missing.size(), pt2 ? 345u : 369u);
    auto* node = w.get_object(w.world_info(), "NavigationPointList");
    Object* tail = nullptr;
    int eligible = 0;
    while (node) {
        if (!missing.erase(node)) {
            CHECK(false);  // cycle or a reference to an unloaded level
            return;
        }
        if (!tail || tail->outer != node->outer) {
            const auto& map = node->package->name();
            if (map == "Edge_p") CHECK_EQ(node->export_index + 1, 1802);
            if (map == "Edge_Pt2_Spt") CHECK_EQ(node->export_index + 1, 7800);
            if (map == "Edge_Pt2_Lw") CHECK_EQ(node->export_index + 1, 1974);
        }
        eligible += w.get_bool(node, "bCanBePlayerNavigationPoint");
        tail = node;
        node = w.get_object(node, "nextNavigationPoint");
    }
    CHECK(missing.empty());
    CHECK_EQ(eligible, 295);
    CHECK(tail && tail->package->name() == "Edge_p" && tail->export_index + 1 == 1799);
}

// A factory that recycles the officer of another one needs him ready.
void activate_sp01_factories(sp01::Session& session, bool recycle) {
    auto& w = session.scene.world;
    auto& k = *w.kismet();
    auto* base = w.linker().find_class("Engine.SeqAct_ActorFactory");
    for (auto* seq : k.sequences())
        for (auto* node : k.sequence_objects(seq))
            if (base && node && node->cls && node->is_a(base) &&
                k.variables_matching(node, nullptr, "RecycleBot 1").empty() != recycle)
                k.activate_input(node, 0);
}

bool tick_until_sp01_levels(Sp01VitaSession& session, const sp01::Levels& want) {
    PadSample pad;
    pad.dt = 1.f / 30;
    for (int frame = 0; frame < 1200; ++frame) {
        if (!session.tick_pad(pad)) return false;
        const auto loaded = session.telemetry().active_maps;
        if (loaded.size() == want.size() &&
            std::is_permutation(loaded.begin(), loaded.end(), want.begin(), want.end()))
            return true;
    }
    return false;
}

void lethal_damage(World& w, Object* victim) {
    CHECK(w.event_parms(victim, "TakeDamage", [&](Function* fn, uint8_t* args) {
        const int damage = 10000;
        const Vec3 loc = w.get_vec(victim, "Location");
        Object* type = w.linker().find_class("Engine.DamageType");
        for (auto* p : fn->own_props) {
            const auto key = names().str(p->name);
            if (key == "Damage" || key == "DamageAmount") std::memcpy(args + p->offset, &damage, sizeof damage);
            if (key == "HitLocation") std::memcpy(args + p->offset, &loc, sizeof loc);
            if (key == "DamageType") std::memcpy(args + p->offset, &type, sizeof type);
        }
    }));
}

bool finite_vertex(const AliceDrawVertex& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

// Live frame logs record the camera. Find the supporting roof at each XY
// instead of treating the eye height as the centre of a collision cylinder.
void probe_roof(MeWorld& scene, Object* pawn, Vec3 centre, int nx, int ny, int step) {
    auto& w = scene.world;
    auto& collision = scene.collision;
    const float radius = actor_shape(w, pawn).half_extent.x;
    CHECK(radius > 0);
    if (!(radius > 0)) return;
    const auto filter = blocking_volume_trace_filter(pawn);
    LineTraceQuery query;
    query.filter = filter ? &filter : nullptr;
    query.complex = cooked_collision_flags() && w.get_bool(pawn, "bCollideComplex");
    query.retail_move_extent = retail_extent_enabled();
    const float floor_radius = query.retail_move_extent ? radius : radius * .70710678f;
    constexpr Vec3 directions[] = {{12,0,0}, {8,8,0}, {0,12,0}, {-8,8,0},
                                   {-12,0,0}, {-8,-8,0}, {0,-12,0}, {8,-8,0}};
    for (float height : {90.f, 61.f}) {
        int starts = 0, contacts = 0, trapped = 0;
        auto check_escape = [&](Vec3 p) {
            SweepHit hit;
            for (const auto& d : directions) {
                if (!collision.sweep_cylinder(p, {p.x+d.x,p.y+d.y,p.z}, radius, height, &hit, &d, &query)
                    || hit.time > 0.f) return;
            }
            if (++trapped <= 3)
                std::printf("    trapped (%.3f %.3f %.3f) h=%.0f triangle=%d depth=%.3f\n",
                            p.x, p.y, p.z, height, hit.triangle, hit.depth);
        };
        for (int i = -nx; i <= nx; ++i) for (int j = -ny; j <= ny; ++j) {
            const float x = centre.x + i*step, y = centre.y + j*step;
            SweepHit floor;
            const bool landed = collision.line_trace({x,y,centre.z+height+250}, {x,y,centre.z+height-180},
                {floor_radius,floor_radius,height}, &floor, nullptr, kDefaultWalkableFloorZ, true,
                SweepContact::Blocking, &query);
            if (!i && !j) {
                CHECK(landed);
                auto* mesh = floor.component ? w.get_object(floor.component, "StaticMesh") : nullptr;
                std::printf("    support %s %s triangle=%d floor=%.2f radius=%.2f\n",
                            collision_source_name(floor.source), mesh ? mesh->path().c_str() : "-",
                            floor.triangle, floor.location.z - height, radius);
            }
            if (!landed) continue;
            Vec3 p = floor.location;
            p.z += 2.15f;
            // A walkable-only cast can see a roof through a parapet. Reject
            // such initial placements, never the swept contacts below.
            const bool occupied = collision.point_check(p, {floor_radius, floor_radius, height});
            if (!i && !j) CHECK(!occupied);
            if (occupied) continue;
            ++starts;
            check_escape(p);
            // End right against the lip, then try to leave it. These are
            // reachable contacts, unlike a grid of starts inside solid props.
            for (const auto& d : directions) {
                SweepHit hit;
                if (!collision.sweep_cylinder(p, {p.x+d.x,p.y+d.y,p.z}, radius, height, &hit, &d, &query))
                    continue;
                ++contacts;
                check_escape(hit.location);
            }
        }
        std::printf("    roof %.0f %.0f h=%.0f starts=%d contacts=%d trapped=%d\n",
                    centre.x, centre.y, height, starts, contacts, trapped);
        CHECK(starts > nx * ny);
        CHECK_EQ(trapped, 0);
    }
}

}  // namespace

TEST(me_sp01_vita_rooftop_escape_sp00) {
    const char* data = std::getenv("ME_SP00_DATA");
    const char* alc = std::getenv("ME_SP00_ALC");
    if (!data && !alc) return;
    CHECK(data && alc);
    if (!data || !alc) return;
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const std::string&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 roof boot failed");
    MeWorld scene(runtime);
    std::string why;
    if (!scene.prepare(alc, why)) throw std::runtime_error(why);
    const auto game = scene.start();
    CHECK(game.error.empty() && game.pawn);
    if (!game.pawn) return;
    for (Vec3 centre : {Vec3{-3097,-7950,5750}, Vec3{-3028,-7938,5750},
                        Vec3{-3049,-7994,5750}, Vec3{-3323,-7915,5750}})
        probe_roof(scene, game.pawn, centre, 12, 12, 4);
    probe_roof(scene, game.pawn, {-2625,-8125,5750}, 113, 16, 20);

    // The slide duct spans X=1057..1121, underside Z=5888. A 61-unit
    // cylinder can pass below it but must not be able to stand up inside.
    auto& collision = scene.collision;
    const float radius = actor_shape(scene.world, game.pawn).half_extent.x;
    SweepHit hit;
    int passages = 0;
    for (float y = -8220; y <= -7800; y += 6) {
        const Vec3 entry{1000,y,5823.15f}, under{1089,y,5823.15f}, exit{1180,y,5823.15f};
        const Vec3 extent{radius * .70710678f, radius * .70710678f, 61};
        if (collision.point_check(entry, extent) || collision.point_check(under, extent) ||
            collision.sweep_cylinder(entry, under, radius, 61, &hit)) continue;
        CHECK(collision.sweep_cylinder(under, {under.x,y,under.z+58}, radius, 61, &hit));
        const bool forward = !collision.sweep_cylinder(under, exit, radius, 61, &hit);
        const bool backward = !collision.sweep_cylinder(under, entry, radius, 61, &hit);
        CHECK(forward || backward);
        if (forward && backward) ++passages;
    }
    CHECK(passages > 0);
}

TEST(me_sp01_vita_rooftop_escape_after_intro) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    const auto levels = sp01::read_levels(std::string(stage) + "/zone0.levels");
    MeRuntime runtime;
    const auto before = body_blob_counters();
    sp01::boot(runtime, data, std::string(stage) + "/plain", levels, "FRA");
    const auto blobs = body_blob_delta(before);
    CHECK_EQ(blobs.packages, 27u);
    CHECK_EQ(blobs.used, 27u);
    CHECK(blobs.bodies > 0 && blobs.misses.empty());
    sp01::Session story(runtime);
    story.prepare(levels, stage);
    const auto game = story.start();
    CHECK(game.error.empty() && game.pawn);
    if (!game.pawn) return;
    std::string why;
    if (!story.advance_to_playable_start(why)) throw std::runtime_error(why);
    CHECK(story.active_checkpoint() == "After_Intro");
    auto* pawn = story.scene.world.get_object(game.player_controller, "Pawn");
    CHECK(story.scene.world.is_live(pawn));
    if (!pawn) return;
    probe_roof(story.scene, pawn, {19301,-3010,8400}, 48, 44, 12);
    probe_roof(story.scene, pawn, {19479,-2379,8424}, 12, 12, 6);
}

TEST(me_aircraft_rotor_mask_and_uv_motion) {
    TextureData diffuse;
    diffuse.format = TextureFormat::DXT1;
    auto& mip = diffuse.mips.emplace_back();
    mip.width = mip.height = 4;
    mip.data = {255,255,0,0,0,0,0,0};
    TextureData mask = diffuse;
    mask.srgb = true;
    mask.mips.front().data = {0,128,0,0,0,0,0,0};  // red = 16/31
    for (bool tail : {false, true}) {
        TextureData tex = diffuse;
        me_rotor_coverage(tex, mask, tail);
        CHECK(tex.format == TextureFormat::DXT5);
        std::vector<uint8_t> bytes;
        std::string why;
        if (!decode_texture_mip(tex.mips.front(), tex.format, &bytes, &why)) throw std::runtime_error(why);
        CHECK_EQ(bytes.size(), 64u);
        for (size_t j = 0; j < bytes.size(); j += 4) {
            for (int c = 0; c < 3; ++c) CHECK_EQ(bytes[j+c], tail ? 0 : 255);
            CHECK_NEAR(float(bytes[j+3]), 60.f, 2.f);
        }
    }
    mask.mips.front().height = 3;
    bool caught = false;
    try { me_rotor_coverage(diffuse, mask, false); } catch (const std::runtime_error&) { caught = true; }
    CHECK(caught);

    MeAircraftSurface m;
    m.update(.5);
    CHECK_NEAR(m.tail[2], .75f, 1.e-6f);
    m.update(2.5);
    CHECK_NEAR(m.tail[2], .75f, 1.e-6f);
    m.update(std::acos(-1.) / 6.);
    CHECK_NEAR(m.main[0], 0.f, 1.e-6f);
    CHECK_NEAR(m.main[1], 1.f, 1.e-6f);
    m.update(0.);
    CHECK_NEAR(m.main[0], 1.f, 1.e-6f);
    CHECK_NEAR(m.main[1], 0.f, 1.e-6f);
    CHECK_NEAR(m.tail[2], 0.f, 1.e-6f);
}

TEST(me_aircraft_window_tangents_and_cube_sampling) {
    MeCubeImage cube;
    const Vec3 axes[6] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    for (int i = 0; i < 6; ++i) {
        auto& f = cube.faces[i];
        f.side = 2;
        for (int j = 0; j < 4; ++j) f.pixels.push_back({float(i),float(j%2),float(j/2)});
        const auto color = cube.sample(axes[i]);
        CHECK_NEAR(color[0], float(i), 1.e-6f);
        CHECK_NEAR(color[1], .5f, 1.e-6f);
        CHECK_NEAR(color[2], .5f, 1.e-6f);
    }
    for (int z = -2; z <= 2; ++z) for (int y = -2; y <= 2; ++y) for (int x = -2; x <= 2; ++x) {
        if (!x && !y && !z) continue;
        const auto uv = me_oct_encode({float(x),float(y),float(z)});
        const auto v = me_oct_direction(uv[0], uv[1]);
        const float norm = std::sqrt(float(x*x + y*y + z*z));
        CHECK_NEAR(v.x, x / norm, 1.e-6f);
        CHECK_NEAR(v.y, y / norm, 1.e-6f);
        CHECK_NEAR(v.z, z / norm, 1.e-6f);
    }
    CHECK_NEAR(cube.sample({1.f,.5f,-.5f})[1], 1.f, 1.e-6f);
    CHECK_NEAR(cube.sample({1.f,.5f,-.5f})[2], 0.f, 1.e-6f);
}

TEST(me_sp01_vita_first_submission_waits_once_and_drains_short_replays) {
    for (bool threaded : {false, true}) {
        for (int frames : {1, 3}) {
            std::vector<int> draws;
            SceneFramePipeline pipeline(threaded, true);
            int snapshot = 0;
            for (int i = 1; i <= frames; ++i) {
                pipeline.wait();
                snapshot = i;
                pipeline.submit([&] { draws.push_back(snapshot); });
                if (i == 1) CHECK(draws.empty());
                if (!threaded && i > 1) CHECK_EQ(draws.size(), size_t(i));
            }
            pipeline.wait();
            pipeline.wait();
            CHECK_EQ(draws.size(), size_t(frames));
            for (size_t i = 0; i < draws.size(); ++i) CHECK_EQ(draws[i], int(i + 1));
        }
    }
    SceneFramePipeline direct(false, false);
    bool drawn = false;
    direct.submit([&] { drawn = true; });
    CHECK(drawn);
}

TEST(me_sp01_vita_snapshot_lane_failure_and_recovery) {
    const auto game = std::this_thread::get_id();
    for (bool serial : {false, true}) {
        SceneFramePipeline pipeline(true, false, serial);
        auto& lane = pipeline.snapshot_lane();
        std::thread::id worker, draw;
        bool caught = false;
        try {
            lane.submit([&] {
                worker = std::this_thread::get_id();
                throw std::runtime_error("snapshot failed");
            });
            pipeline.wait();
        } catch (const std::runtime_error& error) {
            caught = std::string(error.what()) == "snapshot failed";
        }
        CHECK(caught);
        CHECK((worker == game) == serial);
        CHECK(lane.call([] { return 42; }) == 42);
        pipeline.submit([&] { draw = std::this_thread::get_id(); });
        pipeline.wait();
        CHECK(draw != game);
        if (!serial) CHECK(draw == worker);
    }
}

TEST(me_sp01_vita_live_flag_is_opt_in) {
    amrtest::TempDir root("me-sp01-flag-XXXXXX");
    CHECK(!sp01_live_flag_present(root.path));
    std::filesystem::create_directories(root.path + "/sp01_z0");
    CHECK(!sp01_live_flag_present(root.path));
    std::ofstream(root.path + "/sp01_z0/live.flag") << "live\n";
    CHECK(sp01_live_flag_present(root.path));
}

TEST(me_sp01_vita_chapter_paths) {
    amrtest::TempDir root("me-flight-path-XXXXXX");
    const auto stage = root.path + "/sp01b";
    const auto scene = stage + "/E0/scene";
    std::filesystem::create_directories(scene);
    CHECK(!chapter_live_flag_present(root.path, "SP01b"));
    std::ofstream(stage + "/live.flag") << "1";
    CHECK(chapter_live_flag_present(root.path, "SP01b"));
    CHECK(!sp01_live_flag_present(root.path));
    CHECK(!chapter_live_flag_present(root.path, "../sp01b"));
    Sp01VitaOptions opt;
    opt.root = root.path;
    opt.chapter = "SP01b";
    Sp01VitaSession session;
    std::string why;
    CHECK(!session.boot(opt, why)); // no zone manifest
    // Include backward publication independently of the core's ability
    // to detach packages containing script fields during a live restore.
    const auto& flight = *campaign::chapter_for_id("SP01b");
    auto committed = [&](size_t zone) {
        StreamingState state;
        for (const auto& level : flight.zones[zone])
            if (level != flight.persistent) state.add_level(level, level, true);
        return state;
    };
    CHECK_EQ(committed_render_zone(flight, committed(0), 2), 0);
    CHECK_EQ(committed_render_zone(flight, committed(4), 2), 4);
    auto office = committed(2);
    office.add_level("Escape_Intro-Off_Aud", "", true);
    CHECK_EQ(committed_render_zone(flight, office, 0), 2);
    office.add_level("Escape_Intro", "", true);
    CHECK_EQ(committed_render_zone(flight, office, 0), 2);
    for (const auto& level : flight.zones[0])
        if (level != flight.persistent && !office.is_loaded(level)) office.add_level(level, level, true);
    CHECK_EQ(committed_render_zone(flight, office, 0), 0);  // all of the first zone is still there

    // The story loads the music of the avenue on the last roof and keeps it in the plaza. A player who
    // does not touch trigger 2284 also takes a level of the first roof along.
    for (const auto& [zone, extra] : {std::pair<int, const char*>{6, "Edge_SL01_Mus"}, {8, "Edge_SL01_Mus"},
                                      {7, "Escape_Off-R1_Spt"}, {8, "Escape_Off-R1_Spt"}}) {
        auto late = committed(zone);
        late.add_level(extra, "", true);
        CHECK_EQ(committed_render_zone(flight, late, zone - 1), zone);
        CHECK_EQ(committed_render_zone(flight, late, 4), zone);
    }

    // Any other chapter: every zone is found from every other one, also when a level stays behind.
    const auto& storm = *campaign::chapter_for_id("SP02");
    for (size_t zone = 0; zone < storm.zones.size(); ++zone) {
        for (int current = 0; current < int(storm.zones.size()); ++current) {
            StreamingState state;
            for (const auto& level : storm.zones[zone])
                if (level != storm.persistent) state.add_level(level, level, true);
            CHECK_EQ(committed_render_zone(storm, state, current), int(zone));
            state.add_level("Stormdrain_SL01_Mus", "", true);
            CHECK_EQ(committed_render_zone(storm, state, current), int(zone));
        }
    }
    // The next zone loads while the last one is still there: wait for the first unload or the checkpoint.
    StreamingState change;
    for (const size_t zone : {3u, 5u})
        for (const auto& level : storm.zones[zone])
            if (level != storm.persistent && !change.is_loaded(level)) change.add_level(level, level, true);
    CHECK_EQ(committed_render_zone(storm, change, 3), 3);
    CHECK_EQ(committed_render_zone(storm, change, 3, storm.checkpoint("Gate1")), 3);
    CHECK_EQ(committed_render_zone(storm, change, 3, storm.checkpoint("Waterfall")), 5);
    CHECK_EQ(committed_render_zone(storm, change, 5, storm.checkpoint("Gate1")), 5);
    StreamingState partial;
    partial.add_level("Stormdrain_Std", "", true);
    CHECK_EQ(committed_render_zone(storm, partial, 4), 4);
    CHECK(session.zone_scene_path(2) == stage + "/E2/scene/Escape_p.vsc");
    CHECK(session.zone_scene_path(-1).empty() && session.zone_scene_path(9).empty());
    CHECK(session.zone_audio_dir(0) == stage + "/audio/FRA");
    CHECK(session.zone_audio_dir(0) == session.zone_audio_dir(2));
    CHECK(session.zone_texture_dir(0) == scene);
    for (const char* path : {"../../../escape", "/textures", "ux0:data", "..\\..\\outside"}) {
        std::ofstream(scene + "/scene.meta") << "texture_dir=" << path << "\n";
        CHECK(session.zone_texture_dir(0).empty());
    }
    std::ofstream(scene + "/scene.meta") << "texture_dir=./../../textures\r\n";
    CHECK(session.zone_texture_dir(0) == stage + "/textures");
    opt.chapter = "SP02";
    Sp01VitaSession jack;
    CHECK(!jack.boot(opt, why));
    CHECK(jack.zone_scene_path(0) == root.path + "/sp02/E0/scene/Stormdrain_p.vsc");
}

TEST(me_sp01_vita_collision_zone_sources_fail_closed) {
    namespace fs = std::filesystem;
    amrtest::TempDir root("me-flight-sources-XXXXXX");
    const auto a = root.path + "/E0", b = root.path + "/E2";
    fs::create_directory(a);
    fs::create_directories(b + "/plain");
    const std::string source = a + "/input", pack(64, 'a'), other(64, 'b');
    std::ofstream(source) << "sample";
    std::ofstream(b + "/plain/me-boot.id") << other << "\n";
    std::ofstream(b + "/alc3.receipt") << "AMR-ALC-SOURCE-SEED-1\n";
    uint64_t size;
    Sha256Digest full;
    CHECK(sha256_file(source, &size, &full));
    auto hash = [&] {
        LevelCollisionSourceHashes hashes;
        hashes.open_me_zones({a, b}, pack);
        LevelCollisionIdentity::Cost cost;
        Sha256Digest actual;
        CHECK(hashes.hash(source, &size, &actual, cost, false));
        CHECK(actual == full);
        hashes.save_receipt();
        return cost;
    };
    CHECK_EQ(hash().package_bytes, 6u);
    CHECK_EQ(hash().receipt_hits, 1u);
    CHECK(LevelCollisionSourceHashes::append_sample(a + "/alc3.sources", source, full));
    CHECK(LevelCollisionSourceHashes::append_sample(b + "/alc3.sources", source, full));
    CHECK_EQ(hash().sample_hits, 1u);
    std::ofstream(b + "/alc3.strict").close();
    CHECK_EQ(hash().package_bytes, 6u);
    fs::remove(b + "/alc3.strict");
    fs::remove(b + "/alc3.sources");
    auto conflict = full;
    conflict[0] ^= 1;
    CHECK(LevelCollisionSourceHashes::append_sample(b + "/alc3.sources", source, conflict));
    CHECK_EQ(hash().package_bytes, 6u);
    std::ofstream(b + "/alc3.sources") << "truncated";
    CHECK_EQ(hash().package_bytes, 6u);
}

TEST(me_sp01_vita_collision_variant_key) {
    amrtest::TempDir root("me-flight-variants-XXXXXX");
    const std::string a = root.path + "/E2.alc", b = root.path + "/E3.alc";
    std::vector<uint8_t> key(4104, 17);
    auto write = [&](const std::string& path) {
        uint8_t header[160] = {'A', 'L', 'C', '3', 3};
        const auto n = uint32_t(key.size());
        std::memcpy(header + 12, &n, sizeof n);
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(header), sizeof header);
        out.write(reinterpret_cast<const char*>(key.data()), key.size());
    };
    write(a);
    ++key.back(); // same length, differing beyond the first read
    write(b);
    CHECK(!alc3_matches_key(a, key));
    CHECK(alc3_matches_key(b, key));
    key.resize(key.size() + 64);
    CHECK(!alc3_matches_key(b, key));
    write(b);
    CHECK(alc3_matches_key(b, key));
    std::filesystem::resize_file(b, 160 + key.size() - 1);
    CHECK(!alc3_matches_key(b, key));
}

TEST(me_sp01_vita_flight_office) {
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    const char* data = std::getenv("ME_SP01_DATA");
    const char* audio = std::getenv("ME_FLIGHT_AUDIO_BANKS");
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    namespace fs = std::filesystem;
    amrtest::TempDir root("me-flight-adapter-XXXXXX");
    const auto dir = root.path + "/sp01b";
    fs::create_directory(dir);
    fs::create_directory_symlink(fs::absolute(stage) / "textures", dir + "/textures");
    for (const auto* leaf : {"E0", "E2"}) {
        const auto cook = fs::absolute(stage) / leaf;
        const auto zone = fs::path(dir) / leaf;
        fs::create_directory(zone);
        for (const auto* folder : {"plain", "collision", "scene"})
            fs::create_directory_symlink(cook / folder, zone / folder);
        fs::copy_file(cook / "zone.levels", zone / "zone.levels");
        const auto index = zone / "alc3.sources";
        LevelCollisionSourceHashes samples;
        if (samples.open_samples((cook / "alc3.sources").string())) {
            fs::copy_file(cook / "alc3.sources", index);
        } else {
            // W3 indices predate this core revision. Re-cook only the
            // listed sources, checking the original full digests first.
            std::ifstream original(cook / "alc3.sources");
            std::unordered_set<std::string> expected;
            for (std::string row; std::getline(original, row); ) {
                if (row.size() != 192) throw std::runtime_error("Malformed Flight source record");
                expected.insert(row.substr(64, 64));
            }
            if (expected.empty()) throw std::runtime_error("Missing Flight source index");
            for (const auto& file : fs::directory_iterator(zone / "plain")) {
                if (file.path().extension() != ".upk") continue;
                Sha256Digest digest;
                uint64_t size;
                if (!sha256_file(file.path().string(), &size, &digest))
                    throw std::runtime_error("Flight fixture source: " + file.path().string());
                if (expected.erase(sha256_hex(digest)) &&
                    !LevelCollisionSourceHashes::append_sample(index.string(), file.path().string(), digest))
                    throw std::runtime_error("Cannot index " + file.path().string());
            }
            if (!expected.empty()) throw std::runtime_error("Flight source digest mismatch");
        }
    }
    std::ofstream(dir + "/E2/alc3.receipt") << "AMR-ALC-SOURCE-SEED-1\n";
    fs::create_directory_symlink(audio ? fs::absolute(audio) : fs::absolute(stage) / "audio", dir + "/audio");
    const char* edge = std::getenv("ME_SP01_STAGE");
    if (edge) {
        fs::create_directory(dir + "/characters");
        for (const auto* mesh : {"faith-upper.vsk", "faith-lower.vsk"})
            fs::copy_file(fs::path(edge) / "scene/characters" / mesh, fs::path(dir) / "characters" / mesh);
    }
    for (const char* lang : {"INT", "FRA"}) {
        Sp01VitaOptions opt;
        opt.chapter = "SP01b";
        opt.language = lang;
        opt.root = data;
        opt.stage = dir;
        AudioRing<kAudioOutputRingFrames> ring;
        Sp01VitaSession session;
        std::string why;
        if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why))
            throw std::runtime_error("Flight boot: " + why);
        CHECK(session.story().active_checkpoint() == "Start");
        PlayerCameraPOV view;
        if (!session.player_view(view, why)) throw std::runtime_error("Flight first view: " + why);
        CHECK_EQ(session.story().scene.world.frame(), 0u);
        CHECK_EQ(session.audio().stats().output.frames_submitted, 0u);

        CHECK(!fs::exists(dir + "/.runtime"));
        CHECK(session.character_directory() == dir + "/characters");
        // Audit E0 and an E2-only input against the same in-memory union.
        std::string pack;
        std::ifstream(dir + "/E0/plain/me-boot.id") >> pack;
        LevelCollisionSourceHashes hashes;
        hashes.open_me_zones({dir + "/E0", dir + "/E2"}, pack);
        uint64_t sample_hits = 0, full_bytes_hashed = 0;
        for (const auto& level : campaign::chapter_for_id("SP01b")->zones.front()) {
            LevelCollisionIdentity id;
            if (!level_collision_identity(session.runtime().linker, level, "", &id, &why, &hashes, 3))
                throw std::runtime_error(why);
            sample_hits += id.cost.sample_hits;
            full_bytes_hashed += id.cost.package_bytes;
        }
        CHECK(sample_hits > 0);
        CHECK_EQ(full_bytes_hashed, 0u);
        LevelCollisionIdentity::Cost office;
        Sha256Digest digest;
        uint64_t size;
        CHECK(hashes.hash(dir + "/E2/plain/Escape_Off.upk", &size, &digest, office, false));
        CHECK_EQ(office.sample_hits, 1u);
        CHECK_EQ(office.package_bytes, 0u);
        if (edge) {
            if (!session.load_characters(why)) throw std::runtime_error(why);
            CHECK(!session.characters().npc_available());
        }
        CHECK(session.active_zone_index() == 0 && !session.pending_zone_swap());
        auto read_plan = [&](int zone) {
            CHECK(session.zone_texture_dir(zone) == dir + "/textures");
            std::vector<SceneBinding> bindings;
            if (!load_scene_bindings(session.zone_scene_path(zone), &bindings, &why)) throw std::runtime_error(why);
            return SceneBindingPlan(bindings);
        };
        auto e0 = read_plan(0);
        CHECK_EQ(session.sync_bindings(e0).size(), 70u);
        CHECK(session.bindings_complete());
        auto* mix = audio_instance(*session.runtime().vm);
        if (!mix || !mix->ready()) throw std::runtime_error("Flight mixer");
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (!mix->mixer().prefetch_finished() && std::chrono::steady_clock::now() < limit)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CHECK(mix->mixer().prefetch_finished());
        const auto warm = mix->mixer().encoded_bytes();
        CHECK(warm > 10 * 1024 * 1024 && warm <= AudioPrefetch::kMaxBankWarm);
        mix->flush_output();
        CHECK_EQ(session.audio().stats().output.frames_submitted, 0u);
        PadSample idle{};
        idle.dt = 1.f / 60;
        CHECK(session.tick_pad(idle));
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        mix->flush_output();
        CHECK_EQ(session.story().scene.world.frame(), 1u);
        CHECK_EQ(session.audio().stats().output.frames_submitted, 800u);
        // The ambience of the first frame draws its waves at random. The
        // warm set is full before the pigeons: one of them may be read late,
        // in this frame. Nothing else may, and nothing may after it.
        const auto late = mix->cold_waves();
        CHECK(late.size() <= 1);
        for (const auto& key : late) {
            if (key.rfind("Escape_Intro_Spt|A_Ambience_Animals.Pigeons_RAW.", 0) != 0)
                throw std::runtime_error("read late: " + key);
        }
        CHECK_EQ(mix->stats().bank_fallback_reads, int(late.size()));
        mix->set_output_sink([&](const int16_t* pcm, size_t frames) { ring.push(pcm, frames); });
        auto play = [&](const char* label) {
            auto* cue = mix->find_cue(label);
            if (!cue) throw std::runtime_error(std::string("missing cue ") + label);
            const auto id = mix->play_director_cue(cue, 1.f, 1.f);
            CHECK(id != 0);
            return id;
        };
        auto listen = [&] {
            size_t audible = 0;
            for (int i = 0; i < 60; ++i) {
                mix->tick(1.f / 60);
                mix->flush_output();
                int16_t pcm[1600]{};
                CHECK_EQ(ring.pop(pcm, 800), 800u);
                for (auto sample : pcm) audible += sample != 0;
            }
            CHECK(audible > 0);
        };
        const auto bed = play("Edge_SB01_Mus.A_M_SP01B.Music.ambience_01");
        listen();
        if (!session.resume_checkpoint("Office", why)) throw std::runtime_error("Office: " + why);
        CHECK(session.pending_zone_swap() && session.target_zone_index() == 2);
        CHECK(!session.commit_zone_swap(2, e0, why));
        CHECK(session.active_zone_index() == 0);
        why.clear();
        auto e2 = read_plan(2);
        if (!session.commit_zone_swap(2, e2, why)) throw std::runtime_error(why);
        CHECK_EQ(session.sync_bindings(e2).size(), 221u);
        CHECK(session.bindings_complete() && session.active_zone_index() == 2 && !session.pending_zone_swap());
        CHECK(session.swap_timing().shutdown_ms == 0 && session.swap_timing().init_ms == 0);
        if (mix != audio_instance(*session.runtime().vm)) throw std::runtime_error("Flight mixer replaced");
        mix->stop_director_cue(bed);
        play("Escape_Off_Spt.A_SP01B.Arriving_Elevators.Ding");
        play("Edge_SB01_Mus.A_M_SP01B.Music.CS03");
        listen();
        CHECK(session.tick_pad(idle));
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        mix->flush_output();
        CHECK_EQ(mix->stats().bank_opens, 1);
        CHECK(mix->cold_waves() == late);
        CHECK_EQ(mix->mixer().stats().voice_steals, 0);
        CHECK_EQ(mix->stats().errors, 0);
        CHECK_EQ(ring.stats().underrun_grains, 0u);
        CHECK_EQ(session.audio().stats().output.underruns, 0u);
        CHECK_EQ(ring.stats().dropped_frames, 0u);
        if (edge && !session.capture_characters(why)) throw std::runtime_error(why);
        std::printf("    Flight %s E0 70 -> Office %zu warm=%zu opens=%d fallback=%d steals=%d underruns=%llu\n",
                    lang, session.telemetry().resolved_movers, warm, int(mix->stats().bank_opens),
                    int(mix->stats().bank_fallback_reads), int(mix->mixer().stats().voice_steals),
                    (unsigned long long)ring.stats().underrun_grains);

        CHECK(!fs::exists(dir + "/.runtime"));
        CHECK(!fs::exists(dir + "/scene/characters"));
        // Integration probe for cores with field-bearing sublevel detach.
        // On the original core Escape_Off_Spt is permanently pinned.
        if (std::getenv("ME_FLIGHT_REVERSE")) {
            if (!session.resume_checkpoint("Start", why)) throw std::runtime_error("Return to E0: " + why);
            CHECK(session.pending_zone_swap() && session.target_zone_index() == 0);
            if (!session.commit_zone_swap(0, e0, why)) throw std::runtime_error(why);
            CHECK(session.active_zone_index() == 0 && session.bindings_complete());
            CHECK(audio_instance(*session.runtime().vm) == mix);
        }
    }
}

static void press_intro_lift_button(Sp01VitaSession& session) {
    auto& w = session.story().scene.world;
    PadSample pad{};
    pad.dt = 1.f / 30;
    auto bridge = [&](int id) {
        for (const auto& pkg : w.linker().packages())
            if (pkg->name() == "Escape_Intro-Off_Spt") return w.linker().resolve(pkg.get(), id);
        throw std::runtime_error("missing lift package");
    };
    auto* pc = w.local_player()->controller();
    auto* pawn = w.get_object(pc, "Pawn");
    auto loc = w.get_vec(bridge(2922), "Location");
    loc.y += 50;
    loc.z = w.get_vec(bridge(1094), "Location").z + 93.2f;
    w.set_vec(pawn, "Location", loc);
    w.set_rot(pawn, "Rotation", {0, -16384, 0});
    w.set_rot(pc, "Rotation", w.get_rot(pawn, "Rotation"));
    if (std::getenv("AMR_TRACE_ARRIVALS")) std::printf("button f%d\n", w.frame());
    pad.buttons = MeCross;
    CHECK(session.tick_pad(pad));
}

// Replay the same interior button as me_campaign_traverse_30 on the staged
// adapter so the body blobs and source receipts match the other arrivals.
TEST(me_flight_lift_arrival_accounting) {
    const auto* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) {
        amrtest::skip("requires the Flight stage");
        return;
    }
    const auto* data = std::getenv("ME_SP01_DATA");
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.language = "FRA";
    opt.root = data;
    opt.stage = stage;
    Sp01VitaSession session;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why))
        throw std::runtime_error(why);
    auto& story = session.story();
    auto& w = story.scene.world;
    if (std::getenv("AMR_TRACE_ARRIVALS"))
        story.set_action_observer([&](Object* node, int pin) { amrtest::trace_action(w, node, pin); });
    PadSample pad{};
    pad.dt = 1.f / 30;
    for (int i = 0; i < 1200 && story.active_checkpoint() == "Start"; ++i) CHECK(session.tick_pad(pad));
    CHECK(story.active_checkpoint() == "after_intro_flight");
    press_intro_lift_button(session);
    pad.buttons = 0;
    for (int i = 0; i < 360 && !session.pending_zone_swap(); ++i) CHECK(session.tick_pad(pad));
    CHECK_EQ(session.target_zone_index(), 2);
    amrtest::trace_arrivals(story);

    // One departure followed by one arrival, with no phase counted twice.
    std::vector<std::string> frames;
    for (const auto& line : story.streaming->activation_report()) {
        if (line.compare(0, 14, "arrival owner ")) continue;
        std::istringstream row(line.substr(14));
        std::string frame, field;
        row >> frame;
        frames.push_back(frame);
        uint64_t sum = 0;
        for (const auto* key : {"read", "decompress", "link", "instantiate", "collision",
                                "beginplay", "kismet", "unload", "detach", "gc", "other", "total"}) {
            const auto prefix = std::string(key) + "_us=";
            if (!(row >> field) || field.compare(0, prefix.size(), prefix))
                throw std::runtime_error("bad arrival field: " + line);
            const auto value = std::stoull(field.substr(prefix.size()));
            if (prefix == "total_us=") CHECK_EQ(value, sum);
            else sum += value;
        }
    }
    CHECK_EQ(frames.size(), 2u);
    if (frames.size() == 2) {
        CHECK(frames.front() != frames.back());
        CHECK(frames.back() == "f" + std::to_string(w.frame()));
    }
}

TEST(me_sp01_vita_flight_pope_exit_and_direct_restore) {
    const auto* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage || !std::filesystem::exists(std::string(stage) + "/E3/zone.levels")) return;
    const auto* data = std::getenv("ME_SP01_DATA");
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    for (bool direct : {true, false}) {
        Sp01VitaOptions opt;
        opt.chapter = "SP01b";
        opt.language = "FRA";
        opt.root = data;
        opt.stage = stage;
        if (direct) opt.audio_checkpoint = "Office_AfterCS";
        Sp01VitaSession session;
        std::string why;
        const auto boot_before = body_blob_counters();
        if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why))
            throw std::runtime_error("Flight boot: " + why);
        const auto boot_blobs = body_blob_delta(boot_before);
        auto& story = session.story();
        auto& w = story.scene.world;
        auto& lk = w.linker();
        auto swap = [&](int zone, size_t count) {
            CHECK(session.pending_zone_swap() && session.target_zone_index() == zone);
            std::vector<SceneBinding> rows;
            if (!load_scene_bindings(session.zone_scene_path(zone), &rows, &why))
                throw std::runtime_error(why);
            SceneBindingPlan plan(rows);
            if (!session.commit_zone_swap(zone, plan, why)) throw std::runtime_error(why);
            CHECK_EQ(session.sync_bindings(plan).size(), count);
            CHECK(session.bindings_complete() && session.active_zone_index() == zone);
        };
        auto* pc = w.local_player()->controller();
        auto pawn = [&] { return w.get_object(pc, "Pawn"); };
        PadSample idle;
        idle.dt = 1.f / 30;
        auto tick = [&] {
            PlayerCameraPOV view;
            if (!session.tick_pad(idle) || !session.player_view(view, why))
                throw std::runtime_error(story.active_checkpoint() + ": " + why);
        };
        const auto before = body_blob_counters();
        if (!session.resume_checkpoint(direct ? "Office_AfterCS" : "Office", why))
            throw std::runtime_error(why);
        const auto blobs = body_blob_delta(before);
        CHECK(!std::filesystem::exists(opt.stage + "/.runtime"));
        if (boot_blobs.used > 0 &&
            std::filesystem::exists(opt.stage + (direct ? "/E3/plain/me-boot.id" : "/E2/plain/me-boot.id"))) {
            bool has_amb = false;
            for (const auto& entry : std::filesystem::directory_iterator(
                     opt.stage + (direct ? "/E3/plain" : "/E2/plain"))) {
                if (entry.path().extension() == ".amb") { has_amb = true; break; }
            }
            if (has_amb) CHECK(blobs.used > 0);
        }
        swap(direct ? 3 : 2, 221);
        if (direct) {
            auto* mix = audio_instance(*session.runtime().vm);
            CHECK(mix && mix->mixer().bank());
            std::vector<std::string> keys;
            const bool cooked = mix->mixer().bank()->cue("@warm.3", keys);
            if (std::getenv("ME_CHECK_ZONE_AUDIO")) CHECK(cooked);
            if (cooked) {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                while (!mix->mixer().prefetch_finished() && std::chrono::steady_clock::now() < deadline)
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                CHECK(mix->mixer().prefetch_finished());
                CHECK(mix->mixer().encoded_bytes() <= AudioPrefetch::kMaxBankWarm);
                const auto reads = mix->stats().bank_fallback_reads;
                // Exercise every variant without waiting for a random idle impact.
                for (auto* cue : {
                         "Escape_Off_Spt.A_Effects_Bullet_Impacts.Glass_Window.9mm_Glass_Window_Shatter_NoDebris",
                         "Escape_Off_Spt.A_Props_Interactive.Doors.Door_Barge",
                         "Escape_Off-R1_Slc.A_Props_Interactive.Doors.Door_Hit",
                         "TdGame.A_Material_Footstep.Concrete._08_Female_FootStepLandSoft",
                         "Edge_SB01_Mus.A_M_SP01B.Music.chase_01",
                         "Edge_SB01_Mus.A_M_SP01B.Music.ambience_01"}) {
                    CHECK(mix->preload_cue(mix->find_cue(cue)));
                    CHECK_EQ(mix->stats().bank_fallback_reads, reads);
                }
            }
        }
        CHECK(story.scene.collision.level("Escape_Off"));
        LevelCollisionProviders providers;
        for (size_t i = 0; i < lk.packages().size(); ++i)
            if (lk.package_has_fields(i) && !lk.package_detached(lk.packages()[i]->name()))
                providers.push_back(lk.packages()[i]->name());
        LevelCollisionIdentity id;
        if (!level_collision_identity(lk, "Escape_Off", "", &id, &why, nullptr, 3, false, &providers))
            throw std::runtime_error(why);
        // The other levels around do not matter: either zone's file will do.
        CHECK(alc3_matches_key(opt.stage + "/E2/collision/Escape_Off.alc", id.key));
        CHECK(alc3_matches_key(opt.stage + "/E3/collision/Escape_Off.alc", id.key));
        auto clip = [&](int id) -> Object* {
            for (const auto& pkg : lk.packages())
                if (pkg->name() == "Escape_Off_Spt") return lk.resolve(pkg.get(), id);
            throw std::runtime_error("missing SWAT package");
        };
        for (int id : {208, 209, 210}) {
            auto* o = clip(id);
            CHECK(o && o->package->released() && o->package->retained_native_export_bytes(id - 1));
        }
        if (direct) {
            CHECK(story.active_checkpoint() == "Office_AfterCS");
            CHECK(story.streaming->level_visible("Escape_Off-R1_Spt"));
            for (int i = 0; i < 60; ++i) tick();
            std::printf("    Direct E3 221 bindings, arrival AMB1=%llu\n", (unsigned long long)blobs.used);
            continue;
        }
        if (std::getenv("AMR_TRACE_ARRIVALS")) {
            std::printf("office f%d\n", w.frame());
            story.set_action_observer([&](Object* node, int pin) { amrtest::trace_action(w, node, pin); });
        }
        // Enter the authored trigger, then let the film and its completion
        // graph run. No synthetic remote event or manual spawn.
        for (int i = 0; i < 255; ++i) tick();
        w.set_vec(pawn(), "Location", {5888, 5696, 12416});
        for (int i = 0; i < 4500 && !session.pending_zone_swap(); ++i) tick();
        swap(3, 221);
        CHECK(story.active_checkpoint() == "Office_AfterCS");
        for (int i = 0; i < 60; ++i) tick();
        const auto* assault = lk.find_class("TdSpContent.TdBotPawn_Assault");
        CHECK(std::count_if(w.actors().begin(), w.actors().end(), [&](auto* a) {
            return a && a->is_a(assault) && w.is_live(a);
        }) >= 3);
        auto check_clips = [&] {
            for (int id : {208, 209, 210}) {
                auto* o = clip(id);
                CHECK_EQ(o->package->retained_native_export_bytes(id - 1), 0u);
                if (!animtree_cached_sequence(lk, o, why)) throw std::runtime_error(why);
            }
            CHECK(take_native_export_errors().empty());
        };
        check_clips();
        auto* victim = pawn();
        lethal_damage(w, victim);
        for (int i = 0; i < 450 && (!pawn() || pawn() == victim); ++i) tick();
        CHECK(pawn() && pawn() != victim && w.is_live(pawn()));
        CHECK(story.active_checkpoint() == "Office_AfterCS");
        for (int i = 0; i < 60; ++i) tick();
        check_clips();
        if (std::getenv("AMR_TRACE_ARRIVALS")) std::printf("office exit f%d\n", w.frame());
        w.set_vec(pawn(), "Location", {3488, 896, 13120});
        for (int i = 0; i < 120 && !session.pending_zone_swap(); ++i) tick();
        swap(4, 95);
        amrtest::trace_arrivals(story);
        CHECK(story.active_checkpoint() == "After_Office");
        CHECK(lk.package_detached("Escape_Off_Spt"));
        // E4 spawns AITemplate_Gunner whose SK_TKY_Cop_Support_LowPoly lives as
        // a forced export in Escape_R1_Spt (11492); verify it survived release.
        {
            Object* gunner_mesh = nullptr;
            for (const auto& pkg : lk.packages()) {
                if (pkg->name() == "Escape_R1_Spt") {
                    gunner_mesh = lk.resolve(pkg.get(), 11492);
                    break;
                }
            }
            CHECK(gunner_mesh && gunner_mesh->package->released());
            CHECK(gunner_mesh->package->retained_native_export_bytes(11492 - 1) > 0);
        }
        for (int i = 0; i < 30; ++i) tick();
        if (!session.resume_checkpoint("Office", why)) throw std::runtime_error(why);
        swap(2, 221);
        CHECK(!lk.package_detached("Escape_Off_Spt"));
        for (int id : {208, 209, 210})
            if (!animtree_cached_sequence(lk, clip(id), why)) throw std::runtime_error(why);
        CHECK(take_native_export_errors().empty());
        CHECK(!story.streaming->stats().failed && !story.streaming->stats().tags_failed);
        std::printf("    Office AMB1=%llu -> E3 clips 208-210, death/retry -> E4 95 -> Office reload\n",
                    (unsigned long long)blobs.used);
    }
}

TEST(me_sp01_vita_weapon_meshes_decode_lod0) {
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!stage) return;
    std::string why;
    auto pkg = Package::load_file(std::string(stage) + "/plain/TdGame.upk", Package::Mode::kStream, &why);
    CHECK(pkg);
    if (!pkg) return;
    for (const char* weapon : {"SK_FNSCARL", "SK_Glock18", "SK_Colt1911", "SK_FNMinimi", "SK_Neostead"}) {
        const auto name = names().make(weapon);
        const auto& exports = pkg->exports();
        const auto it = std::find_if(exports.begin(), exports.end(), [&](const ExportEntry& e) {
            return e.name == name && pkg->index_name(e.class_index) == names().make("SkeletalMesh");
        });
        CHECK(it != exports.end());
        if (it == exports.end()) continue;
        CookedBody body;
        CHECK(read_cooked_body(*pkg, size_t(it - exports.begin()), &body));
        if (!body.ok) continue;
        SkelMesh mesh;
        CHECK(read_skeletal_mesh(body.data, body.size, body.tail, pkg.get(), nullptr, &mesh, &why));
        std::printf("    %s bones=%zu vertices=%zu indices=%zu %s\n", weapon, mesh.bones.size(),
                    mesh.vertices.size(), mesh.indices.size(), why.c_str());
        CHECK(mesh.ok && !mesh.bones.empty() && !mesh.vertices.empty() && !mesh.indices.empty());
        CHECK_EQ(mesh.num_uv_sets, 3u);
        CHECK_EQ(mesh.indices.size() % 3, 0u);
        for (auto index : mesh.indices) CHECK(index < mesh.vertices.size());
        for (const auto& v : mesh.vertices)
            for (int j = 0; j < 4; ++j)
                if (v.weight[j]) CHECK(v.bone[j] < mesh.bones.size());
        // Reject unknown counts up front and mismatches at the GPU header.
        if (body.size >= body.tail + 4) {
            for (uint8_t channels : {0, 4, 1}) {
                body.owned[body.tail] = channels;
                CHECK(!read_skeletal_mesh(body.data, body.size, body.tail, pkg.get(), nullptr, &mesh, &why));
                CHECK(why.find(channels == 1 ? "bad GPU vertex buffer" : "bad native prefix") != std::string::npos);
            }
        }
    }
}

TEST(me_sp01_vita_rejects_invalid_boot_options_before_loading) {
    Sp01VitaSession session;
    std::string why;
    Sp01VitaOptions options;
    CHECK(!session.boot(options, why) && !why.empty());
    options.root = "unused";
    options.language = "DEU";
    why.clear();
    CHECK(!session.boot(options, why) && !why.empty());
    CHECK(!session.started());
}

TEST(me_sp01_vita_zone_swap_contract_is_closed_without_story) {
    Sp01VitaSession session;
    CHECK(session.active_zone() == Sp01RenderZone::Zone0);
    CHECK(!session.pending_zone_swap());

    Sp01VitaOptions options;
    options.root = "unused";
    options.language = "FRA";
    amrtest::TempDir root("me-sp01-zone-XXXXXX");
    options.stage = root.path + "/sp01_z0";
    std::string why;
    CHECK(!session.boot(options, why));
    CHECK(session.zone_scene_path(Sp01RenderZone::Zone0) == options.stage + "/scene/Edge_p.vsc");
    const size_t slash = options.stage.find_last_of('/');
    const std::string zone2 = options.stage.substr(0, slash + 1) + "sp01_z2";
    CHECK(session.zone_scene_path(Sp01RenderZone::Zone2) == zone2 + "/scene/Edge_Pt2.vsc");
    CHECK(session.zone_audio_dir(Sp01RenderZone::Zone2) == zone2 + "/audio/FRA");

    SceneBindingPlan empty_plan({});
    why.clear();
    CHECK(!session.commit_zone_swap(Sp01RenderZone::Zone2, empty_plan, why));
    CHECK(!why.empty());
    CHECK(session.active_zone() == Sp01RenderZone::Zone0);
    CHECK(!session.telemetry().pending_zone_swap);
}

TEST(me_sp01_vita_warms_factory_meshes) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;

    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint("Rooftop_Action", why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    auto& lk = w.linker();
    const auto slots = lk.objects().size();
    const auto actors = w.actors();
    if (!session.load_characters(why)) throw std::runtime_error(why);
    CHECK_EQ(lk.objects().size(), slots);
    CHECK(w.actors() == actors);
    const auto loaded = animtree_asset_memory(lk).mesh.decoded;
    CHECK(animtree_cached_mesh(lk, lk.find("CH_TKY_Cop_Patrol.SK_TKY_Cop_Patrol")));
    CHECK_EQ(animtree_asset_memory(lk).mesh.decoded, loaded);
}

TEST(me_sp01_vita_adapter_boots_edge_start_on_host) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;

    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    CHECK(session.boot(options, why));
    if (!why.empty()) return;
    CHECK(session.hud() != nullptr);
    CHECK(session.post().high >= session.post().low);

    std::vector<std::string> checkpoints;
    session.set_checkpoint_observer([&](const std::string& name) { checkpoints.push_back(name); });
    CHECK(session.start(why));
    if (!why.empty()) return;
    CHECK(checkpoints == std::vector<std::string>{"Edge_Start"});

    SceneData scene;
    CHECK(load_scene_file(std::string(stage) + "/scene/Edge_p.vsc", &scene, &why));
    SceneBindingPlan plan(scene.bindings);
    const auto& states = session.sync_bindings(plan);
    CHECK_EQ(states.size(), 101u);
    CHECK(session.bindings_complete());
    CHECK_EQ(session.telemetry().resolved_movers, states.size());

    // A runtime name need not exist in the linker's original path index.
    // Both UE encodings must bind and a missing or mis-cased path must not.
    auto& w = session.story().scene.world;
    if (scene.bindings.empty()) return;
    auto* mover = w.linker().find(scene.bindings.front().actor);
    auto* component = w.linker().find(scene.bindings.front().component);
    CHECK(mover && component && component->outer == mover);
    if (!mover || !component || component->outer != mover) return;
    const Name original = mover->name;
    const std::string label = "LiveMoverTest_327";
    for (Name name : {names().make_split(label), names().make(label)}) {
        mover->name = name;
        auto current = scene.bindings.front();
        current.actor = mover->path();
        current.component = component->path();
        auto wrong = current, missing = current;
        wrong.actor[wrong.actor.rfind('.') + 1] = 'l';
        missing.actor += "9";
        const auto count = names().size();
        SceneBindingPlan transient({current, wrong, missing});
        const auto& result = transient.sync(w, nullptr);
        CHECK(result[0].resolved && !result[1].resolved && !result[2].resolved);
        CHECK_EQ(names().size(), count);
        mover->name = original;
        CHECK(!transient.sync(w, nullptr)[0].resolved);
    }
    CHECK(session.sync_bindings(plan)[0].resolved);

    PadSample pad;
    pad.dt = 1.f / 60;
    perf::RootTick phases{};
    {
        perf::RootTickScope scope(&phases);
        CHECK(session.tick_pad(pad));
    }
    CHECK_EQ(phases.calls[perf::RootAudio], 1u);
    // The persistent Edge_p package plus the 18 streamed sublevels are
    // already resident at Edge_Start; one input frame is enough to exercise
    // the live player path before reading telemetry.
    PlayerCameraPOV view;
    CHECK(session.player_view(view, why));
    CHECK(session.near_clip() > 0);
    const auto memory = session.telemetry();
    CHECK_EQ(memory.active_maps.size(), 19u);
    CHECK(memory.visible_maps.size() == 19u);
    CHECK(memory.linker_graph_bytes > 0);
    CHECK(memory.collision_bytes > 0);
    CHECK(memory.checkpoint == "Edge_Start");
    CHECK_EQ(memory.pt1_resident, 9u);
    CHECK_EQ(memory.pt2_arrivals_resident, 0u);
    CHECK(memory.pending_loads.empty());
    CHECK(memory.pending_unloads.empty());

    CHECK(session.load_characters(why));
    if (!why.empty()) return;
    CHECK(session.capture_characters(why));
    if (!why.empty()) return;
    auto& cast = session.characters();
    CHECK_EQ(cast.upper.vertices.size(), 4037u);
    CHECK_EQ(cast.parts.size(), 1u);
    CHECK_EQ(cast.parts[0].vertices.size(), 3120u);
    const std::string chars = std::string(stage) + "/scene/characters/";
    const bool any_npc_cooked = std::filesystem::exists(chars + "celeste.vsk") ||
                                std::filesystem::exists(chars + "cop-patrol.vsk") ||
                                std::filesystem::exists(chars + "helicopter.vsk");
    CHECK(cast.npc_available() == any_npc_cooked);
    std::vector<AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size()), npc;
    if (cast.npc_available() && !cast.npcs.empty()) npc.resize(cast.npcs[0].vertices.size());
    CHECK(cast.skin(arms.data(), legs.data(), npc.empty() ? nullptr : npc.data()));
}

TEST(me_sp00_tutorial_camera_survives_death) {
    const char* data = std::getenv("ME_SIM_PERF_PACK");
    const char* alc = std::getenv("ME_SIM_PERF_ALC");
    if (!data || !alc) return;
    MeRuntime runtime;
    if (!runtime.boot(data, "FRA", [](const std::string&) {}, MeRuntime::Use::PrepareWorld))
        throw std::runtime_error("SP00 boot failed");
    MeWorld session(runtime);
    std::string why;
    if (!session.prepare(alc, why)) throw std::runtime_error(why);
    auto& hud = session.enable_hud(MeHudLanguage::FRA);
    const auto game = session.start();
    CHECK(game.error.empty() && game.pawn);
    PadSample pad;
    pad.dt = 1.f / 60;
    for (int i = 0; i < 720 && hud.state().prompt.empty(); ++i) CHECK(session.tick_pad(pad));
    auto& w = session.world;
    // Exercise the gap explicitly even when the tutorial script resets
    // the challenge in place and retains the original pawn.
    w.set_object(game.player_controller, "Pawn", nullptr);
    PlayerCameraPOV gap;
    CHECK(session.player_view(gap, why));
    w.set_object(game.player_controller, "Pawn", game.pawn);
    lethal_damage(w, game.pawn);
    for (int i = 0; i < 360; ++i) {
        CHECK(session.tick_pad(pad));
        PlayerCameraPOV view;
        if (!session.player_view(view, why)) throw std::runtime_error(why);
    }
    auto* pawn = w.get_object(game.player_controller, "Pawn");
    std::printf("    SP00 pawn=%d new=%d reload=%d\n", pawn != nullptr, pawn != game.pawn,
                w.get_bool(w.world_info(), "bReloadScriptLevels"));
    CHECK(w.is_live(pawn));
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}

TEST(me_sp01_vita_death_and_checkpoint_respawn) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why))
        throw std::runtime_error(why);
    auto* audio = audio_instance(*session.runtime().vm);
    CHECK(audio && audio->ready());
    if (!audio || !audio->ready()) return;
    audio->flush_output();
    CHECK(audio->mixer().stats().frames > 0);
    CHECK_EQ(session.audio().stats().output.frames_submitted, 0u);
    auto& w = session.story().scene.world;
    auto* pc = w.local_player()->controller();
    auto pawn = [&] { return w.get_object(pc, "Pawn"); };
    auto* victim = pawn();
    PadSample pad;
    pad.dt = 1.f / 60;
    for (int i = 0; i < 60; ++i) CHECK(session.tick_pad(pad));
    audio->flush_output();
    CHECK_EQ(session.audio().stats().output.frames_submitted, 48000u);
    CHECK(victim && pawn() == victim);
    if (!session.load_characters(why) || !session.capture_characters(why)) throw std::runtime_error(why);
    auto& cast = session.characters();
    CHECK(cast.first_person_visible());
    std::vector<AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size());
    lethal_damage(w, victim);
    int unpossessed = 0;
    bool dying = false, dead = false;
    for (int frame = 0; frame < 600; ++frame) {
        const auto* sf = w.script_state(pc);
        if (sf && sf->state) {
            dying |= sf->state->name == names().make("PlayerDying");
            dead |= sf->state->name == names().make("Dead");
        }
        CHECK(session.tick_pad(pad));
        PlayerCameraPOV view;
        if (!session.player_view(view, why)) throw std::runtime_error(why);
        if (!session.capture_characters(why)) throw std::runtime_error(why);
        if (!pawn()) {
            ++unpossessed;
            CHECK(!cast.first_person_visible());
            CHECK(cast.skin_multi(arms.data(), legs.data(), nullptr, 0));
        } else if (pawn() != victim && cast.first_person_visible()) break;
    }
    std::printf("    death dying=%d dead=%d hidden=%d new=%d visible=%d\n", dying, dead, unpossessed,
                pawn() && pawn() != victim, cast.first_person_visible());
    CHECK(dying && dead && unpossessed > 0);
    CHECK(pawn() && pawn() != victim && w.is_live(pawn()));
    CHECK(cast.first_person_visible());
    CHECK(!w.get_bool(w.world_info(), "bReloadScriptLevels"));
    CHECK(std::abs(w.get_vec(pawn(), "Location").x - 19309.4f) < 1.f);
    pad.ly = 0;
    for (int i = 0; i < 60; ++i) CHECK(session.tick_pad(pad));
    const auto velocity = w.get_vec(pawn(), "Velocity");
    CHECK(velocity.x * velocity.x + velocity.y * velocity.y > 10000.f);
    pad.buttons = MeL1;
    for (int i = 0; i < 5; ++i) CHECK(session.tick_pad(pad));
    CHECK(w.get_vec(pawn(), "Velocity").z > 0);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}

TEST(me_sp01_vita_prologue_intro_and_skip) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    for (int hz : {30, 60}) {
        const bool skip = hz == 60;
        Sp01VitaSession session;
        Sp01VitaOptions options;
        options.root = data;
        options.stage = stage;
        options.language = "FRA";
        std::string why;
        if (!session.boot(options, why) || !session.start(why)) throw std::runtime_error(why);
        auto& story = session.story();
        auto& w = story.scene.world;
        auto* pc = w.local_player()->controller();
        auto* pawn = w.get_object(pc, "Pawn");
        CHECK(story.active_checkpoint() == "Edge_Start");
        PlayerCameraPOV view;
        CHECK(session.player_view(view, why));
        PadSample idle;
        idle.dt = 1.f / hz;
        int attached = 0, teleported = 0, fallback = 0;
        story.set_action_observer([&](Object* node, int) {
            if (!node || !node->package || node->package->name() != "Edge_Pt1_CS") return;
            switch (node->export_index + 1) {
            case 176: ++attached; break;
            case 186: ++teleported; break;
            case 187: ++fallback; break;
            }
        });
        bool travelled = false, bound = false;
        int frame = 0, control = -1;
        for (; frame < (skip ? 18 : 66) * hz; ++frame) {
            if (skip && frame == 15 * hz) {
                CHECK(w.get_bool(pawn, "bCutsceneIsSkippable"));
                session.press_hud(MeHudKey::Select);
                CHECK(session.hud()->state().menu == MeHudMenu::None);
            }
            if (!session.tick_pad(idle) || !session.player_view(view, why))
                throw std::runtime_error("SP01 intro " + why);
            if (w.get_bool(pc, "bCinematicMode")) {
                auto* base = w.get_object(pawn, "Base");
                if (base && base->export_index + 1 == 205 &&
                    w.get_name(pawn, "BaseBoneName") == names().make("root")) {
                    bound = true;
                    const auto pos = w.get_vec(pawn, "Location");
                    if (view.location.x < 27000 && view.location.z < 13500 &&
                        std::fabs(view.location.x - pos.x) < 100.f) travelled = true;
                }
            } else if (bound && !w.get_byte(pc, "bIgnoreMoveInput")) {
                if (control < 0) control = frame;
                if (story.active_checkpoint() == "After_Intro" && !story.scene.collision.level("Edge_Pt1_CS")) break;
            }
        }
        CHECK(attached == 1 && teleported == 1 && bound);
        CHECK(skip ? fallback == 1 : (fallback == 0 && travelled));
        const auto report = story.streaming->activation_report();
        CHECK(std::count_if(report.begin(), report.end(), [](const auto& line) {
            return line.find("unload GC ") == 0 && line.find(" packages=2 ") != std::string::npos;
        }) == 1);
        CHECK(!story.streaming->level_loaded("Edge_Pt1_CS"));
        CHECK(!story.streaming->level_loaded("Edge_Pt1_Bac3"));
        std::printf("    SP01 intro %d Hz skip=%d control=%d unloaded=%d\n", hz, int(skip), control, frame);
        CHECK(skip ? control > 0 && control < 16 * hz : (control > 62 * hz && control < 65 * hz));
        CHECK(!story.scene.collision.level("Edge_Pt1_CS"));
        CHECK(story.active_checkpoint() == "After_Intro");
        CHECK(w.get_object(pc, "Pawn") == pawn && !w.get_bool(pc, "bCinematicMode"));
        CHECK(!w.get_byte(pc, "bIgnoreMoveInput") && !w.get_object(pawn, "BaseSkelComponent"));
        CHECK(w.get_byte(pawn, "Physics") == 1);
        const auto start = w.get_vec(pawn, "Location");
        CHECK_NEAR(start.x, skip ? 19309.41f : 19387.97f, 3.f);
        CHECK_NEAR(start.y, skip ? -3009.49f : -2891.64f, 3.f);
        CHECK_NEAR(start.z, 8514.f, 8.f);
        idle.ly = 0;
        for (int i = 0; i < hz; ++i) CHECK(session.tick_pad(idle));
        CHECK(w.get_vec(pawn, "Location").x < start.x - 100.f);
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    }
}

TEST(me_sp01_vita_rooftop_zipline) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why))
        throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    PlayerCameraPOV view;
    CHECK(session.player_view(view, why));
    auto* pc = w.local_player()->controller();
    auto* pawn = w.get_object(pc, "Pawn");
    auto* type = w.linker().find_class("TdGame.TdZiplineVolume");
    size_t index = 0;
    auto* zip = type ? w.next_actor_of_class(type, &index) : nullptr;
    CHECK(zip);
    if (!zip) return;
    // At this XY the cable brush spans Z 7814.83 to 8180.18. Neither
    // surface fits in a pair of 180-unit rays from a hand at its centre.
    CHECK(volume_contains_point(w, zip, {11323.031f, -2770.719f, 7970.566f}));
    CHECK(!volume_contains_point(w, zip, {11323.031f, -2770.719f, 7800.f}));
    CHECK(!volume_contains_point(w, zip, {11323.031f, -2770.719f, 8200.f}));
    // The full After_Intro approach. Only the stick and L change. The inputs
    // from the last roof on come two ticks earlier than first recorded: the
    // PC keeps its speed up the two ramps before it (sp00_rest_starts.tape).
    constexpr int start[] = {10, 31, 47, 60, 70, 77};
    constexpr int turn[] = {1, 1, 1, 24, 41, 55, 64, 72, 76, 128, 77, 128, 77};
    constexpr int end[] = {255, 255, 255, 200, 189, 180};
    int grabbed = -1, riding = 0, entered = -1;
    auto* climb = apt::property(pawn, "Moves").element(6).object();
    const float reach = w.get_float(climb, "WallClimbingMaxDistance2D");
    for (int i = 0; i < 1117; ++i) {
        PadSample pad;
        pad.dt = 1.f / 60;
        pad.ly = 0;
        if (i < 6) pad.rx = start[i];
        if (i >= 799 && i < 812) pad.rx = turn[i - 799];
        if (i >= 1041 && i < 1047) pad.rx = end[i - 1041];
        for (int jump : {188, 543, 635, 799, 1023})
            if (i >= jump && i < jump + 18) pad.buttons = MeL1;
        const auto before = w.get_vec(pawn, "Location");
        CHECK(session.tick_pad(pad));
        const int move = w.get_byte(pawn, "MovementState");
        if (i == 551 || i == 635 || i == 803) CHECK_EQ(move, 9);
        if (i == 801 || i == 802) {
            // 012070DC -> 011F5048..6C compares against the pre-step
            // position. The extra three turning samples before wall
            // attachment change the handplant vector used by #14776.
            const auto ledge = w.get_vec(pawn, "MoveLedgeLocation");
            const float dx = before.x - ledge.x, dy = before.y - ledge.y;
            CHECK_EQ(move, i == 801 ? 11 : 6);
            CHECK((dx*dx + dy*dy <= reach*reach) == (i == 802));
        }
        if (i == 803) {
            auto* vault = apt::property(pawn, "Moves").element(9).object();
            const auto dir = w.get_vec(vault, "MoveDirection");
            CHECK_NEAR(dir.x, -.991710f, .0001f);
            CHECK_NEAR(dir.y, .128497f, .0001f);
        }
        if (entered < 0 && volume_contains_point(w, zip, w.get_vec(pawn, "Location"))) {
            entered = i;
            CHECK(w.get_object(pawn, "ActiveMovementVolume") == zip);
        }
        if (move == 27 && grabbed < 0) {
            grabbed = i;
            CHECK(w.get_object(pawn, "PhysicsVolume") == zip);
            CHECK(volume_contains_point(w, zip, w.get_vec(pawn, "Location")));
            CHECK(!w.get_object(pawn, "ActiveMovementVolume"));
        }
        if (move == 28) ++riding;
    }
    // The yaw at wall attachment puts the pawn inside the brush at
    // 1030. TdMovementVolume #5773 arms it, TdPawn.Tick #6241@130
    // invokes #24877 on the next tick, and #13966 permits the jump.
    CHECK_EQ(entered, 1030);
    CHECK_EQ(grabbed, entered + 1);
    CHECK_EQ(riding, 70);  // Move 28 samples through frame 1116, still riding below.
    // PawnUpdate consumes ActiveMovementVolume as soon as the approach
    // starts. Riding continues on the move's cable outside the brush.
    auto* ride = apt::property(pawn, "Moves").element(28).object();
    CHECK(w.get_object(pc, "Pawn") == pawn && !w.get_object(pawn, "ActiveMovementVolume"));
    CHECK(ride && w.get_object(ride, "ZipLine") == zip);
    // The thin visible cable itself has no simple collision. The forward
    // box must reach the post without stopping on the cable's triangles.
    CHECK(w.get_byte(pawn, "MovementState") == 28);
    CHECK(w.get_vec(pawn, "Location").x < 10800.f);
    PadSample forward;
    forward.dt = 1.f / 60;
    forward.ly = 0;
    bool landed = false;
    for (int i = 0; i < 7 * 60 && !landed; ++i) {
        CHECK(session.tick_pad(forward));
        const auto pos = w.get_vec(pawn, "Location");
        landed = w.get_byte(pawn, "MovementState") == 1 && pos.x < 7500.f && pos.z > 5800.f;
    }
    CHECK(landed && w.get_object(pc, "Pawn") == pawn);
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

TEST(me_sp01_vita_continue_story) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    for (const char* name : {"Before_Balance_Walk", "After_Balance_Walk", "News_Chopper", "Cops",
                             "Rooftop_Action", "SWAT_Response", "SWAT_Response2"}) {
        Sp01VitaSession session;
        Sp01VitaOptions options;
        options.root = data;
        options.stage = stage;
        options.language = "FRA";
        std::string why;
        if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why))
            throw std::runtime_error(why);
        auto& story = session.story();
        check_navigation_list(story.scene.world, false);
        CHECK(!session.resume_checkpoint("../invalid", why));
        CHECK(story.active_checkpoint() == "After_Intro");
        amrtest::TempDir save("pt3-story-save-XXXXXX");
        auto profile = default_me_profile();
        profile.current_chapter = MeChapter::SP01;
        profile.last_checkpoint_name = name;
        CHECK(save_me_profile(save.path, profile, why));
        MeProfile loaded;
        CHECK(load_me_profile(save.path, loaded, why));
        if (!session.resume_checkpoint(loaded.last_checkpoint_name, why))
            throw std::runtime_error(std::string(name) + ": " + why);
        CHECK(story.active_checkpoint() == name);
        const bool pt2 = std::string(name).find("Balance") == std::string::npos;
        CHECK(session.pending_zone_swap() == pt2);
        if (pt2) {
            const auto report = story.streaming->activation_report();
            CHECK(std::count_if(report.begin(), report.end(), [](const auto& line) {
                return line.find("unload GC f0 packages=7 ") == 0;
            }) == 1);
            const auto before_swap = story.scene.world.frame();
            SceneData scene;
            if (!load_scene_file(session.zone_scene_path(Sp01RenderZone::Zone2), &scene, &why) ||
                !session.commit_zone_swap(Sp01RenderZone::Zone2, SceneBindingPlan(scene.bindings), why))
                throw std::runtime_error(why);
            CHECK_EQ(story.scene.world.frame(), before_swap);
            CHECK_EQ(session.audio().stats().output.frames_submitted, 0u);
        }
        check_navigation_list(story.scene.world, pt2);
        // Continue may validate the camera before receiving any input.
        // Its first audible tick uses the pad and the restored audio bank.
        PlayerCameraPOV first_view;
        if (!session.player_view(first_view, why)) throw std::runtime_error(why);
        const auto initial_frame = story.scene.world.frame();
        auto* audio = audio_instance(*session.runtime().vm);
        CHECK(audio && audio->ready());
        if (!audio || !audio->ready()) return;
        if (pt2) CHECK_EQ(audio->stats().requests, 0);
        PadSample neutral{};
        neutral.dt = 1.f / 60;
        auto first = neutral;
        if (std::string(name) == "Rooftop_Action") {
            first.ly = 0;
            first.rx = 255;
        }
        CHECK(session.tick_pad(first));
        CHECK_EQ(story.scene.world.frame(), initial_frame + 1);
        if (!session.player_view(first_view, why)) throw std::runtime_error(why);
        audio->flush_output();
        CHECK_EQ(session.audio().stats().output.frames_submitted, 800u);
        CHECK(audio->stats().requests > 0);
        CHECK_EQ(audio->stats().errors, 0);
        const auto resident = audio->mixer().encoded_bytes();
        auto& w = story.scene.world;
        auto* pc = w.local_player()->controller();
        auto pawn = [&] { return w.get_object(pc, "Pawn"); };
        auto location = [&] { return w.get_vec(pawn(), "Location"); };
        if (std::string(name) == "Rooftop_Action")
            CHECK_EQ(int16_t(w.get_rot(pawn(), "Rotation").yaw), -32272);
        // Loading SWAT_Response2 runs Edge_p #1300 followed one second
        // later by #1303. Damage and movement are both gated in between.
        int locked = 0;
        while (locked < 90 && w.get_byte(pc, "bIgnoreMoveInput")) {
            CHECK(session.tick_pad(neutral));
            ++locked;
        }
        if (std::string(name) == "SWAT_Response2") CHECK(locked >= 58 && locked <= 62);
        else CHECK_EQ(locked, 0);
        CHECK(!w.get_byte(pc, "bIgnoreMoveInput") && !w.get_bool(pc, "bCinematicMode"));
        const auto start = location();
        const auto marker = w.get_vec(sp01::checkpoint(w, name), "Location");
        CHECK_NEAR(start.x, marker.x, 100.f);
        CHECK_NEAR(start.y, marker.y, 100.f);
        PadSample pad;
        pad.dt = 1.f / 30;
        for (int i = 0; i < 12; ++i) {
            pad.ly = i < 6 ? 255 : 128;
            pad.lx = i < 6 ? 128 : 0;
            CHECK(session.tick_pad(pad));
        }
        const auto moved = location();
        CHECK(std::hypot(moved.x - start.x, moved.y - start.y) > 1.f);
        CHECK(story.active_checkpoint() == name);
        auto* victim = pawn();
        CHECK(victim);
        if (!victim) return;
        lethal_damage(w, victim);
        pad.lx = 128;
        for (int i = 0; i < 300 && (!pawn() || pawn() == victim); ++i) CHECK(session.tick_pad(pad));
        CHECK(pawn() && pawn() != victim);
        if (!pawn()) return;
        CHECK_NEAR(location().x, start.x, 1.f);
        CHECK_NEAR(location().y, start.y, 1.f);
        CHECK(story.active_checkpoint() == name);
        CHECK(!session.pending_zone_swap());
        CHECK_EQ(audio->mixer().encoded_bytes(), resident);
        CHECK_EQ(audio->stats().errors, 0);
    }
}

// Inspect the actual output of the skin workers. An advancing Matinee
// channel alone does not mean the actor has entered a draw slot, or that
// the component transform was applied exactly once.
static void check_staged_pose(Sp01VitaSession& session, Sp01NpcMeshKind kind) {
    auto& w = session.story().scene.world;
    auto& cast = session.characters();
    std::string why;
    if (!session.capture_characters(why)) throw std::runtime_error(why);
    std::vector<AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size());
    std::vector<std::vector<AliceDrawVertex>> storage(cast.live_npc_count());
    std::vector<AliceDrawVertex*> outputs;
    for (size_t i = 0; i < cast.live_npc_count(); ++i) {
        storage[i].resize(cast.npcs.at(cast.live_npc(i).mesh).vertices.size());
        outputs.push_back(storage[i].data());
    }
    CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size()));
    const auto* bindings = w.vm().me_state->matinee_cast;
    bool found = false;
    for (size_t i = 0; i < cast.live_npc_count(); ++i) {
        const auto& row = cast.live_npc(i);
        if (!row.matinee || row.kind != kind || !row.visible) continue;
        found = true;
        CHECK(row.live_pose && !row.fallback_pose && cast.npc_skin_serial(i) != 0);
        CHECK(!w.get_bool(row.actor, "bHidden") && !w.get_bool(row.component, "HiddenGame"));
        const auto* rig = bindings->find(row.component);
        if (!rig || storage[i].empty()) throw std::runtime_error("missing staged character");
        const auto& vertices = storage[i];
        CHECK(std::all_of(vertices.begin(), vertices.end(), finite_vertex));
        Vec3 centre{};
        for (const auto& v : vertices) {
            centre.x += v.x;
            centre.y += v.y;
            centre.z += v.z;
        }
        centre.x /= vertices.size();
        centre.y /= vertices.size();
        centre.z /= vertices.size();
        if (kind == Sp01NpcMeshKind::Helicopter) {
            const auto& mesh = cast.npcs.at(row.mesh);
            uint32_t surfaces = 0;
            for (const auto& section : mesh.sections) {
                if (section.material < 0) continue;
                const auto flags = mesh.materials.at(section.material).flags;
                surfaces |= flags;
                if (!(flags & kMeAircraftGlass)) continue;
                CHECK(section.index_count > 0);
                for (uint32_t j = 0; j < section.index_count; j += 3) {
                    const auto id = mesh.indices.at(section.first_index + j);
                    const auto p = mat4_point(cast.aircraft().glass_bone, mesh.vertices.at(id).pos);
                    CHECK_NEAR(vertices.at(id).x, p.x, .02f);
                    CHECK_NEAR(vertices.at(id).y, p.y, .02f);
                    CHECK_NEAR(vertices.at(id).z, p.z, .02f);
                }
            }
            // Older VSKs still play, but every new surface needs its companions.
            const uint32_t expected = kMeRotorPan | kMeRotorSpin | kMeAircraftGlass;
            if (surfaces & expected) CHECK_EQ(surfaces & expected, expected);
            auto* base = apt::property(row.actor, "BaseSkelComponent").object();
            const auto* master = bindings->find(base);
            if (!master) throw std::runtime_error("aircraft has no master rig");
            CHECK(base->outer == w.get_object(row.actor, "Base"));
            CHECK(w.get_bool(base->outer, "bHidden") || w.get_bool(base, "HiddenGame"));
            BoneXform a, b;
            CHECK(master->bone_transform(w, names().make("VH_Main"), 0, a));
            CHECK(rig->bone_transform(w, names().make("VH_Main"), 0, b));
            CHECK_NEAR(a.pos.x, b.pos.x, .25f);
            CHECK_NEAR(a.pos.y, b.pos.y, .25f);
            CHECK_NEAR(a.pos.z, b.pos.z, .25f);
            CHECK_NEAR(centre.x, b.pos.x, 700.f);
            CHECK_NEAR(centre.y, b.pos.y, 700.f);
            CHECK_NEAR(centre.z, b.pos.z, 700.f);
        } else if (kind == Sp01NpcMeshKind::Celeste) {
            CHECK(rig->sequence() && rig->sequence()->name == "sp01_baghandoff_celeste");
            const auto& body = cast.npcs.at(row.mesh);
            int shadows = 0, eyes = 0;
            for (const auto& section : body.sections) {
                const auto& mat = body.materials.at(section.material);
                if (mat.name == "CH_Celeste.alphablend") {
                    CHECK_EQ(mat.flags, uint32_t(kAliceTranslucent));
                    CHECK_EQ(section.index_count, 62u * 3);
                    CHECK(!body.textures.at(mat.texture).empty());
                    ++shadows;
                }
                if (mat.name == "CH_Celeste.MI_Celeste_Eyes") {
                    CHECK_EQ(mat.flags, uint32_t(kAliceTwoSided));
                    CHECK_EQ(section.index_count, 544u * 3);
                    CHECK(!body.textures.at(mat.texture).empty());
                    ++eyes;
                }
            }
            CHECK_EQ(shadows, 1);
            CHECK_EQ(eyes, 1);
            CHECK_NEAR(w.get_vec(row.actor, "Location").x, 0.f, .01f);
            CHECK_NEAR(centre.x, -22169.f, 100.f);
            CHECK_NEAR(centre.y, 5325.f, 100.f);
            CHECK_NEAR(centre.z, 8300.f, 150.f);
            CHECK(row.distance_sq < 1250.f * 1250.f);
        } else if (kind == Sp01NpcMeshKind::Bag) {
            CHECK(rig->sequence() && rig->sequence()->name == "sp01_baghandoff_faith");
            CHECK_NEAR(centre.x, -21814.f, 140.f);
            CHECK_NEAR(centre.y, 4566.f, 140.f);
            CHECK_NEAR(centre.z, 7750.f, 140.f);
            CHECK(row.distance_sq < 200.f * 200.f);
            const auto& bag = cast.npcs.at(row.mesh);
            CHECK_EQ(bag.sections.size(), 2u);
            CHECK_EQ(bag.sections.at(1).index_count, 84u);
            CHECK(bag.materials.at(bag.sections[1].material).texture >= 0);
        }
    }
    CHECK(found);
}

TEST(me_sp01_vita_stair_handoff_to_prologue_completion) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    if (!data || !stage) throw std::runtime_error("missing SP01 test data");
    for (const int hz : {30, 40, 60}) {
        // Watch both clips at the target rates. The third run skips both
        // via SELECT to exercise the final Kismet events after a seek.
        const bool skip = hz == 40;
        Sp01VitaSession session;
        Sp01VitaOptions options;
        options.continue_to_next = hz != 30;
        options.root = data;
        options.stage = stage;
        options.language = "FRA";
        std::string why;
        if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
            !session.resume_checkpoint("SWAT_Response2", why)) throw std::runtime_error(why);
        auto& story = session.story();
        auto& w = story.scene.world;
        PadSample idle;
        idle.dt = 1.f / hz;
        for (int i = 0; i < 200 && !session.pending_zone_swap(); ++i) CHECK(session.tick_pad(idle));
        SceneData scene;
        if (!session.pending_zone_swap() ||
            !load_scene_file(session.zone_scene_path(Sp01RenderZone::Zone2), &scene, &why) ||
            !session.commit_zone_swap(Sp01RenderZone::Zone2, SceneBindingPlan(scene.bindings), why))
            throw std::runtime_error("SP01 zone swap failed " + why);
        w.configure_touch_broadphase(TouchBroadphaseMode::On);
        auto* pc = w.local_player()->controller();
        auto* pawn = w.get_object(pc, "Pawn");
        const std::string chars = std::string(stage) + "/scene/characters/";
        const bool drawn = std::filesystem::exists(chars + "celeste.vsk") &&
                           std::filesystem::exists(chars + "helicopter.vsk");
        if (drawn && !session.load_characters(why)) throw std::runtime_error(why);
        int frame = 0, handoff = -1, released = -1, helicopter = -1, complete = 0;
        story.set_action_observer([&](Object* op, int) {
            if (!op || !op->package) return;
            const auto& level = op->package->name();
            const int id = op->export_index + 1;
            if (level == "Edge_p" && id == 1315) ++complete;
            if (level != "Edge_Pt2_Spt") return;
            if (id == 8048) handoff = frame;
            if (id == 8186) released = frame;
            if (id == 8046) helicopter = frame;
        });

        bool bag_pose = false, heli_pose = false, camera_moved = false, grounded = false;
        int phase = 0, held = 0, seeks = 0;
        for (; frame < 70 * hz && session.hud()->state().menu != MeHudMenu::Complete; ++frame) {
            if (w.get_object(pc, "Pawn") != pawn) throw std::runtime_error("unexpected restart");
            PadSample pad = idle;
            if (frame < 2 * hz) pad.ly = 0;
            else if (frame < 2 * hz + int(hz * .28f)) pad.lx = 255;
            else if (released >= 0 && frame > released + 8) {
                // Line up with the first vault using the stick. The
                // adjacent AI brush must not deflect the player into it.
                // Jump the three obstacles, then jump for the helicopter.
                const auto p = w.get_vec(pawn, "Location");
                while ((phase == 0 && p.y <= 4020) || (phase == 1 && p.x <= -23070) ||
                       (phase == 2 && held >= 16) || (phase == 3 && p.x <= -23750) ||
                       (phase == 4 && held >= 20) || (phase == 5 && p.x <= -24300) ||
                       (phase == 6 && held >= 14) || (phase == 7 && p.y <= 3300) ||
                       (phase == 8 && p.x <= -27690) || (phase == 9 && held >= 12)) {
                    ++phase;
                    held = 0;
                }
                const int target = phase == 0 ? 47105 : (phase >= 5 && phase <= 7 ? 36000 : 32768);
                const int turn = ((target - w.get_rot(pc, "Rotation").yaw + 32768) & 65535) - 32768;
                if (std::abs(turn) > 105)
                    pad.rx = 128 + (turn > 0 ? 1 : -1) * std::clamp(int(38 + std::abs(turn)*hz*.00195), 39, 127);
                if (phase == 2 || phase == 4 || phase == 6 || phase == 9) pad.buttons = MeL1;
                pad.ly = 0;
                ++held;
            }
            if (skip && (frame == 6 * hz || (released >= 0 && frame == released + 18 * hz))) {
                CHECK(w.get_bool(pawn, "bCutsceneIsSkippable"));
                CHECK(session.press_hud(MeHudKey::Select) == MeHudAction::None);
                CHECK(session.hud()->state().menu == MeHudMenu::None);
                ++seeks;
            }
            if (!session.tick_pad(pad)) throw std::runtime_error("SP01 stopped");
            const auto p = w.get_vec(pawn, "Location");
            if (!std::isfinite(p.x+p.y+p.z) || p.z < 4800) throw std::runtime_error("fell below prologue");
            if (released >= 0 && frame == released + 5) {
                CHECK_EQ(w.get_byte(pawn, "Physics"), 1);
                CHECK(!w.get_byte(pc, "bIgnoreMoveInput") && !w.get_bool(pc, "bCinematicMode"));
                CHECK(!w.get_bool(pawn, "bCutsceneIsSkippable"));
                CHECK(w.get_object(pawn, "Base") && w.get_name(pawn, "BaseBoneName").none());
                CHECK(!apt::property(pawn, "BaseSkelComponent").object());
                // StaticMeshActor_1197 at (-21813.73,4565.67,7583.9995).
                // TdGame #6555 H=90, 00DBB07D pullback, 012BFD2E clearance.
                CHECK_NEAR(p.z, 7584.f + 90.f + 1.f + 2.15f, .01f);
                grounded = true;
            }
            if (drawn && !skip && handoff >= 0 && frame == handoff + 7 * hz &&
                std::filesystem::exists(chars + "bag.vsk"))
                check_staged_pose(session, Sp01NpcMeshKind::Bag);
            const bool final = helicopter >= 0 && frame == helicopter + hz;
            if (!final && (handoff < 0 || frame != handoff + hz)) continue;
            CHECK(w.get_bool(pc, "bCinematicMode") && w.get_byte(pc, "bIgnoreMoveInput"));
            CHECK_EQ(w.get_byte(pawn, "Physics"), 0);
            CHECK(w.get_bool(pawn, "bHardAttach") != final);
            CHECK(w.get_name(pawn, "BaseBoneName") == names().make("root"));
            CHECK_NEAR(w.get_vec(pawn, "RelativeLocation").y, -94.f, .1f);
            auto* mesh = apt::property(pawn, "Mesh1p").object();
            const auto* rig = w.vm().me_state->matinee_cast->player_track(mesh);
            if (!rig || !rig->sequence()) throw std::runtime_error("inactive player rig");
            CHECK(rig->sequence()->name == (final ? "sp01_helicopter_hang" : "sp01_baghandoff_faith"));
            if (drawn)
                check_staged_pose(session, final ? Sp01NpcMeshKind::Helicopter : Sp01NpcMeshKind::Celeste);
            PlayerCameraPOV view;
            if (!session.player_view(view, why)) throw std::runtime_error(why);
            if (std::abs(int16_t(view.rotation.pitch)) > 500) camera_moved = true;
            if (final) heli_pose = true;
            else bag_pose = true;
        }
        story.set_action_observer({});
        CHECK(bag_pose && heli_pose && grounded && camera_moved);
        CHECK(handoff > 0 && released > handoff && helicopter > released);
        CHECK_EQ(seeks, skip ? 2 : 0);
        CHECK_EQ(complete, 1);
        CHECK(story.level_completed() && story.level_completed()->map == "Escape_p" &&
              story.level_completed()->checkpoint == "Start");
        CHECK(session.chapter_transition_pending() == options.continue_to_next);
        CHECK(session.pending_zone_swap() == options.continue_to_next);
        CHECK(session.hud()->state().menu == MeHudMenu::Complete);
        CHECK(frame < (skip ? 28 : 69) * hz);
        CHECK_NEAR(w.get_vec(pawn, "Location").z, 5119.57f, 1.f);
        CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
        std::printf("    SP01 %d Hz handoff=%d release=%d helicopter=%d complete=%d skips=%d\n",
                    hz, handoff, released, helicopter, frame, seeks);
    }
}

TEST(me_sp01_live_me_streaming_order_and_shared_collision) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why))
        throw std::runtime_error(why);
    auto& story = session.story();
    auto& stream = *story.streaming;
    const auto* bridge = story.scene.collision.level("Edge_Pt1-Pt2_Slc");
    const auto* volumes = story.scene.volumes.level("Edge_Pt1-Pt2_Slc");
    CHECK(bridge && volumes && story.scene.volumes.level("Edge_Pt1"));
    const auto first = story.changes.size();
    CHECK(session.begin_pt2_probe(why));
    PadSample pad;
    pad.dt = 1.f / 60;
    for (int i = 0; i < 120 && !session.pending_zone_swap(); ++i) {
        CHECK(session.tick_pad(pad));
        CHECK(story.scene.collision.level("Edge_Pt1-Pt2_Slc") == bridge);
        CHECK(story.scene.volumes.level("Edge_Pt1-Pt2_Slc") == volumes);
    }
    CHECK(session.pending_zone_swap());
    size_t cursor = first;
    for (const char* name : {"Edge_Pt1", "Edge_Pt1_Art", "Edge_Pt1_Lw", "Edge_Pt1_Bac",
                             "Edge_Pt1_Bac2", "Edge_Pt1_Spt", "Edge_Pt1_Aud"}) {
        CHECK(cursor + 1 < story.changes.size());
        if (cursor + 1 >= story.changes.size()) return;
        const auto& hide = story.changes[cursor++];
        const auto& drop = story.changes[cursor++];
        CHECK(hide.package == name && hide.loaded && !hide.visible);
        CHECK(drop.package == name && !drop.loaded && !drop.visible && drop.frame == hide.frame);
        CHECK(!stream.level_loaded(name) && !story.scene.collision.level(name));
    }
    CHECK(!story.scene.volumes.level("Edge_Pt1"));
    CHECK(story.scene.volumes.level("Edge_Pt2"));
    CHECK(stream.level_loaded("Edge_Pt1-Pt2_Slc"));
    CHECK(stream.level_loaded("Edge_Pt2_Spt"));
    CHECK(story.scene.world.event_errors().empty());
    const auto report = stream.activation_report();
    CHECK(std::count_if(report.begin(), report.end(), [](const auto& line) {
        return line.find("unload GC ") == 0 && line.find(" packages=7 ") != std::string::npos;
    }) == 1);
    for (const char* name : {"Edge_Pt2", "Edge_Pt2_Art", "Edge_Pt2_Lw", "Edge_Pt2_Bac", "Edge_Pt2_Aud"}) {
        const auto& lk = story.scene.world.linker();
        auto it = std::find_if(lk.packages().begin(), lk.packages().end(),
                               [&](const auto& pkg) { return pkg->name() == name; });
        CHECK(it != lk.packages().end());
        if (it == lk.packages().end()) return;
        CHECK((*it)->released());
        CHECK(story.scene.collision.level(name));
        const auto prefix = std::string("activation sink ") + name + " exports=" +
                            std::to_string((*it)->exports().size()) + " ";
        CHECK(std::count_if(report.begin(), report.end(), [&](const auto& line) {
            return line.find(prefix) == 0;
        }) == 1);
    }
    // Exercise the same worker/owner split as the Vita transition. Keep
    // binding validation and audio registration on the simulation thread.
    const auto path = session.zone_scene_path(Sp01RenderZone::Zone2);
    ScenePrefetch pending;
    std::string read_error;
    bool ready = false;
    FramePipeline worker(true);
    worker.submit([&] { ready = pending.prepare(path, read_error); });
    std::vector<SceneBinding> bindings;
    worker.wait();
    if (!ready) throw std::runtime_error(read_error);
    const auto* cached = pending.bindings(path);
    CHECK(cached);
    if (!cached) return;
    if (!load_scene_bindings(path, &bindings, &why) ||
        !session.commit_zone_swap(Sp01RenderZone::Zone2, SceneBindingPlan(*cached), why))
        throw std::runtime_error(why);
    SceneData scene;
    SceneLods lods;
    CHECK(pending.take(path, false, scene, lods));
    CHECK_EQ(scene.bindings.size(), bindings.size());
    CHECK(!lods.indices.empty() && !lods.clusters.empty());
    CHECK(!session.pending_zone_swap());
    CHECK(story.scene.collision.level("Edge_Pt1-Pt2_Slc") == bridge);
    CHECK(story.scene.volumes.level("Edge_Pt1-Pt2_Slc") == volumes);
}

TEST(me_sp01_vita_pt2_probe_and_pause_reload) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;
    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    if (!session.boot(options, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.begin_pt2_probe(why)) throw std::runtime_error(why);
    auto& w = session.story().scene.world;
    PadSample pad;
    pad.dt = 1.f / 60;
    bool partial = false;
    bool warned_before_unload = false;
    CHECK(!session.leaving_first_zone());
    // The host can load all five maps within a single frame. Observe the
    // intermediate states from the package loader before each next arrival.
    session.story().streaming->set_loader([&](const std::string& name, std::string* error) {
        const auto& stream = *session.story().streaming;
        if (!stream.level_loaded("Edge_Pt1") && stream.level_loaded("Edge_Pt2") &&
            !stream.level_loaded("Edge_Pt2_Aud")) {
            partial = true;
            CHECK(session.leaving_first_zone());
            CHECK(!session.pending_zone_swap());
        }
        return Package::load_file(std::string(stage) + "/plain/" + name + ".upk", Package::Mode::kStream, error);
    });
    for (int i = 0; i < 120 && !session.pending_zone_swap(); ++i) {
        CHECK(session.tick_pad(pad));
        if (session.leaving_first_zone() && session.story().streaming->level_loaded("Edge_Pt1"))
            warned_before_unload = true;
    }
    CHECK(warned_before_unload);
    CHECK(partial);
    CHECK(session.pending_zone_swap());
    CHECK_EQ(session.telemetry().pt2_arrivals_resident, 5u);
    CHECK(session.story().active_checkpoint() == "News_Chopper");
    {
        SceneData scene;
        if (!load_scene_file(session.zone_scene_path(Sp01RenderZone::Zone2), &scene, &why) ||
            !session.commit_zone_swap(Sp01RenderZone::Zone2, SceneBindingPlan(scene.bindings), why))
            throw std::runtime_error(why);
    }
    CHECK(!session.leaving_first_zone());
    // The swap replaces the mixer. Warm the new bank without starting any
    // voices, then play through the music change and checkpoint reload.
    auto* audio = audio_instance(*session.runtime().vm);
    CHECK(audio && audio->ready());
    if (!audio || !audio->ready()) return;
    const auto resident = audio->mixer().encoded_bytes();
    CHECK(audio->cold_waves().empty());
    CHECK(resident > 0);
    CHECK_EQ(audio->stats().requests, 0);
    // A planned wave still on its way counts as read late on a busy machine.
    CHECK(amrtest::wait_for_reads([&] { return audio->mixer().prefetch_finished(); }));
    if (!session.finish_pt2_probe(why)) throw std::runtime_error(why);
    // Only the waves of one step may be read late, all in the tick of the step.
    // The music, the ambience and every other sound were warm.
    int late_ticks = 0;
    auto play_tick = [&] {
        const auto known = audio->cold_waves().size();
        CHECK(session.tick_pad(pad));
        late_ticks += audio->cold_waves().size() != known;
    };
    for (int i = 0; i < 120; ++i) play_tick();
    if (!session.load_characters(why) || !session.capture_characters(why)) throw std::runtime_error(why);
    const auto characters = std::filesystem::path(stage) / "scene" / "characters";
    // The other cinematic actors and the flags have their own files, in cast.list.
    std::set<std::string> cast;
    std::ifstream list(characters / "cast.list");
    for (std::string line; std::getline(list, line);) {
        std::istringstream row(line);
        std::string level, id, file, mesh, type;
        for (auto* cell : {&level, &id, &file, &mesh, &type}) std::getline(row, *cell, '\t');
        const bool rig = mesh.rfind("CH_", 0) == 0 || mesh.rfind("VH_", 0) == 0 || mesh.rfind("Bag.", 0) == 0;
        if (type == "placed" || !rig) cast.insert(file);
    }
    CHECK_EQ(session.characters().npc_mesh_count(), 6u + cast.size() +
        std::filesystem::exists(characters / "bag.vsk") + std::filesystem::exists(characters / "pigeon.vsk"));
    CHECK_EQ(session.characters().live_npc_count(), 10u);
    auto* pc = w.local_player()->controller();
    auto* before = w.get_object(pc, "Pawn");
    CHECK(session.press_hud(MeHudKey::Start) == MeHudAction::Pause);
    session.press_hud(MeHudKey::Down);
    CHECK(session.press_hud(MeHudKey::Cross) == MeHudAction::LastCheckpoint);
    auto* pawn = w.get_object(pc, "Pawn");
    CHECK(w.is_live(pawn) && pawn != before);
    const auto at = w.get_vec(sp01::checkpoint(w, "News_Chopper"), "Location");
    const auto pos = w.get_vec(pawn, "Location");
    CHECK(std::abs(pos.x - at.x) < 1.f && std::abs(pos.y - at.y) < 1.f);
    CHECK(session.hud()->state().menu == MeHudMenu::None);
    for (int i = 0; i < 60; ++i) play_tick();
    CHECK(w.get_object(pc, "Pawn") == pawn);
    audio->flush_output();
    CHECK(audio->stats().requests > 0);
    CHECK_EQ(audio->stats().errors, 0);
    const auto& late = audio->cold_waves();
    CHECK(late_ticks <= 1);
    CHECK(late.size() <= 2);
    for (const auto& key : late) {
        if (key.rfind("TdGame|A_Material_Footstep.", 0) != 0) throw std::runtime_error("read late: " + key);
    }
    // Nothing else came in: a wave of a step is under 8 KB.
    const auto grown = audio->mixer().encoded_bytes() - resident;
    CHECK(late.empty() ? grown == 0 : grown > 0 && grown < late.size() * 8 * 1024);
    PlayerCameraPOV view;
    if (!session.player_view(view, why)) throw std::runtime_error(why);
    CHECK(w.event_errors().empty());
    CHECK(w.vm().missing_natives().empty());
}

// A real SP01 brush across the metal staircase. Only the AI trace
// channels have the extra stop. The stairs behind it remain solid.
static void probe_sp01_ai_brushes(MeWorld& scene, Object* player, Object* bot) {
    auto& w = scene.world;
    Object *gate = nullptr, *ai = nullptr, *keep = nullptr, *limits = nullptr;
    for (auto* a : w.actors()) {
        if (!a || !a->package || a->package->name() != "Edge_Pt2_Spt") continue;
        switch (a->export_index + 1) {
        case 9922: ai = a; break;
        case 9930: keep = a; break;
        case 9938: gate = a; break;
        case 10023: limits = a; break;
        }
    }
    CHECK(gate && ai && keep && limits && bot && w.is_live(bot));
    if (!gate || !ai || !keep || !limits || !bot || !w.is_live(bot)) return;
    auto* scout = w.linker().find_class("TdGame.TdScout");
    CHECK(scout && scout->cdo && blocking_volume_trace_filter(scout->cdo)(gate));
    auto accepts = [&](Object* source, Object* brush, uint32_t flags = 0) {
        auto filter = blocking_volume_trace_filter(source, flags);
        ActorLineTrace policy{source, ActorTraceTargets::All, false, false, false, flags};
        CHECK_EQ(filter(brush), policy.accepts(brush, w.get_object(brush, "CollisionComponent"),
                                               CollisionSource::Brush));
        return filter(brush);
    };
    CHECK(!accepts(nullptr, gate));
    CHECK(!accepts(player, gate));
    CHECK(!accepts(player, keep) && accepts(bot, keep));
    CHECK(!accepts(player, limits) && !accepts(bot, limits));
    CHECK(!accepts(bot, ai));
    const auto location = w.get_vec(bot, "Location");
    w.set_vec(bot, "Location", {-19850, 2356, 6408});
    CHECK(accepts(bot, ai, 0x100000));
    w.set_vec(bot, "Location", w.get_vec(ai, "Location"));
    CHECK(!accepts(bot, ai, 0x100000));
    w.set_vec(bot, "Location", location);

    auto sweep = [&](Object* source) {
        auto filter = blocking_volume_trace_filter(source);
        LineTraceQuery query;
        query.filter = &filter;
        SweepHit hit;
        CHECK(scene.collision.sweep_cylinder({-19850,2356,6408}, {-20050,2356,6408},
                                             30, 80, &hit, nullptr, &query));
        return hit;
    };
    auto* health = w.prop_of(bot, "Health");
    CHECK(health && health->pk == PropKind::Int);
    if (!health || health->pk != PropKind::Int) return;
    const auto saved = apt::property(bot, "Health").as<int32_t>(PropKind::Int);
    const auto state = w.get_byte(bot, "MovementState");
    const auto ignore = w.get_bool(bot, "bIgnoreAIPawnBlockingVolumes");
    const int32_t alive = 1, dead = 0;
    std::memcpy(bot->props + health->offset, &alive, sizeof alive);
    w.set_byte(bot, "MovementState", 1);
    w.set_bool(bot, "bIgnoreAIPawnBlockingVolumes", false);
    CHECK(accepts(bot, gate));
    const auto player_hit = sweep(player), bot_hit = sweep(bot);
    CHECK(bot_hit.actor == gate && bot_hit.source == CollisionSource::Brush);
    CHECK(player_hit.actor && player_hit.actor != gate && player_hit.time > bot_hit.time);
    w.set_byte(bot, "MovementState", 77);
    CHECK(!accepts(bot, gate) && sweep(bot).actor == player_hit.actor);
    w.set_byte(bot, "MovementState", 1);
    w.set_bool(bot, "bIgnoreAIPawnBlockingVolumes", true);
    CHECK(!accepts(bot, gate));
    w.set_bool(bot, "bIgnoreAIPawnBlockingVolumes", false);
    std::memcpy(bot->props + health->offset, &dead, sizeof dead);
    CHECK(!accepts(bot, gate));
    std::memcpy(bot->props + health->offset, &saved, sizeof saved);
    w.set_byte(bot, "MovementState", state);
    w.set_bool(bot, "bIgnoreAIPawnBlockingVolumes", ignore);
}

TEST(me_sp01_vita_factory_npcs_skin_and_pt2_zone_swap) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    CHECK(data && stage);
    if (!data || !stage) return;

    const std::string chars = std::string(stage) + "/scene/characters/";
    CHECK(std::filesystem::exists(chars + "cop-patrol.vsk"));
    CHECK(std::filesystem::exists(chars + "cop-patrol-head4.vsk"));
    CHECK(std::filesystem::exists(chars + "cop-patrol-head5.vsk"));
    CHECK(std::filesystem::exists(chars + "cop-swat.vsk"));
    CHECK(std::filesystem::exists(chars + "helicopter.vsk"));
    CHECK(std::filesystem::exists(chars + "helicopter-hover.van"));

    Sp01VitaSession session;
    Sp01VitaOptions options;
    options.root = data;
    options.stage = stage;
    options.language = "FRA";
    std::string why;
    CHECK(session.boot(options, why));
    if (!why.empty()) return;
    CHECK(session.start(why));
    if (!why.empty()) return;

    // The flyover in Pt1 has its own cinematic binding even before
    // Kismet shows it. A later factory spawn must not own that track.
    auto& startup = session.story().scene.world;
    Object* flyover = startup.linker().find("Edge_Pt1_Spt.TheWorld.PersistentLevel.SkeletalMeshActor_8");
    auto* component = apt::property(flyover, "SkeletalMeshComponent").object();
    const auto* flight = startup.vm().me_state->matinee_cast->find(component);
    CHECK(flight && flight->level() == "Edge_Pt1_Spt" && !flight->local_pose().empty());

    // Direct factory activation bypasses the story's Edge_Pt2 load. Without
    // that floor, three patrol officers fall, die and lose their weapons
    // during the 240 ticks before the first capture.
    auto& stream = *session.story().streaming;
    CHECK(!stream.level_loaded("Edge_Pt2"));
    CHECK(stream.request("Edge_Pt2", true));
    stream.tick(0);
    stream.flush_checkpoint();
    stream.tick(0);
    CHECK(stream.level_visible("Edge_Pt2"));
    PadSample pad;
    pad.dt = 1.f / 60;
    for (bool recycle : {false, true}) {
        activate_sp01_factories(session.story(), recycle);
        for (int i = 0; i < 240; ++i) CHECK(session.tick_pad(pad));
    }

    CHECK(session.load_characters(why));
    if (!why.empty()) return;
    CHECK(session.capture_characters(why));
    if (!why.empty()) return;
    auto& cast = session.characters();
    auto* bot_class = session.story().scene.world.linker().find_class("TdGame.TdBotPawn");
    auto* helicopter_class = session.story().scene.world.linker().find_class("TdGame.TdVehicle_Helicopter");
    size_t spawned_bots = 0, spawned_helicopters = 0;
    for (Object* actor : session.story().scene.world.actors()) {
        if (!actor || !session.story().scene.world.is_live(actor)) continue;
        spawned_bots += bot_class && actor->is_a(bot_class) ? 1 : 0;
        spawned_helicopters += helicopter_class && actor->is_a(helicopter_class) ? 1 : 0;
    }
    CHECK_EQ(spawned_bots, 15u);  // recycled officers retain their actor and display slot
    CHECK_EQ(spawned_helicopters, 1u);

    // The animation clock advances while an off-camera patrol has no
    // consumer. Reading its bones for gameplay must resolve the same
    // current pose as the renderer, without a second advance.
    unsigned queried = 0;
    for (auto* a : session.story().scene.world.actors()) {
        auto& world = session.story().scene.world;
        if (!bot_class || !a || !a->is_a(bot_class) || !world.is_live(a)) continue;
        auto* mesh = world.get_object(a, "Mesh");
        auto* tree = mesh ? animtree_runtime(world, mesh) : nullptr;
        if (!tree || !tree->valid()) continue;
        std::vector<BoneXform> gameplay, rendered;
        CHECK(tree->component_bones(&gameplay));
        CHECK(tree->live_render_bones(&rendered));
        CHECK(!gameplay.empty() && gameplay.size() == rendered.size());
        if (!gameplay.empty() && gameplay.size() == rendered.size())
            CHECK(std::memcmp(gameplay.data(), rendered.data(), gameplay.size() * sizeof(BoneXform)) == 0);
        ++queried;
    }
    CHECK(queried > 0);
    bool patrol_mesh = false, swat_mesh = false, heli_mesh = false;
    for (size_t mesh = 0; mesh < cast.npc_mesh_count(); ++mesh) {
        patrol_mesh |= cast.npc_mesh_kind(mesh) == Sp01NpcMeshKind::PatrolCop;
        swat_mesh |= cast.npc_mesh_kind(mesh) == Sp01NpcMeshKind::Swat;
        heli_mesh |= cast.npc_mesh_kind(mesh) == Sp01NpcMeshKind::Helicopter;
    }
    CHECK(patrol_mesh);
    CHECK(swat_mesh);
    CHECK(heli_mesh);

    auto& w = session.story().scene.world;
    auto* pawn = w.local_player() && w.local_player()->controller()
                     ? w.get_object(w.local_player()->controller(), "Pawn") : nullptr;
    CHECK(pawn && w.is_live(pawn));
    Object* near_actor = nullptr;
    size_t bots = 0, helicopters = 0;
    for (size_t row = 0; row < cast.live_npc_count(); ++row) {
        const auto& npc = cast.live_npc(row);
        CHECK(npc.mesh >= 0 && size_t(npc.mesh) < cast.npc_mesh_count());
        CHECK(std::isfinite(npc.distance_sq));
        for (float v : npc.placement.m) CHECK(std::isfinite(v));
        if (npc.kind == Sp01NpcMeshKind::Helicopter) {
            ++helicopters;
            CHECK(!npc.matinee);
            auto* body = apt::property(npc.actor, "Mesh").object();
            auto* visual = apt::property(npc.actor, "HelicopterSkeletalMesh").object();
            CHECK(body && body != visual && visual == npc.component);
            auto* skin = apt::property(visual, "SkeletalMesh").object();
            CHECK(skin && skin->path() == "VH_Helicopter_01.SK_VH_Helicopter_01");
            const auto attachment = w.skeletal_attachment(visual);
            CHECK(attachment.parent == body && attachment.socket == names().make("Chassis"));
        } else if (npc.actor && npc.actor->is_a(bot_class)) {
            ++bots;
            if (!near_actor) near_actor = npc.actor;
        }
    }
    CHECK(cast.live_npc_count() >= 2);
    CHECK_EQ(bots, Sp01VitaCharacters::kMaxLiveBots);
    CHECK(helicopters == 1);

    // The factories cover the whole chapter, so the nearest spawned cops are
    // correctly beyond the adapter's draw distance at Edge_Start. Move
    // the pawn beside one bound cop for one capture, then restore the exact
    // story position before driving the Pt1 -> Pt2 transition.
    if (pawn && near_actor) {
        const Vec3 original = w.get_vec(pawn, "Location");
        Vec3 near = w.get_vec(near_actor, "Location");
        near.x += 180.f;
        near.z += 24.f;
        w.set_vec(pawn, "Location", near);
        CHECK(session.capture_characters(why));
        w.set_vec(pawn, "Location", original);
    }
    if (!why.empty()) return;

    size_t visible = 0, live_poses = 0, fallback_poses = 0;
    for (size_t row = 0; row < cast.live_npc_count(); ++row) {
        const auto& npc = cast.live_npc(row);
        visible += npc.visible ? 1 : 0;
        live_poses += npc.live_pose ? 1 : 0;
        fallback_poses += npc.fallback_pose ? 1 : 0;
    }
    std::printf("    npc census rows=%u/%u bots=%u helicopter=%u visible=%u live=%u fallback=%u\n",
                unsigned(cast.live_npc_count()), unsigned(Sp01VitaCharacters::kMaxLiveNpcs),
                unsigned(bots), unsigned(helicopters), unsigned(visible), unsigned(live_poses),
                unsigned(fallback_poses));
    CHECK(visible >= 1);
    CHECK(live_poses >= 1);

    std::vector<AliceDrawVertex> arms(cast.upper.vertices.size()), legs(cast.parts[0].vertices.size());
    std::vector<std::vector<AliceDrawVertex>> npc_storage(cast.live_npc_count());
    std::vector<AliceDrawVertex*> npc_out(cast.live_npc_count(), nullptr);
    for (size_t row = 0; row < cast.live_npc_count(); ++row) {
        const auto mesh = cast.live_npc(row).mesh;
        npc_storage[row].resize(cast.npcs[mesh].vertices.size());
        npc_out[row] = npc_storage[row].data();
    }
    CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size()));
    bool nonzero_npc_vertex = false;
    for (size_t row = 0; row < cast.live_npc_count(); ++row) {
        if (!cast.live_npc(row).visible) continue;
        for (const auto& vertex : npc_storage[row]) {
            CHECK(finite_vertex(vertex));
            nonzero_npc_vertex |= vertex.x != 0.f || vertex.y != 0.f || vertex.z != 0.f;
        }
    }
    CHECK(nonzero_npc_vertex);

    // A factory helicopter has no cinematic flyover. Its reference pose
    // stays centred on the chassis, including the imported mesh rotation.
    for (size_t i = 0; i < cast.live_npc_count(); ++i) {
        const auto& npc = cast.live_npc(i);
        if (!pawn || npc.kind != Sp01NpcMeshKind::Helicopter || npc.matinee) continue;
        const Vec3 at = w.get_vec(npc.actor, "Location");
        const Vec3 saved_pawn = w.get_vec(pawn, "Location");
        w.set_vec(pawn, "Location", at);
        CHECK(session.capture_characters(why));
        CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size()));
        w.set_vec(pawn, "Location", saved_pawn);
        CHECK(cast.live_npc(i).visible);
        CHECK(cast.live_npc(i).fallback_pose);
        float radius = 0, bottom = 1.e9f, top = -1.e9f;
        for (const auto& v : npc_storage[i]) {
            radius = std::max(radius, std::hypot(v.x - at.x, v.y - at.y, v.z - at.z));
            bottom = std::min(bottom, v.z - at.z);
            top = std::max(top, v.z - at.z);
        }
        CHECK(radius > 980.f && radius < 1000.f);
        CHECK_NEAR(bottom, 0.f, 1.f);
        CHECK_NEAR(top, 380.74f, 1.f);
        break;
    }

    // Stress the worst case: every factory cop is in melee range, so all are
    // due on every capture. No simulation ticks while the actors are moved.
    const auto anchor = w.get_vec(pawn, "Location");
    std::vector<size_t> squad;
    std::vector<Object*> equipped;
    std::vector<Vec3> saved;
    size_t max_vertices = 0;
    for (size_t i = 0; i < cast.live_npc_count(); ++i) {
        const auto& row = cast.live_npc(i);
        max_vertices = std::max(max_vertices, npc_storage[i].size());
        if (!row.actor || !row.actor->is_a(bot_class)) continue;
        squad.push_back(i);
        CHECK(apt::property(row.actor, "Health").as<int32_t>(PropKind::Int) > 0);
        equipped.push_back(w.get_object(row.actor, "Weapon"));
        CHECK(equipped.back() != nullptr);
        saved.push_back(w.get_vec(row.actor, "Location"));
        w.set_vec(row.actor, "Location", {anchor.x + 50.f + 20.f * float(i), anchor.y, anchor.z});
    }
    CHECK_EQ(squad.size(), Sp01VitaCharacters::kMaxLiveBots);
    std::vector<uint64_t> serial(cast.live_npc_count());
    std::vector<size_t> updates(cast.live_npc_count());
    size_t peak = 0, cached_frames = 0;
    const size_t frames = 2 * cast.live_npc_count();
    for (size_t frame = 0; frame < frames; ++frame) {
        for (size_t i = 0; i < serial.size(); ++i) serial[i] = cast.npc_skin_serial(i);
        for (auto i : squad) w.set_float(cast.live_npc(i).actor, "LastRenderTime", -1.f);
        CHECK(session.capture_characters(why));
        auto previous = npc_storage;
        for (auto& buffer : npc_storage) std::fill(buffer.begin(), buffer.end(), AliceDrawVertex{});
        CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size()));
        size_t changed = 0, vertices = 0;
        for (size_t i = 0; i < serial.size(); ++i) {
            if (serial[i] == cast.npc_skin_serial(i)) continue;
            ++changed;
            ++updates[i];
            vertices += npc_storage[i].size();
        }
        peak = std::max(peak, vertices);
        CHECK(changed <= 3);
        CHECK_EQ(vertices, cast.last_npc_skin_vertices());
        CHECK(vertices <= 3 * max_vertices);
        for (auto i : squad) {
            const auto& row = cast.live_npc(i);
            if (frame >= cast.live_npc_count()) CHECK(row.visible);
            if (!row.visible) continue;
            CHECK_NEAR(w.get_float(row.actor, "LastRenderTime"), w.time(), 1e-4);
            if (serial[i] == cast.npc_skin_serial(i)) {
                CHECK(std::memcmp(previous[i].data(), npc_out[i], previous[i].size() * sizeof(AliceDrawVertex)) == 0);
                ++cached_frames;
            }
        }
    }
    CHECK(cached_frames > 0);
    // Alternate retained GPU banks, without advancing simulation. Each
    // bank needs one upload per visible serial, even if the other has it.
    Sp01VitaCharacters::NpcSkinSlot banks[2];
    auto second = npc_storage;
    std::vector<AliceDrawVertex*> other(npc_out.size());
    size_t uploaded = 0;
    for (size_t i = 0; i < other.size(); ++i) {
        other[i] = second[i].data();
        if (cast.live_npc(i).visible) uploaded += second[i].size();
    }
    CHECK(uploaded > 0);
    for (int visit = 0; visit < 4; ++visit) {
        auto& bank = banks[visit & 1];
        auto& ptrs = visit & 1 ? other : npc_out;
        CHECK(cast.skin_multi(arms.data(), legs.data(), ptrs.data(), ptrs.size(), &bank));
        CHECK_EQ(cast.last_npc_upload_vertices(), visit < 2 ? uploaded : 0u);
        CHECK_EQ(cast.last_npc_skin_vertices(), 0u);
    }
    // Changing the destination or advancing the pose must invalidate
    // stale contents. Compare the copied bytes to a clean CPU output.
    CHECK(cast.skin_multi(arms.data(), legs.data(), other.data(), other.size(), &banks[0]));
    CHECK_EQ(cast.last_npc_upload_vertices(), uploaded);
    CHECK(session.capture_characters(why));
    CHECK(cast.skin_multi(arms.data(), legs.data(), other.data(), other.size(), &banks[1]));
    CHECK(cast.last_npc_upload_vertices() > 0);
    CHECK_EQ(cast.last_npc_upload_vertices(), cast.last_npc_skin_vertices());
    CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size()));
    for (auto i : squad)
        CHECK(std::memcmp(other[i], npc_out[i], second[i].size() * sizeof(AliceDrawVertex)) == 0);
    for (auto i : squad) CHECK(updates[i] >= 2);

    // Keep the preceding draw in flight across every capture. A repeated
    // pose must issue no upload, and the next update must use the other bank.
    Sp01VitaCharacters::NpcSkinSlot retained;
    for (int frame = 0; frame < 12; ++frame) {
        const auto busy = retained;
        const auto before_a = npc_storage;
        const auto before_b = second;
        const bool advance = frame == 4 || frame == 5 || frame == 10;
        if (advance) CHECK(session.capture_characters(why));
        CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size(), &retained, other.data()));
        if (frame && !advance) CHECK_EQ(cast.last_npc_upload_vertices(), 0u);
        if (advance) CHECK(cast.last_npc_upload_vertices() > 0);
        for (auto i : squad) {
            const auto& prev = busy.rows[i];
            const auto& next = retained.rows[i];
            if (!prev.output) continue;
            const auto& saved = prev.output == npc_out[i] ? before_a[i] : before_b[i];
            CHECK(std::memcmp(prev.output, saved.data(), saved.size() * sizeof(AliceDrawVertex)) == 0);
            CHECK((prev.serial == next.serial) == (prev.output == next.output));
        }
    }
    if (!squad.empty()) CHECK_EQ(updates[squad.front()], frames);
    std::printf("    npc stagger frames=%zu peak_vertices=%zu cached_draws=%zu\n", frames, peak, cached_frames);
    // A held gun is an attachment, not a substitute for one of the eight
    // pawns. A retained body must stop drawing it on the very tick the
    // component is hidden, including when another officer uses the same VSK.
    using Cast = Sp01VitaCharacters;
    auto capacities = cast.draw_capacities();
    const bool have_colt = std::filesystem::exists(chars + "weapon-TdGame-42524.vsk");
    const bool have_rifle = std::filesystem::exists(chars + "weapon-TdGame-42526.vsk");
    CHECK_EQ(cast.npcs.size(), cast.npc_mesh_count() + size_t(have_colt) + size_t(have_rifle));
    const bool have_props = std::filesystem::exists(chars + "cast.list");
    CHECK_EQ(capacities.size(), have_props ? Cast::kMaxDraws
                                           : have_colt || have_rifle ? Cast::kFirstProp : Cast::kMaxLiveNpcs);
    for (const auto& line : cast.undrawn()) std::printf("    not drawn: %s\n", line.c_str());
    CHECK(cast.undrawn().empty());
    CHECK_EQ(cast.draw_mesh(Cast::kPlayerWeapon), -1);
    CHECK_EQ(cast.draw_mesh(Cast::kMaxDraws), -1);
    if (have_colt && have_rifle && capacities.size() >= Cast::kFirstProp) {
        auto outputs = npc_out;
        outputs.resize(Cast::kMaxDraws);
        std::vector<std::vector<AliceDrawVertex>> attachments(Cast::kMaxDraws);
        for (size_t j = Cast::kPlayerWeapon; j < capacities.size(); ++j) {
            attachments[j].resize(capacities[j]);
            outputs[j] = attachments[j].data();
        }
        auto rendered = [&] {
            size_t count = 0;
            for (size_t j = Cast::kPlayerWeapon + 1; j < Cast::kFirstProp; ++j)
                if (cast.draw_mesh(j) >= 0) ++count;
            return count;
        };
        Cast::NpcSkinSlot bank;
        CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size(), &bank));
        const auto count = rendered();
        // The capture-only loop must keep the original eight attachments.
        CHECK_EQ(count, squad.size());
        for (size_t i = 0; i < squad.size(); ++i) {
            const auto& row = cast.live_npc(squad[i]);
            CHECK(w.get_object(row.actor, "Weapon") == equipped[i]);
            auto* mesh = apt::property(equipped[i], "Mesh").object();
            CHECK(mesh && w.skeletal_attachment(mesh).parent == row.component);
        }
        for (size_t i = 0; i < count; ++i) {
            const size_t j = Cast::kPlayerWeapon + 1 + i;
            const int mesh = cast.draw_mesh(j);
            CHECK(mesh >= int(cast.npc_mesh_count()) && size_t(mesh) < cast.npcs.size());
            if (mesh < 0 || size_t(mesh) >= cast.npcs.size()) continue;
            CHECK(cast.npcs[mesh].vertices.size() <= capacities[j]);
            for (size_t k = 0; k < cast.npcs[mesh].vertices.size(); ++k) {
                const auto& v = attachments[j][k];
                CHECK(finite_vertex(v));
                CHECK(std::hypot(v.x - anchor.x, v.y - anchor.y, v.z - anchor.z) < 500.f);
            }
        }
        CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size(), &bank));
        CHECK_EQ(cast.last_npc_upload_vertices(), 0u);
        // Change just the weapon destinations, keeping the previous GPU
        // bank untouched. Filling a second slot must not skin a second time.
        auto copies = attachments;
        for (size_t j = Cast::kPlayerWeapon + 1; j < Cast::kFirstProp; ++j) {
            std::fill(copies[j].begin(), copies[j].end(), AliceDrawVertex{});
            outputs[j] = copies[j].data();
        }
        auto next_bank = bank;
        CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size(), &next_bank));
        CHECK_EQ(cast.last_npc_skin_vertices(), 0u);
        CHECK(cast.last_npc_upload_vertices() > 0);
        for (size_t j = Cast::kPlayerWeapon + 1; j < Cast::kFirstProp; ++j) {
            const int mesh = cast.draw_mesh(j);
            if (mesh >= 0)
                CHECK(!std::memcmp(outputs[j], attachments[j].data(),
                                   cast.npcs[mesh].vertices.size() * sizeof(AliceDrawVertex)));
            outputs[j] = attachments[j].data();
        }
        Object* gun_mesh = nullptr;
        for (auto index : squad) {
            auto* weapon = w.get_object(cast.live_npc(index).actor, "Weapon");
            auto* held = apt::property(weapon, "Mesh").object();
            if (held && !w.get_bool(held, "HiddenGame") &&
                w.skeletal_attachment(held).parent == cast.live_npc(index).component) {
                gun_mesh = held;
                break;
            }
        }
        CHECK(gun_mesh != nullptr);
        if (gun_mesh) {
            w.set_bool(gun_mesh, "HiddenGame", true);
            CHECK(session.capture_characters(why));
            CHECK_EQ(rendered() + 1, count);
            CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size(), &bank));
            w.set_bool(gun_mesh, "HiddenGame", false);
            for (size_t j = 0; j < frames && rendered() < count; ++j) {
                CHECK(session.capture_characters(why));
                CHECK(cast.skin_multi(arms.data(), legs.data(), outputs.data(), outputs.size(), &bank));
            }
            CHECK_EQ(rendered(), count);
        }
    }

    PlayerCameraPOV pov;
    const bool have_view = w.local_player() && w.local_player()->camera_pov(&pov);
    CHECK(have_view);
    if (!squad.empty() && have_view) {
        const auto forward = quat_rotate(quat_from_rot(pov.rotation), {1, 0, 0});
        const auto i = squad.front();
        auto* actor = cast.live_npc(i).actor;
        w.set_vec(actor, "Location", {pov.location.x - forward.x * 2000, pov.location.y - forward.y * 2000,
                                       pov.location.z - forward.z * 2000});
        w.set_float(actor, "LastRenderTime", -1.f);
        const auto before = cast.npc_skin_serial(i);
        CHECK(session.capture_characters(why));
        CHECK(!cast.live_npc(i).visible);
        CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size()));
        CHECK_EQ(before, cast.npc_skin_serial(i));
        CHECK_EQ(w.get_float(actor, "LastRenderTime"), -1.f);

        // A cop can be in front of Faith but fully outside the picture.
        // On re-entry just the near shoulder fits. Never reuse vertices
        // from the old spot while the pose is waiting for its turn.
        const auto right = quat_rotate(quat_from_rot(pov.rotation), {0, 1, 0});
        const float side = 1000.f * std::tan(pov.fov * 3.14159265f / 360.f);
        auto at = [&](float offset) -> Vec3 {
            return {pov.location.x + forward.x * 1000.f + right.x * offset,
                    pov.location.y + forward.y * 1000.f + right.y * offset,
                    pov.location.z + forward.z * 1000.f + right.z * offset};
        };
        w.set_vec(actor, "Location", at(side + 1600.f));
        CHECK(session.capture_characters(why));
        CHECK(!cast.live_npc(i).visible);
        CHECK_EQ(w.get_float(actor, "LastRenderTime"), -1.f);
        w.set_vec(actor, "Location", at(side + 12.f));
        for (size_t n = 0; n < cast.live_npc_count(); ++n) {
            CHECK(session.capture_characters(why));
            CHECK(cast.skin_multi(arms.data(), legs.data(), npc_out.data(), npc_out.size()));
            if (cast.live_npc(i).visible) break;
        }
        CHECK(cast.live_npc(i).visible);
        CHECK(cast.npc_skin_serial(i) != before);
        CHECK_NEAR(w.get_float(actor, "LastRenderTime"), w.time(), 1.e-4);
    }
    for (size_t j = 0; j < squad.size(); ++j) w.set_vec(cast.live_npc(squad[j]).actor, "Location", saved[j]);

    // Restore the original streaming state before testing the real handoff.
    CHECK(stream.release_request("Edge_Pt2"));
    stream.tick(0);
    CHECK(!stream.level_loaded("Edge_Pt2"));
    auto* hud_before = session.hud();
    CHECK(pawn && w.is_live(pawn));
    CHECK(hud_before != nullptr);

    auto* intro = sp01::checkpoint(w, "After_Intro");
    CHECK(intro != nullptr);
    if (!intro) return;
    const auto z1 = sp01::restore_levels(w, intro);
    CHECK(w.kismet()->send_remote(names().make("IntroCS_Finished"), pawn));
    CHECK(tick_until_sp01_levels(session, z1));

    auto* wi = w.world_info();
    Object* trigger = nullptr;
    for (auto* obj : w.actors())
        if (obj && wi && obj->package == wi->package && obj->export_index + 1 == 2000) trigger = obj;
    CHECK(trigger != nullptr);
    if (!trigger) return;
    w.kismet()->notify_touch(trigger, pawn, true);
    auto* prologue = sp01::checkpoint(w, "News_Chopper");
    CHECK(prologue != nullptr);
    if (!prologue) return;
    const auto z2 = sp01::restore_levels(w, prologue);
    CHECK(tick_until_sp01_levels(session, z2));
    CHECK(session.pending_zone_swap());

    SceneData pt2_scene;
    CHECK(load_scene_file(session.zone_scene_path(Sp01RenderZone::Zone2), &pt2_scene, &why));
    CHECK_EQ(pt2_scene.bindings.size(), 80u);
    SceneBindingPlan pt2_plan(pt2_scene.bindings);
    CHECK(session.commit_zone_swap(Sp01RenderZone::Zone2, pt2_plan, why));
    if (!why.empty()) return;
    CHECK(session.active_zone() == Sp01RenderZone::Zone2);
    CHECK(!session.pending_zone_swap());
    CHECK_EQ(session.telemetry().zone_mover_bindings, 80u);
    CHECK_EQ(session.telemetry().zone_resolved_movers, 80u);

    auto* audio = audio_instance(*session.runtime().vm);
    CHECK(audio != nullptr);
    if (audio) {
        CHECK(audio->ready());
        audio->flush_output();
        CHECK(audio->error().empty());
        CHECK_EQ(audio->stats().errors, 0);
    }
    CHECK(pawn && w.is_live(pawn));
    CHECK(session.hud() == hud_before);
    CHECK(session.story().streaming != nullptr);
    probe_sp01_ai_brushes(session.story().scene, pawn, near_actor);

    CHECK(session.capture_characters(why));
    CHECK(cast.live_npc_count() >= 2);
    std::printf("    zone swap Pt1->Pt2 movers=%u/%u audio_errors=%u npc_rows=%u\n",
                unsigned(session.telemetry().zone_resolved_movers),
                unsigned(session.telemetry().zone_mover_bindings),
                audio ? unsigned(audio->stats().errors) : 0u,
                unsigned(cast.live_npc_count()));
}

namespace {

void check_patrol_trace(World& w, Object* player, Object* target, int item, const char* expected) {
    auto* mesh = w.get_object(target, "Mesh3p");
    const auto bodies = apt::property(w.get_object(mesh, "PhysicsAsset"), "BodySetup");
    auto* setup = bodies.element(item).object();
    const Name bone = names().make(expected);
    CHECK(setup && w.get_name(setup, "BoneName") == bone);
    auto* tree = animtree_runtime(w, mesh);
    int index;
    if (!tree || !tree->find_bone_index(bone, &index)) throw std::runtime_error(expected);
    // Check every matrix byte in reverse order, including shared parents.
    AnimTreeRuntime::BoneMatrices full, sparse;
    if (!tree->bone_matrices(full)) throw std::runtime_error("missing full pose");
    std::vector<Mat4> expected_pose(full.pose->size());
    for (size_t i = 0; i < expected_pose.size(); ++i)
        CHECK(full.get(int(i), expected_pose[i]));
    if (!tree->bone_matrices(sparse, true)) throw std::runtime_error("missing trace pose");
    CHECK(sparse.skeleton != nullptr);
    for (size_t i = expected_pose.size(); i-- > 0;) {
        Mat4 actual;
        CHECK(sparse.get(int(i), actual));
        CHECK(!std::memcmp(actual.m, expected_pose[i].m, sizeof actual.m));
    }
    const auto geom = apt::property(setup, "AggGeom");
    const auto elem = geom.field(item == 3 ? "SphylElems" : "BoxElems").element(0);
    const auto origin = elem.field("TM").field("WPlane").as<Vec3>(PropKind::Struct);
    const auto center = mat4_point(tree->bone_matrix(index), origin);
    const Vec3 start{center.x + 45, center.y, center.z};
    ActorLineTrace ray{player, ActorTraceTargets::Projectile};
    ray.flags = retail_script_trace_flags(true, true, 0, false);
    CollisionHit hit;
    auto cast = [&] { return actor_trace(w, player, start, center, {}, false, &hit, &ray); };
    CHECK(cast() && hit.actor == target && hit.component == mesh && hit.bone_name == bone);
    CHECK_EQ(hit.item, item);
    CHECK(hit.time > 0 && hit.time < 1 && hit.normal.x > 0);
    CHECK(hit.producer_phys_material && hit.producer_phys_material == w.get_object(setup, "PhysMaterial"));
    const auto hits = actor_trace_hits(w, player, start, center, {}, false, &ray);
    CHECK_EQ(std::count_if(hits.begin(), hits.end(), [target](const auto& h) { return h.actor == target; }), 1);

    // Check native Trace publication with and without a material override.
    auto publish = [&](Object* physical) {
        CHECK(w.event_parms(player, "Trace", [&](Function* fn, uint8_t* p) {
            auto field = [&](const char* key) { return p + fn->find_prop(names().make(key))->offset; };
            std::memcpy(field("TraceStart"), &start, sizeof start);
            std::memcpy(field("TraceEnd"), &center, sizeof center);
            bool_set(fn->find_prop(names().make("bTraceActors")), field("bTraceActors"), true);
        }, [&](Function* fn, const uint8_t* p) {
            auto parm = [&](const char* key) {
                auto* prop = fn->find_prop(names().make(key));
                return apt::Value{prop, prop ? p + prop->offset : nullptr};
            };
            const auto info = parm("HitInfo");
            CHECK(parm("ReturnValue").object() == target);
            CHECK(info.field("HitComponent").object() == mesh);
            CHECK(info.field("PhysMaterial").object() == physical);
            CHECK(info.field("BoneName").as<Name>(PropKind::Name) == bone);
            CHECK_EQ(info.field("Item").as<int>(PropKind::Int), item);
            CHECK_EQ(info.field("LevelIndex").as<int>(PropKind::Int), -1);
            const auto location = parm("HitLocation").as<Vec3>(PropKind::Struct);
            const auto normal = parm("HitNormal").as<Vec3>(PropKind::Struct);
            CHECK_NEAR(location.x, hit.location.x, .001f);
            CHECK_NEAR(normal.x, hit.normal.x, .0001f);
        }, true));
    };
    publish(hit.producer_phys_material);
    auto* alternate = w.get_object(bodies.element(item == 3 ? 1 : 3).object(), "PhysMaterial");
    auto* original = w.get_object(mesh, "PhysMaterialOverride");
    w.set_object(mesh, "PhysMaterialOverride", alternate);
    publish(alternate);
    w.set_object(mesh, "PhysMaterialOverride", original);

    ray.complex = true;
    ray.flags = retail_script_trace_flags(true, true, 1, false);
    CHECK(cast() && hit.item == item);
    auto* asset = w.get_object(mesh, "PhysicsAsset");
    w.set_object(mesh, "PhysicsAsset", nullptr);
    CHECK(!cast() || hit.component != mesh);
    w.set_object(mesh, "PhysicsAsset", asset);
    w.set_bool(mesh, "BlockZeroExtent", false);
    CHECK(!cast() || hit.component != mesh);
    w.set_bool(mesh, "BlockZeroExtent", true);
    w.set_bool(setup, "bBlockZeroExtent", false);
    CHECK(!cast() || hit.item != item);
    w.set_bool(setup, "bBlockZeroExtent", true);
    w.set_name(setup, "BoneName", {});
    CHECK(!cast() || hit.item != item);
    w.set_name(setup, "BoneName", bone);
    const auto scale = w.get_vec(mesh, "Scale3D");
    w.set_vec(mesh, "Scale3D", {1, 2, 1});
    CHECK(!cast() || hit.component != mesh);
    w.set_vec(mesh, "Scale3D", scale);
    CHECK(cast() && hit.item == item);

    const auto p = w.get_vec(target, "Location");
    const Vec3 approach{p.x + 100, p.y, p.z};
    CHECK(actor_trace(w, player, approach, p, {3,3,3}, false, &hit, &ray));
    CHECK(hit.actor == target && hit.component == w.get_object(target, "CollisionComponent"));
    CHECK(hit.bone_name.none());
    ray.source = target;
    CHECK(!actor_trace(w, target, start, center, {}, false, &hit, &ray) || hit.actor != target);
    auto* owner = w.get_object(target, "Owner");
    w.set_object(target, "Owner", player);
    ray.source = player;
    CHECK(!cast() || hit.actor != target);
    w.set_object(target, "Owner", owner);
}

void patrol_weapon_run(const char* data, const char* stage, int hz, int item, const char* bone,
                       float z, float y, bool empty) {
    Sp01VitaSession game;
    Sp01VitaOptions opt;
    opt.root = data;
    opt.stage = stage;
    opt.language = "FRA";
    std::string why;
    SceneData zone;
    if (!game.boot(opt, why) || !game.start(why) || !game.advance_to_playable_start(why) ||
        !game.resume_checkpoint("Rooftop_Action", why) ||
        !load_scene_file(game.zone_scene_path(Sp01RenderZone::Zone2), &zone, &why) ||
        !game.commit_zone_swap(Sp01RenderZone::Zone2, SceneBindingPlan(zone.bindings), why))
        throw std::runtime_error(why);
    auto& w = game.story().scene.world;
    auto* pc = w.local_player()->controller();
    auto* player = w.get_object(pc, "Pawn");
    PlayerCameraPOV view;
    if (!game.player_view(view, why) || !game.load_characters(why)) throw std::runtime_error(why);
    Object* factory = nullptr;
    for (auto* o : w.linker().objects())
        if (o && o->export_index + 1 == 8162 && o->package && o->package->name() == "Edge_Pt2_Spt")
            factory = o;
    CHECK(factory && w.kismet()->activate_input(factory, 0));
    PadSample pad{};
    pad.dt = 1.f / hz;
    auto step = [&] {
        if (!game.tick_pad(pad) || !game.player_view(view, why) || !game.capture_characters(why))
            throw std::runtime_error(why);
    };
    for (int i = 0; i < hz; ++i) step();
    auto hp = [](Object* o) { return apt::property(o, "Health").as<int>(PropKind::Int); };
    Object *first = nullptr, *second = nullptr;
    for (const auto& pair : w.kismet()->spawned()) {
        auto* o = pair.pawn;
        if (hp(o) <= 0 || !w.get_object(o, "Weapon")) continue;
        if (!first) first = o;
        else { second = o; break; }
    }
    if (!first || !second) throw std::runtime_error("missing armed patrol pair");
    // The local pawn's Mesh is first person. Its independently collidable
    // Mesh3p includes Head, unlike the patrol skeleton.
    auto* third = w.get_object(player, "Mesh3p");
    CHECK(third && third != w.get_object(player, "Mesh"));
    auto* tree = animtree_runtime(w, third);
    Vec3 head{};
    const Name head_name = names().make("Head");
    if (!tree || !tree->bone_transform(head_name, 0, &head, nullptr))
        throw std::runtime_error("missing player head pose");
    ActorLineTrace shot{first, ActorTraceTargets::Projectile, false, false, true, 0x228bf};
    CollisionHit contact;
    CHECK(actor_trace(w, first, {head.x-60, head.y, head.z}, {head.x+60, head.y, head.z},
                      {}, false, &contact, &shot));
    CHECK(contact.actor == player && contact.component == third && contact.bone_name == head_name);
    CHECK_EQ(contact.item, 16);

    auto place = [&](Object* o, float distance, float dy, float dz) {
        const auto yaw = w.get_rot(pc, "Rotation").yaw;
        const auto pos = w.get_vec(player, "Location");
        const auto& math = UeMath::get();
        w.set_vec(o, "Location", {pos.x + distance*math.cos_u(yaw), pos.y + distance*math.sin_u(yaw) + dy,
                                   pos.z + dz});
        w.set_rot(o, "Rotation", w.get_rot(player, "Rotation"));
        w.set_float(o, "LastRenderTime", w.time());
    };
    place(first, 115, 0, 0);
    CHECK(w.event(pc, "MaintainEnemyList"));
    const int duration = (empty ? 4 : 2) * hz;
    const auto* pickup = w.linker().find_class("TdGame.TdPickup");
    Object *cop_drop = nullptr, *player_drop = nullptr;
    bool armed = false, cooldown = false, available = false;
    std::vector<int> health{hp(second)};
    for (int i = 0; i < 12*hz; ++i) {
        const int u = i - 3*hz;
        if (u >= -2 && u < duration) place(second, 400, y, z);
        if (u == 0) check_patrol_trace(w, player, second, item, bone);
        pad.buttons = i < hz/10 || u == duration ? MeTriangle :
                      u >= 0 && u < duration && u % (hz/2) < 3 ? MeSquare : 0;
        step();
        armed |= w.get_object(player, "Weapon") != nullptr;
        if (hp(second) != health.back()) health.push_back(hp(second));
        if (!player_drop) {
            for (auto* o : w.actors()) {
                if (!w.is_live(o) || !o->is_a(pickup)) continue;
                const int rounds = apt::property(o, "AmmoCount").as<int>(PropKind::Int);
                if (rounds == 8) cop_drop = o;
                if (u >= duration && rounds == (empty ? 0 : 4)) player_drop = o;
            }
        }
        if (!player_drop || !w.is_live(player_drop)) continue;
        const auto* state = w.script_state(player_drop);
        if (!state || !state->state) continue;
        cooldown |= state->state->name == names().make("CoolDown");
        available |= state->state->name == names().make("Pickup");
    }
    const std::vector<int> expected = item == 3 ? std::vector<int>{100, 16, -68}
                                               : std::vector<int>{100, 58, 16, -26};
    CHECK(health == expected);
    CHECK(armed && hp(first) <= 0 && !w.get_object(player, "Weapon"));
    CHECK(cop_drop && player_drop && cop_drop != player_drop && w.is_live(cop_drop));
    if (empty) CHECK(cooldown && !w.is_live(player_drop));
    else if (player_drop) {
        CHECK(available && w.is_live(player_drop) && w.get_float(player_drop, "LifeSpan") > 980.f);
        // Exercise the real timeout without waiting out the 1000-second timer.
        w.set_float(player_drop, "LifeSpan", .25f);
        for (int i = 0; i < hz; ++i) step();
        CHECK(!w.is_live(player_drop) && w.is_live(cop_drop));
    }
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
    CHECK(take_native_export_errors().empty());
}

}  // namespace

TEST(me_sp01_patrol_disarm_fire_and_drop) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_SP01_STAGE");
    if (!data && !stage) return;
    if (!data || !stage) throw std::runtime_error("SP01 data and stage must be paired");
    for (int hz : {30, 60}) {
        patrol_weapon_run(data, stage, hz, 1, "Spine1", 35, 0, true);
        patrol_weapon_run(data, stage, hz, 3, "Neck", 0, 0, false);
        patrol_weapon_run(data, stage, hz, 13, "RightUpLeg", 90, 10, false);
    }
}

namespace {

// Flight, restored at a checkpoint with its zone committed.
void take_zone_swap(Sp01VitaSession& session, const std::string& point) {
    if (!session.pending_zone_swap()) return;
    const int zone = session.target_zone_index();
    std::vector<SceneBinding> bindings;
    std::string why;
    if (!load_scene_bindings(session.zone_scene_path(zone), &bindings, &why) ||
        !session.commit_zone_swap(zone, SceneBindingPlan(bindings), why))
        throw std::runtime_error(point + ": " + why);
}

void flight_at(Sp01VitaSession& session, const char* data, const char* stage, const std::string& point) {
    Sp01VitaOptions opt;
    opt.chapter = "SP01b";
    opt.language = "FRA";
    opt.root = data;
    opt.stage = stage;
    std::string why;
    if (!session.boot(opt, why) || !session.start(why) || !session.advance_to_playable_start(why) ||
        !session.resume_checkpoint(point, why))
        throw std::runtime_error(point + ": " + why);
    take_zone_swap(session, point);
}

void idle_tick(Sp01VitaSession& session, int tick) {
    PadSample idle{};
    idle.dt = 1.f / 30;
    if (session.tick_pad(idle)) return;
    PlayerCameraPOV view;
    std::string why;
    session.player_view(view, why);
    throw std::runtime_error("game stopped at tick " + std::to_string(tick) + ": " + why);
}

void check_no_script_gap(World& w) {
    for (const auto& e : w.event_errors()) std::printf("    event %s\n", e.first.c_str());
    for (const auto& n : w.vm().missing_natives()) std::printf("    missing %s\n", n.c_str());
    CHECK(w.event_errors().empty() && w.vm().missing_natives().empty());
}

}  // namespace

// A SWAT bot at After_Office throws a grenade on its own while the player
// stands still. ThrowGrenade is latent: the bot must turn, wait for its
// animation, release the grenade and go back to the fight. The game must
// then live through the explosion and its fading light.
TEST(me_flight_bot_throws_a_grenade_and_the_game_goes_on) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    Sp01VitaSession session;
    flight_at(session, data, stage, "After_Office");
    auto& w = session.story().scene.world;
    int entered = -1, left = -1, thrown = -1;
    bool lit = false;
    Object* thrower = nullptr;
    Object* light = nullptr;
    for (int tick = 0; tick < 60 * 30 && (left < 0 || tick < left + 15 * 30); ++tick) {
        idle_tick(session, tick);
        auto throwing = [&](Object* bot) {
            const auto* state = w.script_state(bot);
            return state && state->node && state->latent_id == 3056;
        };
        for (auto* actor : w.actors()) {
            if (!w.is_live(actor)) continue;
            if (!thrower && apt::is_a(actor, "TdAIController") && throwing(actor)) { thrower = actor; entered = tick; }
            if (!apt::is_a(actor, "TdProj_Grenade")) continue;
            if (thrown < 0) thrown = tick;
            if (auto* flash = w.get_object(actor, "DynamicLightFlashLight")) light = flash;
            lit |= light && w.get_bool(light, "bEnabled") && w.get_float(light, "Brightness") > 0.f;
        }
        if (thrower && left < 0 && !throwing(thrower)) left = tick;
    }
    std::printf("    grenade: wait from tick %d to %d, released at %d, flash=%d\n", entered, left, thrown, int(lit));
    CHECK(entered >= 0);
    CHECK(thrown > entered && left > thrown);
    CHECK(left - entered < 10 * 30);
    CHECK(lit);
    check_no_script_gap(w);
}

// The big jump of Flight, run up from the last vault as a player does: `run`
// ticks of 1/30 s, then the jump. Fall steps are those of the console.
struct BigJump {
    float from = 0, z = 0;
    int state = 0;
    bool dropped = false;  // crouch let go of the ledge and she did not take it again
};

static BigJump big_jump(const char* data, const char* stage, int run, bool push_stops_grab) {
    struct Console {
        explicit Console(bool stops) {
            me_fall_step = 1.f / 60;
            me_edge_push_stops_grab = stops;
        }
        ~Console() {
            me_fall_step = 0.f;
            me_edge_push_stops_grab = true;
        }
    } console(push_stops_grab);
    Sp01VitaSession session;
    flight_at(session, data, stage, "after_intro_flight");
    auto& w = session.story().scene.world;
    auto* pc = w.local_player()->controller();
    const auto tick = [&](int count, uint32_t buttons, uint8_t ly) {
        for (int i = 0; i < count; ++i) {
            PadSample pad{};
            pad.dt = 1.f / 30;
            pad.buttons = buttons;
            pad.ly = ly;
            if (!session.tick_pad(pad)) throw std::runtime_error("game stopped");
        }
    };
    tick(240, 0, 128);  // the opening lock of the checkpoint
    auto* pawn = w.get_object(pc, "Pawn");
    const Rot3 rot{0, 31766, 0};
    w.set_rot(pawn, "Rotation", rot);
    w.set_rot(pawn, "DesiredRotation", rot);
    w.set_rot(pc, "Rotation", rot);
    pawn_set_slide_base(w, pawn, nullptr, {0, 0, 1});
    w.set_bool(pawn, "bJustTeleported", true);
    w.set_vec(pawn, "Location", {10777, 2204, 11296});
    w.set_vec(pawn, "Velocity", {-160, 15, 0});
    w.set_vec(pawn, "Acceleration", {});
    tick(run, 0, 0);
    tick(1, MeL1, 0);
    BigJump result;
    result.from = w.get_vec(pawn, "Location").x;
    tick(7, MeL1, 0);
    const auto state = [&] { return int(w.get_byte(pawn, "MovementState")); };
    for (int i = 0; i < 40 && state() != 3 && state() != 72 && w.get_byte(pawn, "Physics") != 1; ++i)
        tick(1, 0, 0);
    result.state = state();
    result.z = w.get_vec(pawn, "Location").z;
    if (result.state == 3) {
        tick(30, 0, 128);
        tick(2, MeL2, 128);
        for (int i = 0; i < 15 && state() == 3; ++i) tick(1, 0, 128);  // the hands open
        result.dropped = state() != 3;
        for (int i = 0; i < 15; ++i) {
            tick(1, 0, 128);
            if (state() == 3 || state() == 14) result.dropped = false;
        }
        if (w.get_vec(pawn, "Location").z > result.z - 100) result.dropped = false;
    }
    std::printf("    run %d ticks, take-off x %.0f, push %s: move %d at z %.1f, dropped %d\n", run, double(result.from),
                push_stops_grab ? "stops the grab" : "ignored", result.state, double(result.z), result.dropped);
    return result;
}

// The PC game at 60 Hz (tools/pc_oracle, --hz 60) hangs from the parapet at z
// 10532 for the take-offs between x 10060 and 10005, and falls to its death
// from x 9977 to 9928. Stepped at 30 Hz, it only hangs once in that range.
TEST(me_flight_big_jump_grabs_like_a_60hz_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    for (int run : {45, 47}) {  // the PC misses both at 30 Hz
        const auto jump = big_jump(data, stage, run, true);
        CHECK(jump.from > 9990 && jump.from < 10060);
        CHECK_EQ(jump.state, 3);
        CHECK_NEAR(jump.z, 10532.2f, .5f);
    }
    for (int run : {48, 50}) CHECK_EQ(big_jump(data, stage, run, true).state, 72);
}

// Bug 2 of docs/ME_ORIGINAL_BUGS.md, corrected on the console: the first of the
// take-offs that die above holds the parapet, its neighbours are unchanged. The
// last ones still die, by two other rules of the PC game: reach and ledge scan.
TEST(me_flight_big_jump_grabs_after_the_feet_clip_the_edge) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    for (int run : {47, 48}) {
        const auto jump = big_jump(data, stage, run, false);
        CHECK(jump.from > 9960 && jump.from < 10000);
        CHECK_EQ(jump.state, 3);
        CHECK_NEAR(jump.z, 10532.2f, .5f);
        CHECK(jump.dropped);
    }
    CHECK_EQ(big_jump(data, stage, 50, false).state, 72);
    const auto lands = big_jump(data, stage, 51, false);
    CHECK(lands.state != 3 && lands.state != 72);
    CHECK(lands.z > 10600);
}

// Every checkpoint of Flight must live through a minute with its enemies
// while the player does nothing: no stop, no script asking for a native that
// does not exist. The grenade above stopped the game for want of this.
TEST(me_flight_every_checkpoint_lives_a_minute) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    for (const auto& point : campaign::chapter_for_id("SP01b")->checkpoints) try {
        if (point.name == "ChaseFlyby" &&
            !std::filesystem::exists(std::filesystem::path(stage) / "E1" / "zone.levels")) {
            std::printf("    ChaseFlyby skipped (E1 absent)\n");
            continue;
        }
        Sp01VitaSession session;
        flight_at(session, data, stage, point.name);
        CHECK_EQ(session.active_zone_index(), int(point.zone));
        for (int tick = 0; tick < 60 * 30; ++tick) idle_tick(session, tick);
        std::printf("    %s: ok\n", point.name.c_str());
        check_no_script_gap(session.story().scene.world);
    } catch (const std::exception& e) {
        std::printf("    %s: %s\n", point.name.c_str(), e.what());
        CHECK(false);
    }
}

// The story streams its zones in while the previous ones are still there, so
// the levels around an arrival are never the ones it was cooked with. A
// checkpoint loads a complete zone and does not show that.
TEST(me_flight_story_streams_each_zone_from_the_one_before) {
    const char* data = std::getenv("ME_SP01_DATA");
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) { amrtest::skip("set ME_FLIGHT_STAGE for the live zone route"); return; }
    if (!data) throw std::runtime_error("ME_FLIGHT_STAGE requires ME_SP01_DATA");
    std::string at;
    for (bool missed : {false, true}) try {
        at = "after_intro_flight";
        Sp01VitaSession session;
        flight_at(session, data, stage, at);
        auto& story = session.story();
        auto& w = story.scene.world;
        std::vector<int> swaps;
        auto settle = [&](int ticks) {
            for (int i = 0; i < ticks; ++i) {
                if (session.pending_zone_swap()) {
                    swaps.push_back(session.target_zone_index());
                    std::printf("    %s swap E%d to E%d\n", at.c_str(), session.active_zone_index(), swaps.back());
                    take_zone_swap(session, at);
                }
                idle_tick(session, i);
            }
        };
        if (std::getenv("AMR_TRACE_ARRIVALS")) {
            std::printf("after intro f%d\n", w.frame());
            story.set_action_observer([&](Object* node, int pin) { amrtest::trace_action(w, node, pin); });
        }
        // Persistent volumes and the elevator event, docs/ME_SP01.md.
        const struct { int volume; const char* event; const char* visible; const char* gone; int zone; } steps[] = {
            {0, "Office_Checkpoint_Event", "Escape_Off-R1_Spt", "Escape_Off_CS", 3},
            {2210, nullptr, "Escape_R1", "Escape_Off", 4},
            {2284, nullptr, "Escape_Off-R1_Spt", nullptr, 4},
            {2214, nullptr, "Escape_R1-R2_Slc", "Escape_Off-R1_Spt", 6},
            {0, "Avenue_Stream_Event", "Escape_St1", "Escape_R1", 7},
            {2216, nullptr, "Escape_Plaza", "Escape_St1", 8},
        };
        settle(30);
        press_intro_lift_button(session);
        settle(360);
        CHECK_EQ(session.active_zone_index(), 2);
        CHECK(story.active_checkpoint() == "Office");
        for (const auto& step : steps) {
            if (missed && step.volume == 2284) continue;
            at = step.event ? step.event : "volume " + std::to_string(step.volume);
            if (std::getenv("AMR_TRACE_ARRIVALS")) std::printf("input f%d %s\n", w.frame(), at.c_str());
            auto* pawn = w.get_object(w.local_player()->controller(), "Pawn");
            if (step.volume == 2210)
                w.set_vec(pawn, "Location", w.get_vec(w.linker().resolve(w.world_info()->package, 2068), "Location"));
            if (step.event) CHECK(w.kismet()->send_remote(names().make(step.event), pawn));
            else w.kismet()->notify_touch(
                w.linker().resolve(w.world_info()->package, step.volume), pawn, true);
            settle(step.zone < 4 ? 30 : 300);
            std::printf("    %s: %zu levels\n", at.c_str(), story.streaming->loaded_levels().size());
            CHECK(story.streaming->level_visible(step.visible));
            if (step.gone) CHECK(story.streaming->level_loaded(step.gone) == (missed && step.volume == 2214));
            std::printf("    missed=%d active=E%d expected=E%d connector=%d music=%d\n",
                        missed, session.active_zone_index(), step.zone,
                        story.streaming->level_visible("Escape_Off-R1_Spt"),
                        story.streaming->level_loaded("Edge_SL01_Mus"));
            CHECK_EQ(session.active_zone_index(), step.zone);
        }
        CHECK((swaps == std::vector<int>{2,3,4,6,7,8}));
        amrtest::trace_arrivals(story);
        CHECK(!story.streaming->stats().failed);
        check_no_script_gap(w);
    } catch (const std::exception& e) {
        std::printf("    %s: %s\n", at.c_str(), e.what());
        CHECK(false);
    }
}

namespace {

// The lift at the end of the rooftops of Flight, Escape_R1-St1_Spt. The poses
// and ticks are those of the PC tapes of docs/engine/rule-script-level-reload.md.
struct FlightLift {
    Sp01VitaSession& session;
    World& w = session.story().scene.world;
    Object* pc = w.local_player()->controller();
    int now = 0;

    Object* pawn() const { return w.get_object(pc, "Pawn"); }
    int move() const { return w.get_byte(pawn(), "MovementState"); }
    void ticks(int count, uint32_t buttons = 0, bool forward = false) {
        for (int i = 0; i < count; ++i, ++now) {
            take_zone_swap(session, "lift");
            PadSample pad{};
            pad.dt = 1.f / 30;
            pad.buttons = buttons;
            if (forward) pad.ly = 0;
            if (session.tick_pad(pad)) continue;
            PlayerCameraPOV view;
            std::string why;
            session.player_view(view, why);
            throw std::runtime_error("game stopped at tick " + std::to_string(now) + ": " + why);
        }
    }
    void put(Vec3 at, int yaw) {
        auto* p = pawn();
        const Rot3 rot{0, yaw, 0};
        w.set_rot(p, "Rotation", rot);
        w.set_rot(p, "DesiredRotation", rot);
        w.set_rot(pc, "Rotation", rot);
        pawn_set_slide_base(w, p, nullptr, {0, 0, 1});
        w.set_bool(p, "bJustTeleported", true);
        w.set_vec(p, "Location", at);
        w.set_vec(p, "Velocity", {});
        w.set_vec(p, "Acceleration", {});
    }
    std::vector<Object*> policemen() const {
        std::vector<Object*> out;
        for (auto* a : w.actors())
            if (w.is_live(a) && a->cls->name == names().make("TdBotPawn_Assault")) out.push_back(a);
        return out;
    }
    Object* named(const std::string& path) const {
        for (auto* a : w.actors())
            if (w.is_live(a) && a->path() == path) return a;
        throw std::runtime_error("missing " + path);
    }
    float door() const {
        return w.get_vec(named("Escape_R1-St1_Spt.TheWorld.PersistentLevel.InterpActor_2"), "Location").x;
    }
    int fired(const std::string& path) const {
        for (auto* e : w.kismet()->events())
            if (e && e->path() == path) return apt::property(e, "TriggerCount").as<int32_t>(PropKind::Int);
        throw std::runtime_error("missing " + path);
    }
    // Through the last door: the trigger calls the squad, the lift opens.
    void corridor() {
        put({8442, 43690, 3350}, 16384);
        ticks(40, 0, true);
        ticks(90);
    }
    void enter() {
        put({8450, 48200, 3350}, 16384);
        ticks(5);
        put({8505, 48512, 3350}, 0);
        ticks(5);
    }
    void die() {
        auto* victim = pawn();
        CHECK(w.event(victim, "Suicide"));
        ticks(200);
        CHECK(pawn() && pawn() != victim && w.is_live(pawn()));
    }
};

const char* const kLiftTouch = "Escape_R1_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqEvent_TdTouch_24";
const char* const kLiftRemote = "Escape_R1-R2_Slc.TheWorld.PersistentLevel.Main_Sequence.SeqEvent_RemoteEvent_11";
const char* const kLiftButton = "Escape_R1-St1_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqEvent_TdUsed_0";

// One Flight session at the last checkpoint before the lift, or a skip.
template <class Run>
void at_flight_lift(Run run) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    FlightLift lift{session};
    lift.ticks(60);
    run(lift);
    check_no_script_gap(lift.w);
}

}  // namespace

// The squad of the lift comes from one-shot events. The PC loads the script
// levels again after a death, so it comes back each time the player does.
TEST(me_flight_lift_squad_comes_back_after_a_death) {
    at_flight_lift([](FlightLift& lift) {
        // What the renderer keeps from frame to frame must follow the new objects.
        auto& session = lift.session;
        std::vector<SceneBinding> bindings;
        std::string why;
        if (!load_scene_bindings(session.zone_scene_path(session.target_zone_index()), &bindings, &why) ||
            !session.load_characters(why)) throw std::runtime_error(why);
        SceneBindingPlan plan(bindings);
        const auto draw = [&] {
            session.sync_bindings(plan);
            CHECK(session.bindings_complete());
            if (!session.capture_characters(why)) throw std::runtime_error(why);
        };
        for (int life = 0; life < 3; ++life) {
            draw();
            CHECK(lift.policemen().empty());
            CHECK_NEAR(lift.door(), 8448.f, .5f);
            CHECK_EQ(lift.fired(kLiftTouch), 0);
            CHECK_EQ(lift.fired(kLiftRemote), 0);  // its level is not loaded again, script resets it
            lift.corridor();
            std::printf("    life %d: %zu policemen, door at %.1f\n", life, lift.policemen().size(), double(lift.door()));
            CHECK_EQ(lift.policemen().size(), 3u);
            CHECK_NEAR(lift.door(), 8372.f, .5f);
            CHECK_EQ(lift.fired(kLiftTouch), 1);
            CHECK_EQ(lift.fired(kLiftRemote), 1);
            draw();
            lift.die();
        }
    });
}

// The player presses the button and dies in the lift. Its event is one-shot
// too: without the reload the chapter could not go on.
TEST(me_flight_lift_button_works_after_a_death_and_leads_to_the_plaza) {
    at_flight_lift([](FlightLift& lift) {
        auto& streaming = *lift.session.story().streaming;
        for (int life = 0; life < 2; ++life) {
            lift.corridor();
            lift.enter();
            CHECK_EQ(lift.fired(kLiftButton), 0);
            lift.ticks(3, MeCross);
            lift.ticks(2);
            std::printf("    life %d: move %d\n", life, lift.move());
            CHECK_EQ(lift.move(), 39);
            float widest = lift.door();
            for (int i = 0; i < 100; ++i) {
                lift.ticks(1);
                widest = std::min(widest, lift.door());
            }
            CHECK_EQ(lift.fired(kLiftButton), 1);
            // Matinee plays the opening backwards, from where it ended.
            std::printf("    life %d: door from %.1f to %.1f\n", life, double(widest), double(lift.door()));
            CHECK(widest > 8371.5f);
            CHECK_NEAR(lift.door(), 8448.f, .5f);
            if (!life) lift.die();
        }
        int arrived = -1;
        for (int i = 0; i < 60 * 30 && arrived < 0; ++i) {
            lift.ticks(1);
            if (streaming.level_visible("Escape_St1") && !streaming.level_loaded("Escape_R1")) arrived = i;
        }
        const auto at = lift.w.get_vec(lift.pawn(), "Location");
        std::printf("    Avenue after %d ticks, player at %.0f %.0f %.0f\n", arrived, double(at.x), double(at.y),
                    double(at.z));
        CHECK(arrived >= 0);
        CHECK(at.z > 3800.f);  // from 3325: the lift takes the player up
        lift.w.kismet()->notify_touch(lift.w.linker().resolve(lift.w.world_info()->package, 2216), lift.pawn(), true);
        lift.ticks(300);
        CHECK(streaming.level_visible("Escape_Plaza") && !streaming.level_loaded("Escape_St1"));
        CHECK(!streaming.stats().failed);
    });
}

// A policeman stands between the player and the button. The movement trace
// of the PC does not carry the Pawns flag, so it does not see him.
TEST(me_flight_lift_button_works_with_a_policeman_at_it) {
    at_flight_lift([](FlightLift& lift) {
        lift.corridor();
        lift.enter();
        lift.ticks(3, MeCross);
        const auto squad = lift.policemen();
        CHECK(!squad.empty());
        if (squad.empty()) return;
        lift.w.set_vec(squad.front(), "Location", {8532, 48491, 3325.15f});
        lift.w.set_vec(squad.front(), "Velocity", {});
        lift.ticks(4);
        CHECK_EQ(lift.move(), 39);
        CHECK_EQ(lift.fired(kLiftButton), 1);
    });
}

// The first wave of the Plaza: where and when each policeman appears. GOG
// 41238 at a fixed 1/30 s, recorded frame by frame from 01bPlaza_Tunnels.
// A bot is created hidden and stands still for eleven ticks of setup. Only
// then does it join the game and start the delay of the next one. A new map
// starts at the first spawn point, a respawn at the second: the script reset
// of the factory writes 0 in LastSpawnIdx, and the authored value is -1.
TEST(me_flight_plaza_first_wave_spawns_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    const std::string root = "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.";
    struct Squad {
        const char* factory;
        Vec3 points[3];
    };
    const Squad squads[] = {
        {"SeqAct_TdActorFactory_4", {{4884.82f, 63343.12f, 925}, {4475, 63451, 925}, {4872, 63588, 925}}},
        {"SeqAct_TdActorFactory_5", {{13518.49f, 64142.86f, 525}, {13634.35f, 64550.48f, 525},
                                     {13763.57f, 64150.88f, 525}}},
    };
    auto number = [](Object* o, const char* key) { return apt::property(o, key).as<int32_t>(PropKind::Int); };
    for (int life = 0; life < 2; ++life) {
        game.ticks(5);
        for (const auto& squad : squads) {
            Object* op = nullptr;
            for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
                     w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
                if (o->path() == root + squad.factory) op = o;
            if (!op) throw std::runtime_error(squad.factory);
            CHECK_EQ(number(op, "LastSpawnIdx"), life - 1);
            std::set<Object*> known;
            for (auto* bot : game.policemen()) known.insert(bot);
            Object* bot = nullptr;
            int created = 0, first = 0, wave = 0;
            CHECK(w.kismet()->activate_input(op, 0));
            for (int tick = 0; tick < 100 && wave < 3; ++tick) {
                game.ticks(1);
                for (auto* a : game.policemen()) {
                    if (!known.insert(a).second) continue;
                    CHECK(!bot);
                    bot = a;
                    created = tick;
                    if (!wave) first = tick;
                }
                if (!bot) continue;
                const auto at = w.get_vec(bot, "Location");
                const auto& want = squad.points[(wave + life) % 3];
                const bool ready = number(op, "SpawnedCount") > wave;
                if (tick == created) {
                    std::printf("    life %d %s bot %d tick %d at %.2f %.2f %.2f\n", life, squad.factory, wave,
                                tick - first, double(at.x), double(at.y), double(at.z));
                    CHECK_EQ(tick - first, 28 * wave);
                }
                if (!ready || tick == created) {
                    CHECK_NEAR(at.x, want.x, .02f);
                    CHECK_NEAR(at.y, want.y, .02f);
                    CHECK_NEAR(at.z, want.z, .02f);
                }
                CHECK_EQ(w.get_bool(bot, "bHidden"), !ready);
                if (!ready) continue;
                CHECK_EQ(tick - created, 11);
                CHECK_EQ(number(op, "LastSpawnIdx"), (wave + life) % 3);
                CHECK_EQ(number(bot, "SetupTemplateCount"), 5);
                bot = nullptr;
                ++wave;
            }
            CHECK_EQ(wave, 3);
        }
        if (!life) game.die();
    }
    check_no_script_gap(w);
}

// A policeman of the Plaza keeps the distance of his weapon, as in the PC
// recording: 3000 units, 400 more while he advances.
TEST(me_flight_plaza_policemen_keep_the_distance_of_their_weapon) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    Object* op = nullptr;
    for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
             w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
        if (o->path() == "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_4") op = o;
    if (!op) throw std::runtime_error("first squad");
    CHECK(w.kismet()->activate_input(op, 0));
    std::set<float> seen;
    for (int tick = 0; tick < 150; ++tick) {
        game.ticks(1);
        for (auto* bot : game.policemen()) {
            auto* ai = w.get_object(bot, "Controller");
            if (!ai || !w.get_object(bot, "MyWeapon") || !w.get_object(ai, "Enemy")) continue;
            const float kept = w.get_float(ai, "fPreferredCombatDistance");
            if (kept > 0) seen.insert(kept);
        }
    }
    for (float kept : seen) std::printf("    keeps %.0f\n", double(kept));
    CHECK(seen.count(3000.f) && seen.count(3400.f));
    check_no_script_gap(w);
}

// The two halves of the Plaza are two streamed parts. A path from one to the
// other is cooked with an empty end and the identifier of its node.
TEST(me_flight_plaza_paths_join_the_streamed_parts) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    using Id = std::array<uint32_t, 4>;
    auto id_of = [](const apt::Value& v) {
        Id id{};
        const char* part[] = {"A", "B", "C", "D"};
        for (int i = 0; i < 4; ++i) id[i] = uint32_t(v.field(part[i]).as<int32_t>(PropKind::Int));
        return id;
    };
    struct Count { int joined = 0, open = 0, wrong = 0; };
    auto count = [&] {
        std::map<Id, Object*> nodes;
        std::vector<Object*> list;
        for (auto* n = w.get_object(w.world_info(), "NavigationPointList"); n; n = w.get_object(n, "nextNavigationPoint")) {
            list.push_back(n);
            const auto id = id_of(apt::property(n, "NavGuid"));
            if (id != Id{}) nodes[id] = n;
        }
        Count c;
        for (auto* n : list) {
            auto paths = apt::property(n, "PathList");
            for (int i = 0; i < paths.array().num; ++i) {
                auto end = apt::property(paths.element(i).object(), "End");
                const auto id = id_of(end.field("Guid"));
                if (id == Id{}) continue;
                auto* to = end.field("Nav").object();
                const auto known = nodes.find(id);
                if (to) ++c.joined;
                else if (known != nodes.end()) ++c.open;
                if (to && (known == nodes.end() || known->second != to)) ++c.wrong;
            }
        }
        return c;
    };
    auto node = [&](const char* path) {
        for (auto* a : w.actors()) if (a && w.is_live(a) && a->path() == path) return a;
        throw std::runtime_error(path);
    };
    auto leads_to = [&](Object* from, Object* to) {
        auto paths = apt::property(from, "PathList");
        for (int i = 0; i < paths.array().num; ++i)
            if (apt::property(paths.element(i).object(), "End").field("Nav").object() == to) return true;
        return false;
    };
    auto* west = node("Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.PathNode_245");
    auto* east = node("Escape_Plaza_Spt.TheWorld.PersistentLevel.PathNode_243");
    const auto start = count();
    std::printf("    %d paths join two parts, %d open\n", start.joined, start.open);
    CHECK(start.joined > 0);
    CHECK_EQ(start.open, 0);
    CHECK_EQ(start.wrong, 0);
    CHECK(leads_to(west, east) && leads_to(east, west));

    // A policeman on his way when the other half goes: his route ends, and
    // the paths open again until it is back.
    Object* op = nullptr;
    for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
             w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
        if (o->path() == "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_4") op = o;
    if (!op) throw std::runtime_error("first squad");
    CHECK(w.kismet()->activate_input(op, 0));
    game.ticks(30);
    const auto squad = game.policemen();
    CHECK(!squad.empty());
    if (squad.empty()) return;
    auto* bot = squad.front();
    auto* ai = w.get_object(bot, "Controller");
    auto& route = *reinterpret_cast<ScriptArray*>(ai->props + w.prop_of(ai, "RouteCache")->offset);
    array_resize(route, 2, sizeof(Object*));
    static_cast<Object**>(route.data)[0] = west;
    static_cast<Object**>(route.data)[1] = east;
    w.set_object(ai, "MoveTarget", east);
    std::unordered_set<Object*> gone;
    std::vector<Object*> actors;
    for (auto* a : w.actors()) if (a && a->outer == east->outer) { gone.insert(a); actors.push_back(a); }
    me_unlink_navigation(w, gone);
    CHECK_EQ(apt::property(ai, "RouteCache").array().num, 0);
    CHECK(!w.get_object(ai, "MoveTarget"));
    CHECK(!leads_to(west, east));
    CHECK_EQ(count().wrong, 0);
    me_link_navigation(w, east->outer, actors);
    CHECK(leads_to(west, east) && leads_to(east, west));
    CHECK_EQ(count().joined, start.joined);
    CHECK_EQ(count().open, 0);
}

// The end of the solar roofs, played by hand on the PC: the player passes the
// lift hall by its side room, over two fences, while its three policemen run
// back to the door he came in by. He repeats that way here, to the half second.
TEST(me_flight_lift_policemen_run_to_the_door_the_player_came_by) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    struct Step { int x, y, z, yaw; };
    // From 1.5 s before the policemen appear, one step each half second.
    static const Step way[] = {
        {8549, 43303, 3325, 21178}, {8474, 43550, 3325, 18445}, {8440, 43700, 3325, 15345}, {8396, 43922, 3325, 13928},
        {8395, 44191, 3325, 15062}, {8426, 44478, 3325, 15790}, {8431, 44778, 3325, 16911}, {8368, 45077, 3325, 22419},
        {8128, 45259, 3325, 27978}, {7862, 45417, 3325, 23340}, {7777, 45582, 3416, 19112}, {7749, 45690, 3477, 20843},
        {7678, 45877, 3325, 23049}, {7561, 46079, 3325, 19782}, {7506, 46345, 3325, 17868}, {7475, 46634, 3325, 16347},
        {7507, 46931, 3325, 14300}, {7581, 47232, 3325, 13338}, {7681, 47537, 3335, 13000}, {7768, 47799, 3442, 13052},
        {7817, 47945, 3447, 5264}, {7943, 48061, 3325, 122}, {8155, 48113, 3325, -13030}, {8303, 48245, 3325, -13684},
        {8414, 48315, 3325, -13684}, {8455, 48460, 3325, 12565}, {8523, 48518, 3325, -296}, {8518, 48512, 3325, 0}};
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    auto walk = [&](float seconds) {
        const float at = std::clamp((seconds + 1.5f) * 2.f, 0.f, float(std::size(way) - 1));
        const auto &a = way[size_t(at)], &b = way[std::min(size_t(at) + 1, std::size(way) - 1)];
        const float k = at - std::floor(at);
        const int turn = int16_t(uint16_t(b.yaw - a.yaw));
        auto* p = game.pawn();
        const Vec3 to{a.x + k*(b.x - a.x), a.y + k*(b.y - a.y), a.z + k*(b.z - a.z)};
        game.put(to, a.yaw + int(k*turn));
        w.set_vec(p, "Velocity", {2.f*(b.x - a.x), 2.f*(b.y - a.y), 0.f});
    };
    std::vector<Object*> squad;
    int tick = 0;
    for (; tick < 90 && squad.empty(); ++tick) {
        walk(std::min(-1.5f + tick/30.f, 0.f));
        game.ticks(1);
        for (auto* bot : game.policemen())
            if (const auto at = w.get_vec(bot, "Location"); at.y > 48300.f && at.y < 48700.f) squad.push_back(bot);
    }
    std::printf("    %zu policemen after %d ticks\n", squad.size(), tick);
    CHECK_EQ(squad.size(), 3u);
    if (squad.size() != 3) return;
    // Their places on the PC 7 and 8 s after they appear: 500 units/s, all three.
    static const float seen[2][3] = {{46439.f, 46601.f, 47322.f}, {45939.f, 46101.f, 46822.f}};
    float last[3] = {1e9f, 1e9f, 1e9f}, back = 0.f;
    for (int i = 1; i <= 15*30; ++i) {
        walk(i/30.f);
        game.ticks(1);
        const int second = i%30 ? 0 : i/30;
        if (second) std::printf("    %2d s", second);
        for (int n = 0; n < 3; ++n) {
            const auto at = w.get_vec(squad[n], "Location"), v = w.get_vec(squad[n], "Velocity");
            const float speed = std::hypot(v.x, v.y);
            if (i >= 7*30 && i <= 9*30) {
                back = std::max(back, at.y - last[n]);
                last[n] = std::min(last[n], at.y);
            }
            if (!second) continue;
            // They turn, then a clip starts them: 0 to 41 units/s on the PC.
            if (second == 1) CHECK(speed < 60.f);
            std::printf(" | %6.0f %6.0f v%3.0f m%d", double(at.x), double(at.y), double(speed),
                        int(w.get_byte(squad[n], "MovementState")));
            if (second == 7 || second == 8) {
                CHECK_NEAR(at.y, seen[second - 7][n], 400.f);
                CHECK_NEAR(speed, 500.f, 1.f);
            }
            // On the PC they wait at 45,265 to 45,680, near the door.
            if (second == 15) CHECK(at.y < 46000.f);
        }
        if (second) std::printf("\n");
    }
    CHECK(back < 1.f);  // nobody turns back on his way
    check_no_script_gap(w);
}

// The player runs straight at the lift. A burst starts wide of him and closes in
// on him: on the PC (five recordings, 30 Hz) the first bullet hurts 123 to 148
// ticks after the policemen appear, the second one 3 to 6 ticks later, 17 points
// each, and he is dead after 228 to 273. A blow takes 25.
TEST(me_flight_lift_policemen_shoot_the_player_down) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    game.put({8442, 43690, 3350}, 16384);  // past the door he barges
    game.ticks(30);
    auto health = [&] { return apt::property(game.pawn(), "Health").as<int32_t>(PropKind::Int); };
    bool seen = false;
    for (int i = 0; i < 120 && !seen; ++i) {
        game.ticks(1, 0, true);
        for (auto* bot : game.policemen())
            if (const auto at = w.get_vec(bot, "Location"); at.y > 48300.f && at.y < 48700.f) seen = true;
    }
    const auto start = w.get_vec(game.pawn(), "Location");
    std::printf("    seen %d, player at %.0f %.0f %.0f\n", int(seen), double(start.x), double(start.y), double(start.z));
    CHECK(seen);
    std::vector<int> bullets;
    int before = health(), dead = 0;
    for (int i = 1; i <= 300 && !dead; ++i) {
        game.ticks(1, 0, true);
        const int now = health(), lost = before - now;
        if (lost > 0) {
            std::printf("    +%d: %d points, player at %.0f\n", i, lost, double(w.get_vec(game.pawn(), "Location").y));
            if (lost % 25) bullets.push_back(i);
        }
        if (now <= 0) dead = i;
        before = now;
    }
    CHECK(bullets.size() >= 3);
    if (bullets.size() < 3) return;
    CHECK(bullets[0] >= 98 && bullets[0] <= 173);  // the PC, 25 ticks wider on each side
    CHECK(bullets[1] - bullets[0] <= 6);
    CHECK(dead >= 160 && dead <= 298);
    check_no_script_gap(w);
}

// PC 00C10830: a spawned pawn knows its volume before anything else happens to
// it. Possess reads there whether the policeman has to keep moving.
TEST(me_flight_lift_spawned_policeman_knows_his_volume_at_once) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    game.put({8442, 43690, 3350}, 16384);
    game.ticks(30);
    Object* bot = nullptr;
    for (int i = 0; i < 120 && !bot; ++i) {
        game.ticks(1, 0, true);
        for (auto* one : game.policemen())
            if (const auto at = w.get_vec(one, "Location"); at.y > 48300.f && at.y < 48700.f) bot = one;
    }
    CHECK(bot != nullptr);
    if (!bot) return;
    game.ticks(2);
    auto* volume = w.get_object(bot, "PhysicsVolume");
    CHECK(volume != nullptr);
    std::string why;
    auto* fresh = w.spawn(bot->cls, nullptr, Name{}, w.get_vec(bot, "Location"), Rot3{}, nullptr, &why);
    if (!fresh) throw std::runtime_error("no pawn: " + why);
    CHECK(w.get_object(fresh, "PhysicsVolume") == volume);
    std::printf("    %s\n", volume ? volume->path().c_str() : "-");
}

// A policeman does not leave at full speed: a clip carries him for its first
// second (move 43) and brings him to a stop (move 41). Ticks and places of the
// first two policemen of the Plaza on the PC, seed 1, 30 Hz.
TEST(me_flight_plaza_policemen_start_and_stop_as_on_the_pc) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    Object* op = nullptr;
    for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
             w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
        if (o->path() == "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_4") op = o;
    if (!op) throw std::runtime_error("first squad");
    CHECK(w.kismet()->activate_input(op, 0));
    struct Change { int tick, move; Vec3 at; };
    std::vector<Object*> squad;
    std::vector<std::vector<Change>> seen;
    for (int tick = 0; tick < 220; ++tick) {
        game.ticks(1);
        for (auto* bot : game.policemen())
            if (std::find(squad.begin(), squad.end(), bot) == squad.end()) { squad.push_back(bot); seen.emplace_back(); }
        for (size_t n = 0; n < squad.size(); ++n) {
            const int move = w.get_byte(squad[n], "MovementState");
            if (seen[n].empty() || seen[n].back().move != move)
                seen[n].push_back({tick, move, w.get_vec(squad[n], "Location")});
        }
    }
    for (size_t n = 0; n < seen.size(); ++n) {
        std::printf("    %zu:", n);
        for (const auto& c : seen[n]) std::printf(" %d m%d (%.2f %.2f)", c.tick, c.move, double(c.at.x), double(c.at.y));
        std::printf("\n");
    }
    struct Seen { size_t bot, change; int tick, move; float x, y, near; int late; float side = 0; };
    static const Seen pc[] = {
        {0, 1, 12, 43, 4884.82f, 63343.12f, .1f, 0}, {0, 2, 43, 1, 5018.56f, 63348.56f, .1f, 0},
        {1, 1, 40, 43, 4475.00f, 63451.00f, .1f, 0}, {1, 2, 71, 1, 4575.59f, 63539.30f, .1f, 0},
        {2, 1, 68, 43, 4872.00f, 63588.00f, .1f, 0}, {2, 2, 99, 1, 5005.71f, 63581.98f, .1f, 0},
        // The stop begins when the clip can end on the goal. Nobody draws him
        // here nor in the recording: he stands one tick, then the clip carries
        // him towards the player, who is 150 units further left on the PC.
        {0, 3, 95, 41, 5884.97f, 63359.55f, 1.f, 0}, {0, 4, 126, 1, 6009.82f, 63361.69f, 1.f, 0, 6.f},
        // The second one meets the third on the stairs and passes beside him
        // without losing a tick (01239730).
        {1, 4, 186, 1, 6004.10f, 63559.41f, 1.f, 0}};
    for (const auto& c : pc) {
        const bool there = c.bot < seen.size() && c.change < seen[c.bot].size();
        CHECK(there);
        if (!there) continue;
        const auto& got = seen[c.bot][c.change];
        CHECK_EQ(got.move, c.move);
        CHECK(std::abs(got.tick - c.tick) <= c.late);
        CHECK_NEAR(got.at.x, c.x, c.near);
        CHECK_NEAR(got.at.y, c.y, c.near + c.side);
    }
    // The third one must stop at the top of the stairs. The clip would end
    // over the drop, so he freezes where he is (TdMove_BotStop.WillFallDown).
    if (squad.size() > 2) {
        CHECK_EQ(seen[2].size(), 3u);
        const auto at = w.get_vec(squad[2], "Location");
        CHECK_NEAR(at.x, 5735.07f, .1f);
        CHECK_NEAR(at.y, 63527.63f, .1f);
        CHECK_EQ(int(w.get_byte(squad[2], "MovementState")), 1);
    }
    check_no_script_gap(w);
}

// The blow of a policeman throws the player (move 35). They fall for a tick with
// the speed they had, then a clip carries them: forward when it comes from
// behind, backward and for .8 s when it comes from the front. Two blows of the
// PC recordings of the Plaza, 30 Hz.
TEST(me_flight_plaza_blow_throws_the_player) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    struct Place { int tick; float x, y; };
    struct Blow { Vec3 at, speed; int yaw; Vec3 bot; int bot_yaw; Place path[5]; int ticks; };
    static const Blow pc[] = {
        {{11341.77f, 66371.66f, 349.15f}, {-18.f, -23.f, 0.f}, 27193, {11318.f, 66236.f, 349.15f}, 14647,
         {{1, 11341.15f, 66370.90f}, {4, 11304.75f, 66392.45f}, {8, 11252.43f, 66423.41f}, {11, 11193.75f, 66458.16f}, {14, 11166.67f, 66513.77f}}, 29},
        {{11333.02f, 66376.05f, 349.15f}, {304.f, -247.f, 0.f}, -21946, {11321.f, 66249.f, 349.15f}, 17318,
         {{1, 11343.17f, 66367.82f}, {4, 11378.02f, 66426.84f}, {11, 11433.40f, 66520.61f}, {23, 11498.16f, 66630.28f}, {24, 11501.33f, 66635.65f}}, 23}};
    for (const auto& blow : pc) {
        Sp01VitaSession session;
        flight_at(session, data, stage, "01bPlaza_Tunnels");
        FlightLift game{session};
        auto& w = game.w;
        game.ticks(5);
        Object* op = nullptr;
        for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
                 w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
            if (o->path() == "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_4") op = o;
        if (!op) throw std::runtime_error("first squad");
        CHECK(w.kismet()->activate_input(op, 0));
        game.ticks(20);
        const auto squad = game.policemen();
        if (squad.empty()) throw std::runtime_error("no policeman");
        auto* bot = squad.front();
        const auto home = w.get_vec(bot, "Location");
        const auto move = w.get_byte(bot, "MovementState");
        game.put(blow.at, blow.yaw);
        game.ticks(5);
        game.put(blow.at, blow.yaw);
        w.set_vec(game.pawn(), "Velocity", blow.speed);
        // He strikes from his melee move, which decides how far the player goes.
        w.set_vec(bot, "Location", blow.bot);
        w.set_rot(bot, "Rotation", {0, blow.bot_yaw, 0});
        w.set_byte(bot, "MovementState", 84);
        w.set_object(w.get_object(bot, "myController"), "Enemy", game.pawn());
        CHECK(w.event(apt::property(bot, "Moves").element(84).object(), "TriggerHitPlayer"));
        CHECK_EQ(game.move(), 35);
        w.set_byte(bot, "MovementState", move);
        w.set_vec(bot, "Location", home);
        int stumbles = 0;
        for (int i = 1; i <= blow.ticks + 4; ++i) {
            game.ticks(1);
            const auto at = w.get_vec(game.pawn(), "Location");
            if (game.move() == 35) ++stumbles;
            std::printf("    +%d: move %d physics %d at %.2f %.2f %.2f\n", i, game.move(),
                        int(w.get_byte(game.pawn(), "Physics")), double(at.x), double(at.y), double(at.z));
            for (const auto& place : blow.path)
                if (place.tick == i) {
                    CHECK_NEAR(at.x, place.x, .2f);
                    CHECK_NEAR(at.y, place.y, .2f);
                }
        }
        CHECK_EQ(stumbles, blow.ticks);
        check_no_script_gap(w);
    }
}

// A clip that comes back plays from its start, and a stride cycle from the
// phase the move gives (TdAnimNodeSequence.OnBecomeRelevant). Read on the
// first squad of the Plaza, who start, run, stop and turn.
TEST(me_flight_policemen_clips_restart_when_they_come_back) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    Object* op = nullptr;
    for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
             w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
        if (o->path() == "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_4") op = o;
    if (!op) throw std::runtime_error("first squad");
    CHECK(w.kismet()->activate_input(op, 0));
    std::map<Object*, bool> before;
    int plain = 0, stride = 0, late = 0, out_of_phase = 0;
    for (int tick = 0; tick < 220; ++tick) {
        game.ticks(1);
        for (auto* bot : game.policemen()) {
            auto* tree = animtree_runtime(w, w.get_object(bot, "Mesh"));
            if (!tree) continue;
            for (auto* node : animtree_nodes(*tree)) {
                if (!node || !node->props || !apt::is_a(node, "TdAnimNodeSequence")) continue;
                const bool now = w.get_bool(node, "bRelevant");
                const auto old = before.find(node);
                const bool back = now && old != before.end() && !old->second;
                before[node] = now;
                auto* clip = w.get_object(node, "AnimSeq");
                if (!back || !clip || !w.get_bool(node, "bResetOnBecomeRelevant")) continue;
                const float length = w.get_float(clip, "SequenceLength"), rate = w.get_float(node, "Rate");
                const float at = w.get_float(node, "CurrentTime");
                if (!w.get_bool(node, "bSynchronize") || w.get_name(node, "SynchGroupName") == Name{}) {
                    if (rate <= 0.f) continue;
                    ++plain;
                    // At most the tick in which it came back has been played.
                    late += at > w.get_float(node, "NormalizedStartPosition") * length + 2.f / 30.f * std::max(rate, 1.f) + .001f;
                } else if (const float phase = w.get_float(bot, "OverrideSynchPosOffset"); phase != -1.f) {
                    ++stride;
                    const float gap = std::remainder(at - phase * length, length);
                    out_of_phase += std::fabs(gap) > 2.f / 30.f * std::max(rate, 1.f) + .001f;
                }
            }
        }
    }
    std::printf("    %d clips and %d strides came back: %d not from the start, %d out of phase\n", plain, stride, late, out_of_phase);
    CHECK(plain > 10);
    CHECK(stride > 2);
    CHECK_EQ(late, 0);
    CHECK_EQ(out_of_phase, 0);
    check_no_script_gap(w);
}

// While a clip turns the legs of a policeman away from his body, his hips stand
// where the legs are (01233B30, 00D053D0). Without it they jump at both ends of
// the clip that starts or stops a run.
TEST(me_flight_plaza_policemen_hips_follow_their_legs) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "01bPlaza_Tunnels");
    FlightLift game{session};
    auto& w = game.w;
    game.ticks(5);
    Object* op = nullptr;
    for (auto* o : w.kismet()->find_seq_objects_by_class(w.kismet()->game_sequence(w.world_info()),
             w.linker().find_class("TdGame.SeqAct_TdActorFactory"), true))
        if (o->path() == "Escape_St1-Plaza_Spt.TheWorld.PersistentLevel.Main_Sequence.SeqAct_TdActorFactory_4") op = o;
    if (!op) throw std::runtime_error("first squad");
    CHECK(w.kismet()->activate_input(op, 0));
    int turned = 0, wrong = 0, left_on = 0;
    float widest = 0;
    for (int tick = 0; tick < 220; ++tick) {
        game.ticks(1);
        for (auto* bot : game.policemen()) {
            auto* tree = animtree_runtime(w, w.get_object(bot, "Mesh"));
            if (!tree) continue;
            const bool on = w.get_bool(bot, "bUseLegRotationHack2");
            const auto yaw = w.get_rot(bot, "Rotation").yaw;
            const int leg = int16_t(apt::property(bot, "LegRotation").as<int32_t>(PropKind::Int) - yaw);
            if (!w.get_bool(bot, "bUseLegRotation")) CHECK_EQ(leg, 0);
            auto slot = apt::property(w.get_object(bot, "CustomFullBodyNode3p"), "Children");
            for (int i = 1; i < slot.array().num; ++i) {
                auto* clip = slot.element(i).field("Anim").object();
                if (!clip || i != apt::property(w.get_object(bot, "CustomFullBodyNode3p"), "CustomChildIndex").as<int32_t>(PropKind::Int)) continue;
                if (!on) {
                    left_on += w.get_bool(clip, "bUseLegRotationHack2");
                    continue;
                }
                ++turned;
                const auto m = apt::property(clip, "AdjustForLegRotationSpaceHack").as<Mat4>(PropKind::Struct);
                const float angle = float(leg) * (3.14159265f / 32768.f);
                wrong += !w.get_bool(clip, "bUseLegRotationHack2") || std::fabs(m.m[2] - std::sin(angle)) > .001f ||
                         std::fabs(m.m[0] - std::cos(angle)) > .001f;
                widest = std::max(widest, std::fabs(angle));
            }
            Vec3 hips{};
            if (tree->bone_transform(names().make("Hips"), 0, &hips, nullptr) && game.policemen().front() == bot) {
                const auto at = w.get_vec(bot, "Location");
                std::printf("    %d m%d leg %d hips %.2f %.2f %.2f\n", tick, int(w.get_byte(bot, "MovementState")), leg,
                            double(hips.x - at.x), double(hips.y - at.y), double(hips.z - at.z));
            }
        }
    }
    std::printf("    %d ticks with turned legs, up to %.2f rad, %d wrong, %d left on\n", turned, double(widest), wrong, left_on);
    CHECK(turned > 60);
    CHECK(widest > .1f);
    CHECK_EQ(wrong, 0);
    CHECK_EQ(left_on, 0);
    check_no_script_gap(w);
}

// The AI manager sets how fast a policeman turns (01248110, 01247D50): 60000 a
// second from his template, where his class says 45000. In the PC recordings of
// chapter 1 they turn by 1936 in a tick of 16.13 ms, twice per tick at 60000.
// A wall run, a springboard or a vault next to one of them slows him down.
TEST(me_flight_policemen_turn_at_the_speed_of_their_template) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "Chase_SolarPanels");
    FlightLift game{session};
    auto& w = game.w;
    game.corridor();
    const auto squad = game.policemen();
    CHECK(!squad.empty());
    if (squad.empty()) return;
    const auto rate = [&](Object* pawn) { return w.get_rot(w.get_object(pawn, "myController"), "RotationRate").yaw; };
    for (auto* bot : squad) CHECK_EQ(rate(bot), 60000);

    // The widest turn of one tick while he stands and she runs around him.
    int widest = 0;
    game.enter();
    std::map<Object*, int> before;
    for (int tick = 0; tick < 120; ++tick) {
        for (auto* bot : squad) before[bot] = w.is_live(bot) ? w.get_rot(bot, "Rotation").yaw : 0;
        game.ticks(1);
        for (auto* bot : squad)
            if (w.is_live(bot) && w.get_byte(bot, "MovementState") == 1)
                widest = std::max(widest, std::abs(int(int16_t(w.get_rot(bot, "Rotation").yaw - before[bot]))));
    }
    std::printf("    widest turn %d in 1/30 s\n", widest);
    CHECK_EQ(widest, 4000);

    auto* manager = w.get_object(w.get_object(squad.front(), "myController"), "AIManager");
    auto* player = game.pawn();
    const float dt = 1.f / 30;
    const auto tick_with = [&](int move) {
        const auto was = w.get_byte(player, "MovementState");
        w.set_byte(player, "MovementState", uint8_t(move));
        me_tick_ai_manager(w, manager, dt);
        w.set_byte(player, "MovementState", was);
    };
    const auto at = w.get_vec(squad.front(), "Location");
    w.set_vec(player, "Location", {at.x + 399, at.y, at.z + 900});
    for (int move : {4, 5, 7, 8}) {
        tick_with(move);
        CHECK_EQ(rate(squad.front()), 6000);
        w.set_vec(player, "Location", {at.x + 401, at.y, at.z});
        tick_with(move);
        CHECK_EQ(rate(squad.front()), 60000);
        w.set_vec(player, "Location", {at.x + 399, at.y, at.z + 900});
        tick_with(1);
        CHECK_EQ(rate(squad.front()), 0);
        for (int i = 0; i < 75; ++i) tick_with(2);
        CHECK(std::abs(rate(squad.front()) - 30000) <= 30);
        for (int i = 0; i < 76; ++i) tick_with(6);
        CHECK_EQ(rate(squad.front()), 60000);
    }
}

// Who throws a grenade when the player walks into an area (01247C20, 0124A0A0).
// The two areas of this chapter have no place to throw from and wait for their
// script, so the test makes one usable.
TEST(me_flight_policeman_answers_a_grenade_area) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    if (!data || !stage) {
        std::printf("SKIP: needs ME_SP01_DATA and ME_FLIGHT_STAGE\n");
        return;
    }
    Sp01VitaSession session;
    flight_at(session, data, stage, "After_Office");
    FlightLift game{session};
    auto& w = game.w;
    auto* area = game.named("Escape_Off-R1_Spt.TheWorld.PersistentLevel.TdGrenadeTargetArea_0");
    auto* manager = w.get_object(area, "AIManager");
    if (!manager) throw std::runtime_error("the area has no AI manager");
    for (int tick = 0; tick < 1800 && !apt::property(manager, "AIControllers").array().num; ++tick) game.ticks(1);
    game.ticks(30);
    const auto waiting = [&] {
        const auto areas = apt::property(manager, "GrenadeTargetAreas");
        for (int i = 0; i < areas.array().num; ++i)
            if (areas.element(i).object() == area) return true;
        return false;
    };
    const auto tick = [&] { me_tick_ai_manager(w, manager, 1.f / 30); };
    const auto here = w.get_vec(game.pawn(), "Location");
    w.set_vec(area, "Location", {here.x + 139, here.y, here.z + 79});
    CHECK(waiting());
    tick();  // not a trigger
    CHECK(waiting());
    w.set_bool(area, "bUsedAsTrigger", true);
    w.set_vec(area, "Location", {here.x + 141, here.y, here.z});
    tick();  // outside its radius of 140
    CHECK(waiting());
    w.set_vec(area, "Location", {here.x + 139, here.y, here.z + 81});
    tick();  // above its height of 80
    CHECK(waiting());
    w.set_vec(area, "Location", {here.x + 139, here.y, here.z + 79});
    tick();  // no place to throw from
    CHECK(!waiting());
    CHECK(!w.get_object(manager, "GrenadeThrowingBot"));

    // With a place to throw from (the other area, put at his feet), the first
    // policeman of the list throws.
    w.event_parms(manager, "AddGrenadeArea", [&](Function* fn, uint8_t* parms) {
        std::memcpy(parms + fn->find_prop(names().make("TargetArea"))->offset, &area, sizeof area);
    });
    auto* bot = w.get_object(apt::property(manager, "AIControllers").element(0).object(), "myPawn");
    auto* place = game.named("Escape_Off-R1_Spt.TheWorld.PersistentLevel.TdGrenadeTargetArea_1");
    w.set_vec(place, "Location", w.get_vec(bot, "Location"));
    auto& nodes = *reinterpret_cast<ScriptArray*>(area->props + w.prop_of(area, "GrenadeNodes")->offset);
    array_resize(nodes, 1, sizeof(Object*));
    std::memcpy(nodes.data, &place, sizeof place);
    w.set_bool(area, "bForceAIThrow", true);
    tick();
    auto* thrower = w.get_object(manager, "GrenadeThrowingBot");
    CHECK(thrower == w.get_object(bot, "myController"));
    CHECK(waiting());
    bool thrown = false;
    for (int i = 0; i < 300 && w.get_object(manager, "GrenadeThrowingBot"); ++i) {
        w.set_bool(area, "bForceAIThrow", false);
        game.ticks(1);
        for (auto* actor : w.actors()) thrown |= w.is_live(actor) && apt::is_a(actor, "TdProj_Grenade");
    }
    CHECK(thrown);
    CHECK(!w.get_object(manager, "GrenadeThrowingBot"));
    check_no_script_gap(w);
}

// What a level collides with does not depend on the zone it is cooked for.
TEST(me_flight_collision_is_the_same_in_every_zone) {
    const char* stage = std::getenv("ME_FLIGHT_STAGE");
    if (!stage) return;
    auto bytes = [](const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    std::map<std::string, std::filesystem::path> first;
    size_t files = 0;
    for (int zone = 0; zone < 9; ++zone) {
        const auto dir = std::filesystem::path(stage) / ("E" + std::to_string(zone)) / "collision";
        if (!std::filesystem::exists(dir)) continue;
        for (const auto& file : std::filesystem::directory_iterator(dir)) {
            if (file.path().extension() != ".alc") continue;
            ++files;
            const auto [other, added] = first.emplace(file.path().filename().string(), file.path());
            if (added || bytes(other->second) == bytes(file.path())) continue;
            std::printf("    %s differs from %s\n", file.path().c_str(), other->second.c_str());
            CHECK(false);
        }
    }
    std::printf("    %zu files, %zu levels\n", files, first.size());
    CHECK(files > first.size());
}
