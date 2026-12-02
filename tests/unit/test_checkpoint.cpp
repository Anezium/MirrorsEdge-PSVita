#include "core/checkpoint_reflection.h"
#include "core/checkpoint_runtime.h"
#include "core/game.h"
#include "core/instance.h"
#include "core/linker.h"
#include "core/names.h"
#include "core/natives_engine.h"
#include "core/package.h"
#include "core/player.h"
#include "core/props.h"
#include "core/world.h"
#include "core/streaming.h"
#include "test.h"

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <map>
#include <fstream>
#include <unistd.h>

using namespace amr;

namespace {

std::vector<std::pair<std::string, int32_t>> rebuilt_weapons;
void record_weapon_rebuild(Vm& vm, Frame& frame, Object*, uint8_t*) {
    auto* weapon = vm.get_object(frame);
    const auto level = vm.get_int(frame);
    vm.finish(frame);
    rebuilt_weapons.emplace_back(weapon ? weapon->path() : "", level);
}

CheckpointSnapshot snapshot() {
    CheckpointSnapshot s;
    s.map = "Chapter1_W1_P";
    s.date[0] = 2026;
    s.date[1] = 12;
    s.date[2] = 2;
    s.date[3] = 42;
    s.location = {-150300.f, -87900.f, -131050.f};
    s.levels = {{"VoT_05", true, true}, {"VoT_06", true, false}, {"Undiscovered", false, false}};
    s.actors = {{"Chapter1_W1_P.TheWorld.PersistentLevel.Trigger_9", "Engine.Trigger", {1, 2, 3}}};
    s.manager = {1};
    s.game = {2};
    s.controller = {3};
    s.chapter_locks[69] = 7;
    s.kismet = {123, 42};
    s.cue = "Music.Cue";
    return s;
}

uint32_t crc32(const CheckpointBytes& data) {
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < data.size(); ++i) {
        crc ^= i >= 20 && i < 24 ? 0 : data[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return ~crc;
}

} // namespace

TEST(checkpoint_tv0029_prefix_snapshot_version_and_crc) {
    const auto src = snapshot();
    const auto bytes = encode_checkpoint(src);
    CHECK_EQ(kCheckpointOffset, size_t(102400));
    CheckpointReader header{bytes};
    CHECK_EQ(header.word(), 49u);
    CHECK_EQ(header.word(), 61967u);
    CheckpointReader tail{bytes, kCheckpointOffset};
    CHECK_EQ(tail.word(), 3u);
    CHECK_EQ(tail.word(), 61967u);
    CHECK(tail.text() == src.map);
    CHECK_EQ(tail.byte(), 1);
    for (auto v : src.date) CHECK_EQ(tail.word(), v);
    CHECK_EQ(tail.real(), src.location.x);
    CHECK_EQ(tail.real(), src.location.y);
    CHECK_EQ(tail.real(), src.location.z);
    CHECK_EQ(tail.word(), 3u);
    for (const auto& l : src.levels) {
        CHECK(tail.text() == l.name);
        CHECK_EQ(tail.byte(), l.load);
        CHECK_EQ(tail.byte(), l.visible);
    }
    CHECK_EQ(tail.word(), 1u);
    CHECK(tail.text() == src.actors[0].path);
    CHECK(tail.text() == src.actors[0].type);
    CHECK(tail.blob() == src.actors[0].data);
    CHECK(tail.blob() == src.kismet);
    CHECK_EQ(tail.word(), 1u);
    CHECK(tail.text() == src.cue);
    tail.end();

    CheckpointSnapshot dst;
    std::string err;
    CHECK(decode_checkpoint(bytes, dst, err));
    CHECK(encode_checkpoint(dst) == bytes);

    for (auto version : {2, 3, 4}) {
        auto wrong = bytes;
        wrong[kCheckpointOffset] = uint8_t(version);
        const auto crc = crc32(wrong);
        for (unsigned i = 0; i < 4; ++i) wrong[20 + i] = uint8_t(crc >> (8 * i));
        CHECK_EQ(decode_checkpoint(wrong, dst, err), version == 3);
    }
    auto wrong = bytes;
    wrong.back() ^= 1;
    CHECK(!decode_checkpoint(wrong, dst, err));
    wrong.pop_back();
    CHECK(!decode_checkpoint(wrong, dst, err));
    CHECK(encode_checkpoint(dst) == bytes);
}

TEST(checkpoint_tv0029_streaming_name_and_finished_gates) {
    StreamingState stream;
    stream.add_level("VoT_06", "VoT_06");
    stream.add_level("VoT_05", "VoT_05");
    stream.add_level("Other", "Other", true);
    for (const auto& l : snapshot().levels) stream.checkpoint_request(l);
    CHECK(stream.wants_loaded("VoT_05") && stream.wants_visible("VoT_05"));
    CHECK(stream.wants_loaded("VoT_06") && !stream.wants_visible("VoT_06"));
    CHECK(stream.wants_loaded("Other") && stream.wants_visible("Other"));
    CHECK(!stream.find("Undiscovered"));

    CHECK(!checkpoint_can_finish(0, 20.f, 20.f, 0));
    CHECK(checkpoint_can_finish(0, 20.f, 20.01f, 0));
    CHECK(!checkpoint_can_finish(3, 20.f, 21.f, 0));
    CHECK(!checkpoint_can_finish(4, 20.f, 21.f, 0));
    CHECK(checkpoint_can_finish(5, 20.f, 21.f, 0));
    CHECK(!checkpoint_can_finish(5, 20.f, 21.f, 1));
}

TEST(checkpoint_worker_atomically_replaces_slot_and_ignores_temp_files) {
    std::string temp = (std::filesystem::temp_directory_path() / "amr-save-XXXXXX").string();
    CHECK(mkdtemp(temp.data()) != nullptr);
    struct Cleanup {
        std::string dir;
        ~Cleanup() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
    } cleanup{temp};
    const auto path = temp + "/" + kCheckpointFilename;
    std::ofstream(path + ".tmp", std::ios::binary).put('x');
    CheckpointSnapshot found;
    std::string why, log;
    CHECK(!read_checkpoint(temp, found, why));
    for (unsigned i = 0; i < 2; ++i) {
        auto s = snapshot();
        s.chapter_locks[0] = i + 1;
        CheckpointStore store(temp);
        store.submit(s);
        store.drain([&](const std::string& line) { log = line; });
        CHECK(log.find("checkpoint write OK ") == 0);
        CHECK(read_checkpoint(temp, found, why));
        CHECK(encode_checkpoint(s) == encode_checkpoint(found));
    }
    std::filesystem::copy_file(path, path + ".bak");
    std::ofstream(path, std::ios::binary | std::ios::trunc).put('x');
    CHECK(read_checkpoint(temp, found, why));
    CHECK_EQ(found.chapter_locks[0], 2u);

}

TEST(checkpoint_tv0029_cooked_controller_and_encounter_filters) {
    const char* configured = std::getenv("AMR_PACKAGE_DIR");
    const std::string dir = configured ? configured :
        std::string(AMR_SOURCE_DIR) + "/../../packages";
    if (!std::filesystem::exists(dir + "/AliceGame.upk")) {
        std::puts("    SKIP: checkpoint controller needs the AliceGame packages");
        return;
    }
    Linker linker;
    std::string error;
    for (const char* name : {"Core", "Engine", "GameFramework", "IpDrv", "GFxUI", "Kynapse",
                             "AliceGame", "Chapter1_L1_P"}) {
        auto pkg = Package::load_file(dir + "/" + name + ".upk", &error);
        CHECK(pkg != nullptr);
        if (!pkg) return;
        linker.add_package(std::move(pkg));
    }
    if (std::filesystem::exists(dir + "/Chapter1_W2_P.upk")) {
        auto w2 = Package::load_file(dir + "/Chapter1_W2_P.upk", &error);
        CHECK(w2 != nullptr);
        if (w2) linker.add_package(std::move(w2));
    }
    linker.link();
    InstanceStats instances;
    instantiate_all(linker, &instances);
    Vm vm(linker);
    vm.register_core_natives();
    World world(linker, vm);
    world.register_natives();
    register_engine_actor_natives(vm, world);
    register_checkpoint_natives(vm);
    CHECK(world.adopt_levels({"Chapter1_L1_P"}, &error));
    auto make = [&](const char* type, const char* name) {
        return vm.new_object(linker.find_class(type), world.world_info()->outer, names().make(name));
    };
    auto* player = world.spawn(linker.find_class("AliceGame.AlicePlayerController"),
                               nullptr, {}, {}, {}, nullptr, &error);
    auto* player_pawn = make("AliceGame.AlicePawn", "CheckpointFixturePawn");
    auto* game = make("AliceGame.AliceGameInfo", "CheckpointFixtureGame");
    auto* manager = make("AliceGame.AliceCheckPointManager", "CheckpointFixtureManager");
    CHECK(player && player_pawn && game && manager);
    world.set_object(player, "WorldInfo", world.world_info());
    world.set_object(player_pawn, "WorldInfo", world.world_info());
    world.set_object(player, "Pawn", player_pawn);
    world.set_object(player, "MyAlicePawn", player_pawn);
    world.set_object(world.world_info(), "Game", game);
    world.set_object(game, "MyCheckPointManager", manager);
    world.set_byte(game, "AliceArcheTypeID", 1);

    const auto set_health = [&](int32_t value) {
        auto* p = world.prop_of(player_pawn, "Health");
        std::memcpy(player_pawn->props + p->offset, &value, sizeof value);
    };
    const auto health = [&]() {
        int32_t result;
        auto* p = world.prop_of(player_pawn, "Health");
        std::memcpy(&result, player_pawn->props + p->offset, sizeof result);
        return result;
    };
    const Vec3 safe{-150246.875f, -88005.9375f, -131047.578125f};
    const Rot3 safe_rot{0, 32768, 0};
    for (bool use_safe : {true, false}) {
        const Vec3 loc = use_safe ? Vec3{-150300, -87900, -131050} : Vec3{10, 20, 30};
        const Rot3 rot = use_safe ? Rot3{0, 12000, 0} : Rot3{10, 8192, 0};
        const int h = use_safe ? 19 : 40;
        world.set_bool(manager, "bHaveSafeSaveLocation", use_safe);
        world.set_vec(manager, "SafeSaveLocation", safe);
        world.set_rot(manager, "SafeSaveRotation", safe_rot);
        world.set_vec(player_pawn, "Location", loc);
        world.set_rot(player_pawn, "Rotation", rot);
        set_health(h);
        CHECK(world.event_parms(player, "CreateCheckpointRecord", {}, [&](Function* fn, const uint8_t* v) {
            const auto* p = fn->find_prop(names().make("Record"));
            CheckpointWriter w;
            checkpoint_write_property(w, p, v + p->offset);
            CheckpointReader r{w.bytes};
            const auto xyz = use_safe ? safe : loc;
            const auto orientation = use_safe ? safe_rot : rot;
            CHECK_EQ(r.real(), xyz.x); CHECK_EQ(r.real(), xyz.y); CHECK_EQ(r.real(), xyz.z);
            CHECK_EQ(int32_t(r.word()), orientation.pitch);
            CHECK_EQ(int32_t(r.word()), orientation.yaw);
            CHECK_EQ(int32_t(r.word()), orientation.roll);
            CHECK_EQ(int32_t(r.word()), h);
            CHECK_EQ(r.word(), 0u); // Objectives
            CHECK_EQ(r.byte(), 1);
            CHECK_EQ(r.byte(), 0);
            r.end();
        }));
        CHECK(!world.get_bool(manager, "bHaveSafeSaveLocation"));
    }
    for (int32_t saved : {0, 19, 24, 40}) {
        set_health(99);
        world.event_parms(player, "ApplyCheckpointRecord", [&](Function* fn, uint8_t* v) {
            auto* p = fn->find_prop(names().make("Record"));
            const auto* h = prop_struct_type(p)->find_prop(names().make("Health"));
            std::memcpy(v + p->offset + h->offset, &saved, sizeof saved);
        });
        CHECK_EQ(health(), std::max(24, saved));
    }

    auto* slots = world.prop_of(player, "WeaponLevel");
    CHECK(slots && slots->array_dim == 4);
    if (slots) {
        const int32_t levels[] = {1, 0, 0, 2};
        std::memcpy(player->props + slots->offset, levels, sizeof levels);
        auto* add = vm.find_function(player, names().make("AddNewAliceWeapon"));
        CHECK(add != nullptr);
        if (add) {
            // Observe the cooked post-apply routine's calls without needing
            // an inventory manager or weapon packages in this synthetic PC.
            const auto flags = add->func_flags;
            add->func_flags |= FUNC_Native;
            CHECK(vm.register_native(add->path(), record_weapon_rebuild));
            rebuilt_weapons.clear();
            CHECK(world.event(player, "ResetWeaponCurrentWeaponLevel"));
            const std::vector<std::pair<std::string, int32_t>> expected = {
                {"AliceGame.VorpalBlade", 1}, {"AliceGame.EyeStaff", 2}};
            CHECK(rebuilt_weapons == expected);
            add->func_flags = flags;
        }
    }

    if (auto* cp = linker.find("Chapter1_W2_P.TheWorld.PersistentLevel.Main_Sequence."
                               "Checkpoints.SeqAct_Checkpoint_7")) {
        // TV-0029's two-second delay is on the remote event's output pin,
        // not an offset added to the checkpoint's state machine.
        auto* remote = linker.resolve(cp->package, 689);
        CHECK_EQ(cp->export_index + 1, 534);
        CHECK(remote && names().str(world.get_name(remote, "EventName")) == "Smelt02HCombatDone");
        auto* outputs = world.prop_of(remote, "OutputLinks");
        CHECK(outputs != nullptr);
        if (outputs) {
            const auto& arr = *reinterpret_cast<const ScriptArray*>(remote->props + outputs->offset);
            const auto* type = prop_struct_type(prop_inner(outputs));
            auto* delay = type->find_prop(names().make("ActivateDelay"));
            auto* links = type->find_prop(names().make("Links"));
            CHECK(arr.num >= 1 && delay && links);
            if (arr.num >= 1 && delay && links) {
                const auto* data = static_cast<const uint8_t*>(arr.data);
                float secs = 0;
                std::memcpy(&secs, data + delay->offset, 4);
                CHECK_EQ(secs, 2.f);
                const auto& pins = *reinterpret_cast<const ScriptArray*>(data + links->offset);
                const auto* pin = prop_struct_type(prop_inner(links));
                auto* linked = pin->find_prop(names().make("LinkedOp"));
                auto* input = pin->find_prop(names().make("InputLinkIdx"));
                CHECK(pins.num >= 1 && linked && input);
                if (pins.num >= 1 && linked && input) {
                    const auto* edge = static_cast<const uint8_t*>(pins.data);
                    Object* target = nullptr;
                    int32_t index = -1;
                    std::memcpy(&target, edge + linked->offset, sizeof target);
                    std::memcpy(&index, edge + input->offset, 4);
                    CHECK(target == cp);
                    CHECK_EQ(index, 0);
                }
            }
        }
    }

    auto* defaults = linker.find_class("AliceGame.AliceCheckpoint")->cdo;
    const auto contains = [&](const char* field, const char* cls) {
        auto* p = world.prop_of(defaults, field);
        const auto& arr = *reinterpret_cast<const ScriptArray*>(defaults->props + p->offset);
        const auto* classes = static_cast<Object* const*>(arr.data);
        return std::find(classes, classes + arr.num, linker.find_class(cls)) != classes + arr.num;
    };
    for (const auto* cls : {"AliceGame.AlicePlayerController", "Engine.LevelStreamingVolume"}) {
        CHECK(contains("ActorClassesToRecord", cls));
        CHECK(!contains("ActorClassesToDestroy", cls));
    }
    for (const auto* cls : {"AliceGame.AliceGameKynapsePawn", "AliceGame.AliceGameKynapseAIController",
                             "AliceGame.AliceClonePawn", "AliceGame.AliceXPPickupFactory"}) {
        CHECK(!contains("ActorClassesToRecord", cls));
        CHECK(contains("ActorClassesToDestroy", cls));
    }

    auto spawn = [&](const char* type, const char* name) {
        auto* actor = world.spawn(linker.find_class(type), nullptr, {}, {}, {}, nullptr, &error);
        if (actor) actor->name = names().make(name);
        return actor;
    };
    actor_collision_reset();
    actor_collision_bind(linker);
    struct CollisionCleanup { ~CollisionCleanup() { actor_collision_reset(); } } collision_cleanup;
    auto* trigger = spawn("Engine.Trigger", "CheckpointFixtureTrigger");
    auto* volume = spawn("Engine.PhysicsVolume", "CheckpointFixtureVolume");
    Object* deleted = nullptr;
    for (auto* a : world.actors()) {
        if (a->package && trigger && a->is_a(trigger->cls) && linker.find(a->path()) == a) {
            deleted = a; // cooked export is still found by path once marked deleted
            break;
        }
    }
    CHECK(trigger != nullptr);
    if (trigger) {
        PawnContacts saved;
        saved.touching.push_back(trigger);
        restore_actor_contacts(world, player_pawn, saved);
        const auto contacts = actor_contacts(world, player_pawn);
        CHECK_EQ(contacts.touching.size(), size_t(1));
        auto contains_object = [&](Object* owner, const char* field, Object* wanted) {
            const auto* p = world.prop_of(owner, field);
            if (!p) return false;
            const auto* arr = reinterpret_cast<const ScriptArray*>(owner->props + p->offset);
            const auto* objects = static_cast<Object* const*>(arr->data);
            for (int i = 0; objects && i < arr->num; ++i) if (objects[i] == wanted) return true;
            return false;
        };
        CHECK(contains_object(player_pawn, "Touching", trigger));
        CHECK(contains_object(trigger, "Touching", player_pawn));
        CHECK(update_actor_base(world, player_pawn, trigger));
        CHECK(contains_object(trigger, "Attached", player_pawn));
        CHECK(update_actor_base(world, player_pawn, nullptr));
        CHECK(!contains_object(trigger, "Attached", player_pawn));
        restore_actor_contacts(world, player_pawn, {});
        CHECK(!contains_object(trigger, "Touching", player_pawn));
    }

    LocalPlayer local(world, vm);
    const bool created = local.create(player, &error);
    CHECK(created);
    if (created) {
        std::string dir = (std::filesystem::temp_directory_path() / "amr-no-pawn-XXXXXX").string();
        if (mkdtemp(dir.data())) {
            world.set_object(player, "Pawn", nullptr);
            world.set_vec(player, "Location", {1.f, 2.f, 3.f});
            const auto save = [&] {
                CheckpointRuntime runtime(dir, nullptr, {}, "unit");
                CHECK(runtime.request(world, player));
                runtime.end_tick(world);
                runtime.drain();
            };
            save();
            CheckpointSnapshot result;
            CHECK(read_checkpoint(dir, result, error));
            CHECK_EQ(result.location.x, 1.f);
            CHECK_EQ(result.location.y, 2.f);
            CHECK_EQ(result.location.z, 3.f);
            CHECK(!result.controller.empty());
            if (!result.controller.empty()) {
                CheckpointReader controller{result.controller};
                CHECK(controller.text() == player->path());
                CHECK(controller.text().empty());
            }
            CHECK(volume && deleted);
            if (trigger && volume && deleted) {
                GameStartup startup;
                startup.game = game;
                startup.player_controller = player;
                startup.pawn = player_pawn;
                world.set_object(player, "Pawn", player_pawn);
                const Vec3 loc{100, 200, 300};
                const Rot3 rot{0, 2048, 0};
                for (bool relocated : {false, true}) {
                    world.set_vec(player_pawn, "Location", loc);
                    world.set_rot(player_pawn, "Rotation", rot);
                    world.set_vec(player_pawn, "Velocity", {10, 20, 30});
                    world.set_vec(player_pawn, "Acceleration", {40, 50, 60});
                    world.set_bool(manager, "bHaveSafeSaveLocation", relocated);
                    world.set_vec(manager, "SafeSaveLocation", safe);
                    world.set_rot(manager, "SafeSaveRotation", safe_rot);
                    update_actor_base(world, player_pawn, trigger);
                    CHECK(world.get_object(player_pawn, "Base") == trigger);
                    world.set_bool(deleted, "bDeleteMe", false);
                    restore_actor_contacts(world, player_pawn, {{trigger, deleted}, {volume}, volume});
                    save();
                    CheckpointSnapshot loaded;
                    const bool found = read_checkpoint(dir, loaded, error);
                    CHECK(found);
                    if (!found) break;
                    CHECK_EQ(loaded.location.x, loc.x); // save request sampled the pawn
                    CHECK(update_actor_base(world, player_pawn, nullptr));
                    restore_actor_contacts(world, player_pawn, {});
                    world.set_bool(deleted, "bDeleteMe", true);
                    CHECK(!world.is_live(deleted));
                    world.set_vec(player_pawn, "Velocity", {-1, -2, -3});
                    world.set_vec(player_pawn, "Acceleration", {-4, -5, -6});
                    checkpoint_apply(world, nullptr, startup, loaded, {});
                    CHECK_EQ(world.get_vec(player_pawn, "Location").x, relocated ? safe.x : loc.x);
                    CHECK_EQ(world.get_rot(player_pawn, "Rotation").yaw, relocated ? safe_rot.yaw : rot.yaw);
                    CHECK_EQ(world.get_vec(player_pawn, "Velocity").x, relocated ? 0.f : 10.f);
                    CHECK_EQ(world.get_vec(player_pawn, "Acceleration").x, relocated ? 0.f : 40.f);
                    CHECK(world.get_object(player_pawn, "Base") == (relocated ? nullptr : trigger));
                    const auto contacts = actor_contacts(world, player_pawn);
                    CHECK(contacts.touching == (relocated ? std::vector<Object*>{} : std::vector<Object*>{trigger}));
                    CHECK(contacts.volumes == (relocated ? std::vector<Object*>{} : std::vector<Object*>{volume}));
                    CHECK(contacts.physics_volume == (relocated ? nullptr : volume));
                }
            }
            std::filesystem::remove_all(dir);
        } else CHECK(false);
    }

}

TEST(checkpoint_rotation_handles_no_overwrite_rename_and_interrupted_commit) {
    std::map<std::string, int> files{{"slot",1},{"tmp",2}};
    bool fail_commit = false;
    int syncs = 0;
    CheckpointRenameOps ops{
        [&](const std::string& p) { return files.count(p) != 0; },
        [&](const std::string& p) { return files.at(p) > 0; },
        [&](const std::string& p) { return files.erase(p) != 0; },
        [&](const std::string& a, const std::string& b) {
            if (files.count(b) || !files.count(a) || (fail_commit && a == "tmp")) return false;
            files[b] = files.at(a); files.erase(a); return true;
        },
        [&] { ++syncs; return true; }
    };
    CHECK(!ops.rename("tmp", "slot")); // old strategy loses the second save
    CHECK(checkpoint_rotate("slot", "tmp", ops));
    CHECK_EQ(files.at("slot"), 2);
    CHECK_EQ(files.at("slot.bak"), 1);
    CHECK_EQ(syncs, 2);
    files["tmp"] = 3;
    fail_commit = true;
    CHECK(!checkpoint_rotate("slot", "tmp", ops));
    CHECK(!files.count("slot"));
    CHECK_EQ(files.at("slot.bak"), 2);
    fail_commit = false;
    CHECK(checkpoint_rotate("slot", "tmp", ops));
    CHECK_EQ(files.at("slot"), 3);
    files["slot"] = 0;
    files["tmp"] = 4;
    CHECK(checkpoint_rotate("slot", "tmp", ops));
    CHECK_EQ(files.at("slot"), 4);
    CHECK_EQ(files.at("slot.bak"), 2);
}

TEST(checkpoint_reflection_rejects_missing_array_element_descriptor) {
    Property array;
    array.pk = PropKind::Array;
    uint8_t bytes[sizeof(ScriptArray)]{};
    const ScriptArray value{};
    std::memcpy(bytes, &value, sizeof value);
    CheckpointWriter w;
    checkpoint_write_property(w, &array, bytes);
    CheckpointReader r{w.bytes};
    bool rejected = false;
    try {
        checkpoint_read_property(r, &array, bytes, [](const std::string&) { return nullptr; });
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    CHECK(rejected);
}

TEST(checkpoint_travel_distinguishes_reused_world_addresses) {
    Linker lk;
    Vm vm(lk);
    alignas(World) uint8_t memory[sizeof(World)];
    auto* a = new (memory) World(lk, vm);
    const auto generation = a->generation();
    a->~World();
    auto* b = new (memory) World(lk, vm);
    CHECK(static_cast<void*>(b) == static_cast<void*>(memory));
    CHECK(b->generation() != generation);
    b->~World();
}

TEST(checkpoint_utc_date_matches_gmtime) {
    for (int64_t seconds : {int64_t(0), int64_t(951782399), int64_t(951782400), int64_t(1709164800),
                            int64_t(1709251199), int64_t(1798761599), int64_t(4107542400), int64_t(4102444799)}) {
        uint32_t date[4]{};
        checkpoint_utc_date(seconds, date);
        const auto now = std::time_t(seconds);
        const auto* t = std::gmtime(&now);
        CHECK(t != nullptr);
        if (!t) continue;
        CHECK_EQ(date[0], uint32_t(t->tm_year + 1900));
        CHECK_EQ(date[1], uint32_t(t->tm_mon + 1));
        CHECK_EQ(date[2], uint32_t(t->tm_mday));
        CHECK_EQ(date[3], uint32_t(t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec));
    }
}
