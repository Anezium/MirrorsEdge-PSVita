// The shared engine scenario (scenario.h).
#include "scenario.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "animtree.h"
#include "config.h"
#include "game.h"
#include "instance.h"
#include "kismet.h"
#include "linker.h"
#include "movement.h"
#include "natives_gfx.h"
#include "names.h"
#include "natives_engine.h"
#include "package.h"
#include "player.h"
#include "props.h"
#include "streaming.h"
#include "world.h"

namespace amr {
namespace {

const char* const kDefaultScriptPackages[] = {
    "Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse", "AliceGame",
};
const char* const kDefaultLevels[] = {"Chapter1_L1_P", "Chapter1_L1_Doctor_Ins"};

// printf into a std::string. The first pass uses a stack buffer; a longer line
// is formatted again into a heap buffer of the size vsnprintf reported, so no
// line is truncated (the host printed with printf and never truncated).
std::string format(const char* fmt, ...) {
    char stack[1024];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(stack, sizeof stack, fmt, ap);
    va_end(ap);
    if (n < 0) return std::string();
    if (size_t(n) < sizeof stack) return std::string(stack, size_t(n));
    std::vector<char> buf(size_t(n) + 1);
    va_start(ap, fmt);
    std::vsnprintf(buf.data(), buf.size(), fmt, ap);
    va_end(ap);
    return std::string(buf.data(), size_t(n));
}

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r')) ++b;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r')) --e;
    return s.substr(b, e - b);
}

std::string pose_line(World& world, Object* pawn, const char* label, int frame, float time) {
    if (!pawn) return format("%s frame %d t %.3f: no pawn", label, frame, double(time));
    const Vec3 loc = world.get_vec(pawn, "Location");
    const Vec3 vel = world.get_vec(pawn, "Velocity");
    const Vec3 acc = world.get_vec(pawn, "Acceleration");
    const Rot3 rot = world.get_rot(pawn, "Rotation");
    const float speed = std::sqrt(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);
    return format("%s frame %d t %.3f loc (%.2f, %.2f, %.2f) vel (%.2f, %.2f, %.2f) speed %.2f "
                  "acc (%.2f, %.2f, %.2f) rot (%d, %d, %d) physics %u ground %.2f",
                  label, frame, double(time), loc.x, loc.y, loc.z, vel.x, vel.y, vel.z,
                  double(speed), acc.x, acc.y, acc.z, rot.pitch, rot.yaw, rot.roll,
                  unsigned(world.get_byte(pawn, "Physics")), double(world.get_float(pawn, "GroundSpeed"))) +
           movement_pose_suffix(pawn);
}

int stop(ScenarioHost& host, ScenarioStats* st, int code, const std::string& text) {
    st->exit_code = code;
    st->error = text;
    host.error(text);
    return code;
}

// Resident-byte report behind ScenarioOptions::memory_report. Every number comes
// from a container's capacity or an allocation the runtime made (Package::memory,
// Linker::memory_report, CollisionStats::bytes); the residual against the
// platform heap sample is reported as "other" instead of being guessed away.
std::vector<std::string> memory_report_lines(Linker& lk, const char* when,
                                             const HeapSample& heap) {
    std::vector<std::string> out;
    const MemoryReport r = lk.memory_report();
    CollisionWorld* trace_world = collision_world();
    CollisionWorld* move_world = movement_collision();
    const uint64_t collision_trace = trace_world ? trace_world->stats().bytes : 0;
    const uint64_t collision_move =
        move_world && move_world != trace_world ? move_world->stats().bytes : 0;
    const uint64_t collision = collision_trace + collision_move;
    const uint64_t accounted = r.accounted() + collision;
    out.push_back(format("memory %s: heap used %llu B, accounted %llu B, other %llu B", when,
                         static_cast<unsigned long long>(heap.used),
                         static_cast<unsigned long long>(accounted),
                         static_cast<unsigned long long>(
                             heap.used > accounted ? heap.used - accounted : 0)));
    out.push_back(format("  packages: images %llu B, tables %llu B, bodies %llu B, scratch %llu B",
                         static_cast<unsigned long long>(r.package_images),
                         static_cast<unsigned long long>(r.package_tables),
                         static_cast<unsigned long long>(r.package_bodies),
                         static_cast<unsigned long long>(r.package_scratch)));
    out.push_back(format("  objects: %llu (%llu B structs, %llu B slots)",
                         static_cast<unsigned long long>(r.object_count),
                         static_cast<unsigned long long>(r.object_structs),
                         static_cast<unsigned long long>(r.object_slots)));
    out.push_back(format("  property values: %llu buffers, %llu B; strings/arrays %llu B",
                         static_cast<unsigned long long>(r.property_buffers),
                         static_cast<unsigned long long>(r.property_values),
                         static_cast<unsigned long long>(r.value_storage)));
    out.push_back(format("  script bytecode %llu B, struct defaults %llu B, field arrays %llu B",
                         static_cast<unsigned long long>(r.script_bytes),
                         static_cast<unsigned long long>(r.struct_defaults),
                         static_cast<unsigned long long>(r.field_arrays)));
    out.push_back(format("  path index: %llu entries, text %llu B, slots %llu B; names interned "
                         "%llu (%llu B)",
                         static_cast<unsigned long long>(r.path_entries),
                         static_cast<unsigned long long>(r.path_text),
                         static_cast<unsigned long long>(r.path_slots),
                         static_cast<unsigned long long>(r.names),
                         static_cast<unsigned long long>(r.name_table)));
    out.push_back(format("  collision geometry: trace %llu B, movement %llu B",
                         static_cast<unsigned long long>(collision_trace),
                         static_cast<unsigned long long>(collision_move)));
    for (const MemoryReport::Row& row : r.rows) {
        out.push_back(format("  pkg %s: objects %llu/%llu B, props %llu B (values %llu B), tables "
                             "%llu B, bodies %llu B, scratch %llu B, bytecode %llu B, defaults "
                             "%llu B",
                             row.package.c_str(),
                             static_cast<unsigned long long>(row.object_count),
                             static_cast<unsigned long long>(row.objects),
                             static_cast<unsigned long long>(row.props),
                             static_cast<unsigned long long>(row.values),
                             static_cast<unsigned long long>(row.tables),
                             static_cast<unsigned long long>(row.bodies),
                             static_cast<unsigned long long>(row.scratch),
                             static_cast<unsigned long long>(row.scripts),
                             static_cast<unsigned long long>(row.defaults)));
    }
    return out;
}

int run(ScenarioHost& host, ScenarioOptions opt, ScenarioStats* st) {
    if (opt.levels.empty())
        opt.levels.assign(std::begin(kDefaultLevels), std::end(kDefaultLevels));
    if (opt.packages.empty()) {
        for (const char* n : kDefaultScriptPackages) opt.packages.push_back(n);
        opt.packages.insert(opt.packages.end(), opt.levels.begin(), opt.levels.end());
    }
    if (opt.coalesced.empty()) {
        for (const std::string& guess :
             {opt.package_dir + "/Coalesced_INT.bin", opt.package_dir + "/../Coalesced_INT.bin"}) {
            if (host.file_exists(guess)) {
                opt.coalesced = guess;
                break;
            }
        }
    }

    // Load.
    const double t_load = host.now_ms();
    Linker lk;
    for (const std::string& name : opt.packages) {
        std::string err;
        std::unique_ptr<Package> pkg;
        try {
            pkg = host.load_package(opt.package_dir + "/" + name + ".upk", opt.stream_packages, &err);
        } catch (const std::bad_alloc&) {
            err = "out of memory";
        } catch (const std::exception& e) {
            err = e.what();
        }
        if (!pkg) {
            ++st->packages_failed;
            if (!opt.continue_on_package_error) return stop(host, st, 1, name + ": " + err);
            host.error(name + ": " + err);
            continue;
        }
        ++st->packages_loaded;
        lk.add_package(std::move(pkg));
    }
    host.phase_done("load", host.now_ms() - t_load, host.heap());
    if (lk.packages().empty()) return stop(host, st, 1, "no package loaded");

    // Link.
    const double t_link = host.now_ms();
    const bool link_ok = lk.link();
    host.phase_done("link", host.now_ms() - t_link, host.heap());
    if (!link_ok) return stop(host, st, 1, "link failed");
    {
        const LinkStats& ls = lk.stats();
        st->exports = ls.exports;
        st->imports = ls.imports;
        st->imports_unresolved = ls.imports_unresolved;
        st->imports_synthesized = ls.imports_synthesized;
        st->fields_parsed = ls.fields_parsed;
        st->fields_failed = ls.fields_failed;
        st->scripts = ls.scripts;
        st->scripts_ok = ls.scripts_ok;
        st->scripts_failed = ls.scripts_failed;
        st->linked_objects = lk.objects().empty() ? 0 : int(lk.objects().size() - 1);
    }

    // Config: the coalesced container holds both the ini and the .int files.
    ConfigDb config;
    bool have_config = false;
    std::string config_error;
    const double t_config = host.now_ms();
    if (!opt.coalesced.empty()) have_config = load_coalesced(opt.coalesced, &config, &config_error);
    host.phase_done("config_load", host.now_ms() - t_config, host.heap());

    // Instantiate every object's property storage; config is applied after the
    // class defaults exist and before the level objects are built.
    InstanceStats ist;
    ConfigStats cfg_stats;
    const double t_inst = host.now_ms();
    const bool inst_ok = instantiate_all(lk, &ist, [&] {
        if (!have_config) return;
        const double t_apply = host.now_ms();
        cfg_stats = apply_config(lk, config, config);
        host.phase_done("config_apply", host.now_ms() - t_apply, host.heap());
    });
    host.phase_done("instantiate", host.now_ms() - t_inst, host.heap());
    if (!inst_ok) return stop(host, st, 1, "instantiate failed");
    st->instance_objects = ist.objects;
    st->instance_cdos = ist.cdos;
    st->instance_archetypes = ist.archetypes;
    st->instance_struct_defaults = ist.struct_defaults;
    st->tags_parsed = ist.tags_parsed;
    st->tags_failed = ist.tags_failed;
    st->config_files = int(config.files.size());
    st->config_sections = config.sections;
    st->config_keys = config.keys;
    st->config_applied = cfg_stats.props_applied;
    st->config_inherited = cfg_stats.props_inherited;

    if (have_config)
        host.log(format("config %s: %d keys, %d properties applied, %d inherited; applied before "
                        "the level objects",
                        opt.coalesced.c_str(), config.keys, cfg_stats.props_applied,
                        cfg_stats.props_inherited));
    else if (!opt.coalesced.empty())
        host.log(format("config %s not readable (%s); level objects use cooked defaults",
                        opt.coalesced.c_str(), config_error.c_str()));
    else
        host.log("config: no Coalesced_INT.bin found; level objects use cooked defaults");
    // Decode Alice's mesh and the sequences her tree names while the package
    // bodies are still resident (the Vita run releases them below).
    animtree_preload(lk);

    // Package read accounting, sampled before any release. The streamed bodies
    // are only read for linking and instantiation; free them before the world
    // starts so the heap holds only live data.
    for (const auto& p : lk.packages()) {
        st->package_file_bytes += p->file_size();
        st->package_bytes_read += p->file_bytes_read();
        st->package_table_bytes += p->table_bytes_read();
        st->export_bytes_total += p->export_bytes_total();
        st->exports_total += static_cast<uint64_t>(p->exports().size());
        st->exports_opened += static_cast<uint64_t>(p->exports_read());
        for (size_t e = 0; e < p->exports().size(); ++e)
            st->bodies_resident += static_cast<uint64_t>(p->body_bytes_loaded(e));
    }
    if (opt.release_packages) {
        const double t_rel = host.now_ms();
        // The level packages stay readable: the collision world reads their
        // cooked native tails (BSP, UPolys, kDOP) after adoption.
        for (const auto& p : lk.packages())
            if (std::find(opt.levels.begin(), opt.levels.end(), p->name()) == opt.levels.end())
                p->release_bytes();
        host.phase_done("release", host.now_ms() - t_rel, host.heap());
    }
    if (opt.release_packages) {
        // Collision is the only later reader of export bytes. Drop the cached
        // prefixes now and let that pass re-read each body it needs into the
        // parser's single scratch buffer; the file stays open until the build
        // finishes (release_package_bytes() closes it after).
        const double t_rel = host.now_ms();
        for (const auto& p : lk.packages()) p->release_bodies();
        host.phase_done("release_bodies", host.now_ms() - t_rel, host.heap());
    }

    // World and natives.
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    world.register_natives();
    register_engine_actor_natives(vm, world);
    register_kismet_natives(vm, world, opt.kismet_trace);
    if (!opt.route.empty()) {
        if (Kismet* k = kismet_instance()) k->set_trace(true);
    }

    std::string adopt_err;
    const double t_adopt = host.now_ms();
    const bool adopted = world.adopt_levels(opt.levels, &adopt_err);
    host.phase_done("adopt", host.now_ms() - t_adopt, host.heap());
    if (!adopted) return stop(host, st, 1, "adopt_levels: " + adopt_err);
    host.log(format("level actors %llu, WorldInfo %s",
                    static_cast<unsigned long long>(world.actors().size()),
                    world.world_info()->path().c_str()));

    // Level streaming: the packages load on request through the same host
    // loader and linker; the event sink prints every load/visibility change.
    const std::string package_dir = opt.package_dir;
    const bool stream_mode = opt.stream_packages;
    Streaming::Loader loader = [&host, package_dir, stream_mode](const std::string& name,
                                                                std::string* err) {
        return host.load_package(package_dir + "/" + name + ".upk", stream_mode, err);
    };
    register_streaming(vm, world, loader, opt.release_packages);
    // After the engine and streaming natives so these definitions win.
    register_anim_natives(vm, world);
    register_gfx_natives(vm);
    Streaming* streaming = streaming_instance();
    if (streaming) {
        streaming->set_event_sink([&host](const StreamingEvent& e) {
            host.log(format("stream f%d %s loaded %d visible %d actors %llu", e.frame,
                            e.level.c_str(), e.loaded ? 1 : 0, e.visible ? 1 : 0,
                            static_cast<unsigned long long>(e.actors)));
        });
        std::string stream_err;
        if (!streaming->initialize(opt.levels, &stream_err))
            host.log("streaming: " + stream_err);
        // Load the starting volumes before the collision worlds are built, so
        // the trace world already has the streamed sublevels' triangles; the
        // movement world keeps the startup subset.
        streaming_level_start();
    }

    // Level collision for the pawn physics and the Actor trace natives. Built
    // after adoption and the starting volume loads, before BeginPlay. The
    // startup level set is the pawn's walking world; the trace world also
    // holds the streamed levels.
    std::string collision_summary, collision_error;
    const std::vector<std::string> collision_levels =
        streaming ? streaming->loaded_levels() : opt.levels;
    set_collision_startup_levels(opt.levels);
    const double t_collision = host.now_ms();
    if (install_level_collision(lk, collision_levels, &collision_summary, &collision_error))
        host.log(collision_summary);
    else
        host.log("collision: none (" + collision_error + "); pawns stay on the walking plane");
    host.phase_done("collision", host.now_ms() - t_collision, host.heap());
    // The collision world is the last reader of the cooked native tails. From
    // here the script, Kismet and the world use their own copies, so the
    // package bodies (the level packages kept them for this build) and files
    // go away; levels that load later release themselves on adoption.
    if (opt.release_packages && streaming) streaming->release_package_bytes();

    // Game startup: the local player exists between Login and PostLogin.
    const double t0 = host.now_ms();
    LocalPlayer local_player(world, vm);
    GameStartup game = start_game(world, vm, opt.game_options, &local_player);
    const double t1 = host.now_ms();
    host.phase_done("startup", t1 - t0, host.heap());
    st->steps_begin_play = vm.stats().steps;
    if (opt.memory_report)
        st->memory_after_startup = memory_report_lines(lk, "after startup", host.heap());

    // Initial placement: the pawn spawns at PlayerStart, a little above the
    // floor. Snap it onto the walkable floor (CollisionHeight above it) so the
    // run starts standing; later frames follow the floor and fall off edges.
    // The chapter1_first_event route starts where the intro cinematic leaves
    // Alice: the level's first checkpoint PathNode_9, in the Doctor_Ins
    // hallway. The cinematic and the checkpoint loader are engine-native
    // systems this runtime does not have (docs/KNOWN_DIVERGENCES.md), so the
    // route reproduces that handoff explicitly and then walks the hallway.
    if (opt.route == "chapter1_first_event") {
        Object* node = nullptr;
        for (Object* a : world.actors())
            if (a && a->props && !a->name.none() && names().str(a->name) == "PathNode_9")
                node = a;
        opt.inputs.clear();
        InputRange walk;
        walk.axis = "aBaseY";
        walk.first = 5;
        walk.last = 45;
        walk.value = 1.f;
        opt.inputs.push_back(walk);
        InputRange turn;
        turn.axis = "aTurn";
        turn.first = 5;
        turn.last = 10;
        turn.value = -0.75f;
        opt.inputs.push_back(turn);
        if (node && game.pawn) {
            Vec3 loc = world.get_vec(node, "Location");
            loc.z += 78.f;  // CollisionHeight: let place_pawn_on_floor drop onto the floor
            world.set_vec(game.pawn, "Location", loc);
            Rot3 rot = world.get_rot(node, "Rotation");
            rot.yaw = -30000;  // face west-southwest, the turn below straightens it
            rot.pitch = 0;
            rot.roll = 0;
            world.set_rot(game.pawn, "Rotation", rot);
            host.log(format("route chapter1_first_event: start PathNode_9 (%.2f, %.2f, %.2f) "
                            "yaw %d; the intro cinematic/checkpoint handoff is reproduced here "
                            "(the trigger covers the checkpoint), then 40 frames west through the "
                            "Doctor_Ins hallway",
                            loc.x, loc.y, loc.z, int(rot.yaw)));
        } else {
            host.log("route chapter1_first_event: PathNode_9 or the pawn is missing");
        }
    } else if (!opt.route.empty()) {
        return stop(host, st, 2, "unknown route '" + opt.route + "'");
    }
    if (game.pawn) place_pawn_on_floor(world, game.pawn);

    host.log(format("game class %s", game.game_class.c_str()));
    if (game.game)
        host.log(format("WorldInfo.Game %s (class %s)", game.game->path().c_str(),
                        game.game->cls ? game.game->cls->path().c_str() : "?"));
    else
        host.log(format("WorldInfo.Game None (%s)", game.error.c_str()));
    Class* pc_class = lk.find_class("Engine.PlayerController");
    Class* pawn_class = lk.find_class("Engine.Pawn");
    int controllers = 0, pawns = 0;
    for (Object* a : world.actors()) {
        if (!world.is_live(a) || !a->cls) continue;
        if (pc_class && a->is_a(pc_class)) ++controllers;
        if (pawn_class && a->is_a(pawn_class)) ++pawns;
    }
    st->controllers = controllers;
    st->pawns = pawns;
    if (game.player_controller)
        host.log(format("player controller %s (class %s); controllers in the world %d",
                        game.player_controller->path().c_str(),
                        game.player_controller->cls ? game.player_controller->cls->path().c_str() : "?",
                        controllers));
    else
        host.log(format("player controller None (%s); controllers in the world %d",
                        game.error.c_str(), controllers));
    if (game.local_player)
        host.log(format("local player %s: input %s, camera %s", game.local_player->path().c_str(),
                        game.player_input ? game.player_input->path().c_str() : "None",
                        game.player_camera ? game.player_camera->path().c_str() : "None"));
    else
        host.log(format("local player None (%s)", game.error.c_str()));
    if (game.pawn) {
        const Vec3 loc = world.get_vec(game.pawn, "Location");
        const Rot3 rot = world.get_rot(game.pawn, "Rotation");
        host.log(format("pawn %s (class %s) at (%.2f, %.2f, %.2f) rotation (%d, %d, %d); pawns %d",
                        game.pawn->path().c_str(),
                        game.pawn->cls ? game.pawn->cls->path().c_str() : "?", loc.x, loc.y, loc.z,
                        rot.pitch, rot.yaw, rot.roll, pawns));
        host.log(format("pawn ground speed %.2f, accel rate %.2f, rotation rate (%d, %d, %d), "
                        "physics %u",
                        world.get_float(game.pawn, "GroundSpeed"),
                        world.get_float(game.pawn, "AccelRate"),
                        world.get_rot(game.pawn, "RotationRate").pitch,
                        world.get_rot(game.pawn, "RotationRate").yaw,
                        world.get_rot(game.pawn, "RotationRate").roll,
                        unsigned(world.get_byte(game.pawn, "Physics"))));
    } else {
        host.log(format("pawn None; pawns %d", pawns));
    }
    if (game.player_start)
        host.log(format("player start %s at PlayerStart location (%.2f, %.2f, %.2f)",
                        game.player_start->path().c_str(),
                        world.get_vec(game.player_start, "Location").x,
                        world.get_vec(game.player_start, "Location").y,
                        world.get_vec(game.player_start, "Location").z));
    else
        host.log("player start None");
    host.log(format("startup: %.1f ms, %llu steps, %llu actors live, %llu steps recorded",
                    t1 - t0, static_cast<unsigned long long>(st->steps_begin_play),
                    static_cast<unsigned long long>(world.actors().size()),
                    static_cast<unsigned long long>(game.steps.size())));
    for (const std::string& s : game.steps) host.log("  | " + s);

    if (!opt.inputs.empty()) {
        std::string line = "input:";
        for (const InputRange& r : opt.inputs)
            line += format(" %s[%d..%d]=%.3f", r.axis.c_str(), r.first, r.last, double(r.value));
        host.log(line);
    }
    if (opt.every > 0 && game.pawn)
        host.log(pose_line(world, game.pawn, "pose", 0, float(world.time())));
    if (opt.every > 0 && !animtree_has_frame_observer()) {
        animtree_set_trace_options(false, opt.every);
        animtree_set_frame_observer(
            [&host](const AnimFrameTrace& t) { host.log(animtree_trace_line(t)); });
    }
    const double t_ticks = host.now_ms();
    for (int i = 0; i < opt.ticks; ++i) {
        // The input device state at the start of the frame: every axis zeroed,
        // then the schedule's current values written on PlayerInput.
        local_player.begin_frame();
        for (const InputRange& r : opt.inputs)
            if (i >= r.first && i <= r.last) local_player.set_axis(r.axis.c_str(), r.value);
        // The interactive frame hook replaces the fixed delta (the Vita game
        // loop passes the measured frame time) and can stop before the tick.
        float dt = opt.dt;
        const ScenarioFrame frame{&world, &local_player, &game, i};
        if (opt.frames.begin && !opt.frames.begin(frame, &dt)) break;
        if (!(dt > 0.f)) dt = opt.dt;
        const double ti = host.now_ms();
        world.tick(dt);
        const double tick_ms = host.now_ms() - ti;
        st->tick_ms.push_back(tick_ms);
        ++st->ticks_done;
        if (opt.frames.end && !opt.frames.end(frame, tick_ms)) break;
        if (opt.every > 0 && game.pawn && (i + 1) % opt.every == 0)
            host.log(pose_line(world, game.pawn, "pose", i + 1, float(world.time())));
    }
    st->tick_total_ms = host.now_ms() - t_ticks;
    host.phase_done("ticks", st->tick_total_ms, host.heap());
    st->steps_ticks = vm.stats().steps - st->steps_begin_play;
    if (opt.memory_report) st->memory_end = memory_report_lines(lk, "at end", host.heap());

    // The collision worlds the run used: traces see every level the streaming
    // hook loaded, the pawn walks on the startup set (plus the streamed floor
    // once it leaves it).
    if (CollisionWorld* trace_world = collision_world()) {
        const CollisionStats& ts = trace_world->stats();
        CollisionWorld* move_world = movement_collision();
        const CollisionStats& ms = move_world ? move_world->stats() : ts;
        host.log(format("collision worlds: traces %llu triangles (%.2f MB), movement %llu "
                        "triangles (%.2f MB), %llu BVH nodes",
                        static_cast<unsigned long long>(ts.triangles),
                        double(ts.bytes) / (1024.0 * 1024.0),
                        static_cast<unsigned long long>(ms.triangles),
                        double(ms.bytes) / (1024.0 * 1024.0),
                        static_cast<unsigned long long>(ts.bvh_nodes)));
    }

    if (game.pawn) {
        host.log(pose_line(world, game.pawn, "final", st->ticks_done, float(world.time())));
        st->have_pawn = true;
        st->pawn_location = world.get_vec(game.pawn, "Location");
        st->pawn_velocity = world.get_vec(game.pawn, "Velocity");
        st->pawn_rotation = world.get_rot(game.pawn, "Rotation");
        st->pawn_speed = std::sqrt(st->pawn_velocity.x * st->pawn_velocity.x +
                                   st->pawn_velocity.y * st->pawn_velocity.y +
                                   st->pawn_velocity.z * st->pawn_velocity.z);
        st->pawn_ground_speed = world.get_float(game.pawn, "GroundSpeed");
    } else {
        host.log(pose_line(world, nullptr, "final", st->ticks_done, float(world.time())));
    }
    if (local_player.object())
        host.log(format("player ticks %d, last frame axes: forward %.3f turn %.3f strafe %.3f",
                        local_player.ticks(), double(local_player.axis("aBaseY")),
                        double(local_player.axis("aTurn")), double(local_player.axis("aStrafe"))));
    host.log(format("%d ticks of %.4f s: %.1f ms total, %.3f ms per tick, %llu steps per tick",
                    st->ticks_done, double(opt.dt), st->tick_total_ms,
                    st->ticks_done ? st->tick_total_ms / st->ticks_done : 0.0,
                    static_cast<unsigned long long>(
                        st->ticks_done ? st->steps_ticks / uint64_t(st->ticks_done) : 0)));

    int in_state = 0, running_code = 0, with_timers = 0;
    for (Object* a : world.actors()) {
        StateFrame& sf = vm.state_of(a);
        if (sf.state) ++in_state;
        if (sf.code_offset >= 0 || sf.latent) ++running_code;
        Property* tp = world.prop("Timers");
        if (tp && reinterpret_cast<ScriptArray*>(a->props + tp->offset)->num > 0) ++with_timers;
    }
    st->actors_live = world.actors().size();
    st->in_state = in_state;
    st->running_code = running_code;
    st->with_timers = with_timers;
    st->game_time = world.time();
    host.log(format("actors %llu: in a state %d, state code pending %d, with timers %d; game time "
                    "%.3f s",
                    static_cast<unsigned long long>(world.actors().size()), in_state, running_code,
                    with_timers, world.time()));

    if (streaming) {
        streaming->refresh_read_stats();
        const StreamingStats& ss = streaming->stats();
        st->stream_levels = ss.levels;
        st->stream_initial = ss.initial;
        st->stream_loaded = ss.loaded;
        st->stream_failed = ss.failed;
        st->stream_requests = ss.requests;
        st->stream_events = ss.events;
        st->stream_actors_added = ss.actors_added;
        st->stream_objects = ss.objects;
        st->stream_tags_parsed = ss.tags_parsed;
        st->stream_tags_failed = ss.tags_failed;
        st->stream_file_bytes = ss.file_bytes;
        st->stream_bytes_read = ss.bytes_read;
        st->stream_export_bytes = ss.export_bytes;
        host.log(format("streaming %d levels (%d initial), %d loaded, %d failed; %d requests, %d "
                        "events, %d actors added, %d objects; %llu B read of %llu B in %llu B of "
                        "export bodies; tags %d parsed %d failed",
                        ss.levels, ss.initial, ss.loaded, ss.failed, ss.requests, ss.events,
                        ss.actors_added, ss.objects, static_cast<unsigned long long>(ss.bytes_read),
                        static_cast<unsigned long long>(ss.file_bytes),
                        static_cast<unsigned long long>(ss.export_bytes), ss.tags_parsed,
                        ss.tags_failed));
    }

    std::vector<std::pair<int, std::string>> errs;
    for (const auto& kv : world.event_errors()) errs.emplace_back(kv.second, kv.first);
    std::sort(errs.rbegin(), errs.rend());
    st->script_error_groups = errs.size();
    host.log(format("script error groups %llu", static_cast<unsigned long long>(errs.size())));
    for (size_t i = 0; i < errs.size() && i < opt.max_errors; ++i)
        host.log(format("  %6d  %s", errs[i].first, errs[i].second.c_str()));
    if (!vm.missing_natives().empty()) {
        host.log(format("unimplemented natives %llu",
                        static_cast<unsigned long long>(vm.missing_natives().size())));
        for (const std::string& n : vm.missing_natives()) host.log("  ! " + n);
    }
    st->runtime_notes = world.notes().size();
    host.log(format("runtime notes %llu", static_cast<unsigned long long>(world.notes().size())));
    for (const std::string& n : world.notes()) host.log("  | " + n);
    {
        const std::string matinee_report = kismet_matinee_report();
        if (!matinee_report.empty()) host.log(matinee_report);
    }
    if (opt.kismet_trace) kismet_print_summary();
    if (!opt.route.empty()) {
        if (const Kismet* k = kismet_instance()) {
            host.log(format("route %s kismet: %d touch firings, %d event activations, %d op "
                            "activations",
                            opt.route.c_str(), k->touch_activations(), k->event_activations(),
                            k->activations()));
            for (const std::string& line : k->touch_trace()) host.log("  t " + line);
        } else {
            host.log("route " + opt.route + " kismet: no instance");
        }
    }
    st->vm_log_lines = vm.log().size();
    host.log(format("vm log lines %llu", static_cast<unsigned long long>(vm.log().size())));
    for (size_t i = 0; i < vm.log().size() && i < 60; ++i) host.log("  | " + vm.log()[i]);

    st->steps_total = vm.stats().steps;
    st->vm_calls = vm.stats().calls;
    st->native_calls = vm.stats().native_calls;
    st->max_depth = vm.stats().max_depth;
    return 0;
}

}  // namespace

bool parse_input_schedule(const std::string& text, std::vector<InputRange>* out, std::string* why) {
    InputRange range;
    size_t at = 0;
    while (at < text.size()) {
        size_t comma = text.find(',', at);
        std::string item = text.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
        at = comma == std::string::npos ? text.size() : comma + 1;
        if (item.empty()) continue;
        size_t c1 = item.find(':');
        if (c1 == std::string::npos) {
            *why = "input '" + item + "' has no frame range";
            return false;
        }
        std::string name = item.substr(0, c1);
        std::string rest = item.substr(c1 + 1);
        size_t c2 = rest.find(':');
        float value = 1.f;
        if (c2 != std::string::npos) {
            value = std::stof(rest.substr(c2 + 1));
            rest = rest.substr(0, c2);
        }
        size_t dash = rest.find('-');
        if (dash == std::string::npos) {
            *why = "input '" + item + "' has no frame range";
            return false;
        }
        range.first = std::stoi(rest.substr(0, dash));
        range.last = std::stoi(rest.substr(dash + 1));
        if (name == "forward") range.axis = "aBaseY";
        else if (name == "back") { range.axis = "aBaseY"; value = -value; }
        else if (name == "strafe") range.axis = "aStrafe";
        else if (name == "turn") range.axis = "aTurn";
        else if (name == "turnkey") range.axis = "aBaseX";
        else if (name == "lookup") range.axis = "aLookUp";
        else if (name == "up") range.axis = "aUp";
        else if (name == "mousex") range.axis = "aMouseX";
        else if (name == "mousey") range.axis = "aMouseY";
        else {
            *why = "unknown input axis '" + name + "'";
            return false;
        }
        range.value = value;
        out->push_back(range);
    }
    return true;
}

bool parse_run_config(const std::string& text, RunConfig* out, std::string* why) {
    RunConfig cfg;
    size_t at = 0;
    int line_no = 0;
    while (at <= text.size()) {
        size_t nl = text.find('\n', at);
        std::string line = text.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
        at = nl == std::string::npos ? text.size() + 1 : nl + 1;
        ++line_no;
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t sep = line.find('=');
        if (sep == std::string::npos) sep = line.find_first_of(" \t");
        std::string key = trim(line.substr(0, sep));
        std::string value = sep == std::string::npos ? "" : trim(line.substr(sep + 1));
        if (key.empty() || value.empty()) {
            *why = "line " + std::to_string(line_no) + ": expected 'key value'";
            return false;
        }
        try {
            if (key == "ticks") {
                cfg.ticks = std::stoi(value);
                if (cfg.ticks < 0) throw std::out_of_range("negative");
            } else if (key == "dt") {
                cfg.dt = std::stof(value);
                if (!(cfg.dt > 0.f)) throw std::out_of_range("not positive");
            } else if (key == "every") {
                cfg.every = std::stoi(value);
                if (cfg.every < 0) throw std::out_of_range("negative");
            } else if (key == "input") {
                cfg.input = value;
            } else if (key == "route") {
                cfg.route = value;
            } else {
                *why = "line " + std::to_string(line_no) + ": unknown key '" + key + "'";
                return false;
            }
        } catch (const std::exception&) {
            *why = "line " + std::to_string(line_no) + ": bad value for '" + key + "': " + value;
            return false;
        }
    }
    *out = cfg;
    return true;
}

int run_scenario(ScenarioHost& host, const ScenarioOptions& options, ScenarioStats* stats) {
    ScenarioStats local;
    ScenarioStats* st = stats ? stats : &local;
    *st = ScenarioStats{};
    try {
        return run(host, options, st);
    } catch (const VmError& e) {
        return stop(host, st, 1, "script error " + e.message);
    } catch (const std::bad_alloc&) {
        return stop(host, st, 1, "out of memory");
    } catch (const std::exception& e) {
        return stop(host, st, 1, e.what());
    }
}

}  // namespace amr
