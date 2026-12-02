// Native tables keyed by an object, component or Linker address must forget
// it before the memory is freed: the next allocation can land at the same
// address and would otherwise inherit the dead entry. Each case frees the key
// through the path the runtime uses, then allocates until the address comes
// back and checks the new owner starts clean.
#include <algorithm>
#include <new>
#include <filesystem>
#include <fstream>
#include <unordered_set>

#include "core/animtree.h"
#include "core/native_retention.h"
#include "core/streaming.h"
#include "core/natives_kynapse.h"
#include "player_fixture.h"

using namespace amr;

namespace {

// The callback-made object of an unload: Streaming::unload_level runs the
// first pass (World::remove_level), Destroyed can create level-owned
// subobjects, and only Vm::unload_objects sees the final set.
struct Unload {
    Fixture& f;
    Object* owner = nullptr;
    std::unordered_set<Object*> first;

    explicit Unload(Fixture& fixture) : f(fixture), owner(fixture.level_pawn_obj()) {
        if (owner) first.insert(owner);
    }
    Object* late(const char* cls, const char* name) {
        f.world->remove_level(first);
        Class* c = f.lk.find_class(cls);
        return c ? f.vm.new_object(c, owner, names().make(name)) : nullptr;
    }
    // Frees the final set and allocates until an object lands on `freed`.
    Object* free_and_reuse(Object* freed, const char* cls) {
        const auto removed = f.vm.unload_objects(first);
        CHECK(removed.count(freed) == 1);
        Class* c = f.lk.find_class(cls);
        for (int i = 0; i < 256; ++i) {
            Object* o = f.vm.new_object(c, nullptr, names().make("Fresh"));
            if (o == freed) return o;
        }
        std::printf("    note: the allocator did not reuse the address; stale-key check only\n");
        return nullptr;
    }
};

}  // namespace

TEST(unload_forgets_pawn_movement_of_objects_made_during_unload) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Unload u(f);
    CHECK(u.owner != nullptr);
    if (!u.owner) return;
    Object* pawn = u.late("Engine.Pawn", "LatePawn");
    CHECK(pawn != nullptr);
    if (!pawn) return;
    set_pawn_native_braking(pawn, true);
    set_pawn_kynapse_rotation(pawn, true);
    set_pawn_use_desired_speed(pawn, true);
    Object* reused = u.free_and_reuse(pawn, "Engine.Pawn");
    const PawnMovementInfo& info = pawn_movement_info(reused ? reused : pawn);
    CHECK(!info.native_braking);
    CHECK(!info.kynapse_rotation);
    CHECK(!info.use_desired_speed);
}

TEST(unload_forgets_kynapse_entities_of_objects_made_during_unload) {
    Fixture f;
    CHECK(f.ok);
    if (!f.ok) return;
    Unload u(f);
    CHECK(u.owner != nullptr);
    if (!u.owner) return;
    Object* controller = u.late("Engine.Controller", "LateController");
    CHECK(controller != nullptr);
    if (!controller) return;
    KynapseEntity entity;
    entity.has_brain = true;
    entity.brain.active = true;
    entity.brain.state = 3;
    entity.pawn = u.owner;
    kynapse_cache_entity(controller, entity);
    CHECK(kynapse_entity(controller) != nullptr);
    Object* reused = u.free_and_reuse(controller, "Engine.Controller");
    CHECK(kynapse_entity(reused ? reused : controller) == nullptr);
}

// Two failure modes of the AnimTree tables. A runtime keyed by a component
// freed in the final unload set must not come back for the next object at that
// address. And the decoded cache is keyed by the Linker's address: amr_run
// builds a second Linker for its second run, often at the same address.
TEST(animtree_forgets_runtimes_on_unload_and_its_linker_on_world_teardown) {
    {
        Fixture f;
        CHECK(f.ok);
        if (!f.ok) return;
        Unload u(f);
        CHECK(u.owner != nullptr);
        if (!u.owner) return;
        Object* component = u.late("Engine.TestObject", "LateMesh");
        CHECK(component != nullptr);
        if (!component) return;
        CHECK(animtree_runtime(*f.world, component) != nullptr);
        const size_t before = animtree_runtime_count(*f.world);
        CHECK(before >= 1);
        Object* reused = u.free_and_reuse(component, "Engine.TestObject");
        CHECK_EQ(animtree_runtime_count(*f.world), size_t(0));
        if (reused) {
            CHECK(animtree_runtime(*f.world, reused) != nullptr);
            CHECK_EQ(animtree_runtime_count(*f.world), size_t(1));  // a new runtime, not the dead one
        }
    }

    alignas(Linker) static unsigned char storage[sizeof(Linker)];
    Synth s;
    auto run = [&](bool preload) {
        Linker* lk = new (storage) Linker;
        lk->add_package(Package::load("Engine", s.eng.b.build(), nullptr));
        lk->link();
        InstanceStats inst;
        instantiate_all(*lk, &inst);
        const Linker* cached = nullptr;
        {
            Vm vm(*lk);
            World world(*lk, vm);
            cached = animtree_cache_linker(*lk);
            if (preload) {
                animtree_preload(*lk);
                Object* component = vm.new_object(lk->find_class("Engine.TestObject"), nullptr,
                                                  names().make("RunMesh"));
                CHECK(animtree_runtime(world, component) != nullptr);
                CHECK(animtree_cache_linker(*lk) == lk);
            }
        }
        lk->~Linker();
        return cached;
    };
    run(true);
    // The second Linker occupies the first one's storage.
    CHECK(run(false) == nullptr);
}

namespace {
struct RetentionStreamFixture {
    std::string dir;
    Linker lk;
    Vm vm{lk};
    std::unique_ptr<World> world;
    NativeRetention manifest;
    static constexpr const char* kLate = "LateNativeRoom";
    static constexpr const char* kOutfit = "CH_Alice_Test_SF";

    RetentionStreamFixture() {
        auto pattern = (std::filesystem::temp_directory_path() / "amr-nrm-stream-XXXXXX").string();
        if (const auto* path = mkdtemp(pattern.data())) dir = path;
    }
    ~RetentionStreamFixture() {
        if (!dir.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    }

    std::unique_ptr<Package> load(const std::string& name, std::string* err) {
        return Package::load_file(dir + "/" + name + ".upk", Package::Mode::kStream, err);
    }
    static RetentionPackage group(const Package& p, std::vector<RetentionRow> rows = {}) {
        return {p.file_size(), p.summary().guid, uint32_t(p.exports().size()), std::move(rows)};
    }

    bool setup() {
        if (dir.empty()) return false;
        Synth s;
        const auto core = s.eng.imp("Core", "Class", "Object");
        const auto stream_cls = s.eng.add_class("LevelStreaming", core, {{"PackageName", s.eng.namep}}, {});
        const auto outer = s.eng.new_export(s.eng.arrp, s.world_info, "StreamingLevels");
        const auto inner = s.eng.add_prop(outer, "Inner", s.eng.objp, 0, stream_cls);
        s.eng.write_prop(outer, s.eng.arrp, 0, inner);
        s.eng.append_field(s.world_info, outer);
        const auto mesh_cls = s.eng.add_class("SkeletalMesh", core, {}, {});
        const auto actor_cls = s.eng.add_class("RetentionActor", s.actor,
             {{"MeshRef", s.eng.objp, 0, mesh_cls}}, {{"PreBeginPlay", {}}});
        (void)actor_cls;
        const auto shared = native(s.eng, mesh_cls, "SharedMesh", 11);

        Pkg late, outfit;
        const auto actor = late.imp("Engine", "Class", "RetentionActor");
        const auto mesh = late.imp("Engine", "Class", "SkeletalMesh");
        const auto shared_ref = late.imp("Engine", "SkeletalMesh", "SharedMesh");
        const auto user = late.new_export(actor, 0, "RoomActor");
        auto& body = late.b.body(user);
        body.i32(0);
        late.b.put_name(body, "MeshRef");
        late.b.put_name(body, "ObjectProperty");
        body.i32(4).i32(0).i32(shared_ref);
        late.b.put_name(body, "None");
        const auto selected = native(late, mesh, "LocalMesh", 22);
        native(late, mesh, "NotSelected", 33);
        native(outfit, outfit.imp("Engine", "Class", "SkeletalMesh"), "DressMesh", 44);

        std::string err;
        auto engine = Package::load("Engine", s.eng.b.build(), &err);
        auto map = Package::load("RetentionMap", s.level.b.build(), &err);
        if (!engine || !map || !write(kLate, late.b.build()) || !write(kOutfit, outfit.b.build())) return false;
        auto sub = load(kLate, &err);
        if (!sub) return false;
        manifest.packages.emplace(engine->name(), group(*engine, {{uint32_t(shared - 1), RetainedKind::SkeletalMesh}}));
        manifest.packages.emplace(map->name(), group(*map));
        manifest.packages.emplace(sub->name(), group(*sub, {{uint32_t(selected - 1), RetainedKind::SkeletalMesh}}));
        manifest.level = map->name();
        lk.add_package(std::move(engine));
        lk.add_package(std::move(map));
        if (!lk.link() || !instantiate_all(lk, nullptr)) return false;
        vm.register_core_natives();
        world = std::make_unique<World>(lk, vm);
        if (!world->adopt_levels({manifest.level}, &err)) return false;
        auto* info = world->world_info();
        auto* level = vm.new_object(lk.find_class("Engine.LevelStreaming"), info, names().make("Later"));
        auto* prop = info->cls->find_prop(names().make("StreamingLevels"));
        auto* package_name = level->cls->find_prop(names().make("PackageName"));
        if (!prop || !prop_inner(prop) || !package_name) return false;
        const Name name = names().make(kLate);
        std::memcpy(level->props + package_name->offset, &name, sizeof name);
        auto& arr = *reinterpret_cast<ScriptArray*>(info->props + prop->offset);
        array_resize(arr, 1, prop_element_stride(prop_inner(prop)));
        std::memcpy(arr.data, &level, sizeof level);
        return true;
    }

    static int32_t native(Pkg& p, int32_t cls, const char* name, uint8_t value) {
        const auto e = p.new_export(cls, 0, name);
        auto& body = p.b.body(e);
        body.i32(0);
        p.b.put_name(body, "None");
        for (int i = 0; i < 2048; ++i) body.u8(value);
        return e;
    }
    bool write(const char* name, const std::vector<uint8_t>& bytes) {
        std::ofstream out(dir + "/" + name + ".upk", std::ios::binary);
        return bool(out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    }
    bool init(Streaming& stream, bool async) {
        stream.set_loader([&](const std::string& name, std::string* error) { return load(name, error); });
        if (async) stream.enable_package_worker(dir, "");
        stream.set_release_packages(true);
        stream.set_native_retention(&manifest);
        for (const auto& p : lk.packages()) manifest.stage(lk, *p);
        stream.release_package_bytes();
        std::string error;
        return stream.initialize({manifest.level}, &error);
    }
};

void retention_pre_begin(Vm& vm, Frame& frame, Object* self, uint8_t*) {
    vm.finish(frame);
    CHECK(self && self->package && self->package->released());
    auto* unlisted = vm.linker().find("LateNativeRoom.NotSelected");
    CHECK(unlisted != nullptr);
    if (!unlisted) return;
    std::vector<uint8_t> bytes;
    CHECK(!unlisted->package->read_native_export(size_t(unlisted->export_index), bytes));
}

void check_retained_value(Object* o, uint8_t expected) {
    CHECK(o && o->package && o->package->released());
    if (!o || !o->package) return;
    const auto index = size_t(o->export_index);
    CHECK(o->package->retained_native_export_bytes(index) > 0);
    std::vector<uint8_t> bytes;
    CHECK(o->package->read_native_export(index, bytes));
    CHECK(!bytes.empty() && bytes.back() == expected);
    CHECK_EQ(o->package->retained_native_export_bytes(index), size_t(0));
}
} // namespace

TEST(native_retention_streams_shared_and_local_rows_unloads_and_restages) {
    for (bool async : {false, true}) {
        RetentionStreamFixture f;
        const bool ok = f.setup();
        CHECK(ok);
        if (!ok) return;
        Streaming stream(f.lk, f.vm, *f.world);
        const bool initialized = f.init(stream, async);
        CHECK(initialized);
        if (!initialized) return;
        CHECK(f.vm.register_native("Engine.RetentionActor.PreBeginPlay", retention_pre_begin));
        f.world->begin_play();
        (void)take_native_export_errors();
        for (int cycle = 0; cycle < 2; ++cycle) {
            CHECK(stream.request(f.kLate, true));
            stream.tick(cycle * 2 + 1);
            CHECK(stream.level_loaded(f.kLate));
            auto* actor = f.lk.find("LateNativeRoom.RoomActor");
            CHECK(actor != nullptr);
            if (cycle == 0 && actor)
                check_retained_value(f.world->get_object(actor, "MeshRef"), 11);
            auto* local = f.lk.find("LateNativeRoom.LocalMesh");
            if (cycle == 0) {
                // Leave the selected payload resident when the package is
                // unloaded. The second activation must stage a new copy.
                CHECK(local && local->package && local->package->released());
                if (local && local->package)
                    CHECK(local->package->retained_native_export_bytes(size_t(local->export_index)) > 0);
            } else {
                check_retained_value(local, 22);
            }
            const auto misses = take_native_export_errors();
            CHECK_EQ(misses.size(), size_t(1));
            if (!misses.empty()) CHECK(misses[0].find("NotSelected") != std::string::npos);
            CHECK(stream.release_request(f.kLate));
            stream.tick(cycle * 2 + 2);
            CHECK(!stream.level_loaded(f.kLate));
            CHECK(f.lk.find("LateNativeRoom.LocalMesh") == nullptr);
            CHECK(std::none_of(f.lk.packages().begin(), f.lk.packages().end(),
                  [&](const auto& p) { return p->name() == f.kLate; }));
        }

        // Dynamic outfit packages are outside the level manifest and remain
        // open even after the scenario's startup release barrier.
        CHECK(stream.load_asset_package(f.kOutfit));
        auto* outfit = f.lk.find("CH_Alice_Test_SF.DressMesh");
        CHECK(outfit && outfit->package && !outfit->package->released());
        if (outfit && outfit->package) {
            std::vector<uint8_t> bytes;
            CHECK(outfit->package->read_native_export(size_t(outfit->export_index), bytes));
            CHECK(!bytes.empty() && bytes.back() == 44);
        }
    }
}

TEST(native_retention_rejects_streamed_package_identity_before_publication) {
    for (bool wrong_guid : {false, true}) {
        RetentionStreamFixture f;
        const bool ok = f.setup();
        CHECK(ok);
        if (!ok) return;
        auto& group = f.manifest.packages.at(f.kLate);
        if (wrong_guid) group.guid[0] ^= 1;
        else ++group.size;
        Streaming stream(f.lk, f.vm, *f.world);
        const bool initialized = f.init(stream, wrong_guid);
        CHECK(initialized);
        if (!initialized) return;
        CHECK(stream.request(f.kLate, true));
        stream.tick(1);
        CHECK(stream.any_failed({f.kLate}));
        CHECK(f.lk.find("LateNativeRoom.RoomActor") == nullptr);
        CHECK(std::any_of(stream.log().begin(), stream.log().end(), [](const auto& s) {
            return s.find("unexpected package identity LateNativeRoom") != std::string::npos;
        }));
    }
}
