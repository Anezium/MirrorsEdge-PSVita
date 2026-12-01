// Native tables keyed by an object, component or Linker address must forget
// it before the memory is freed: the next allocation can land at the same
// address and would otherwise inherit the dead entry. Each case frees the key
// through the path the runtime uses, then allocates until the address comes
// back and checks the new owner starts clean.
#include <new>
#include <unordered_set>

#include "core/animtree.h"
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
        const size_t before = animtree_runtime_count();
        CHECK(before >= 1);
        Object* reused = u.free_and_reuse(component, "Engine.TestObject");
        CHECK_EQ(animtree_runtime_count(), size_t(0));
        if (reused) {
            CHECK(animtree_runtime(*f.world, reused) != nullptr);
            CHECK_EQ(animtree_runtime_count(), size_t(1));  // a new runtime, not the dead one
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
            cached = animtree_cache_linker();
            if (preload) {
                animtree_preload(*lk);
                Object* component = vm.new_object(lk->find_class("Engine.TestObject"), nullptr,
                                                  names().make("RunMesh"));
                CHECK(animtree_runtime(world, component) != nullptr);
                CHECK(animtree_cache_linker() == lk);
            }
        }
        lk->~Linker();
        return cached;
    };
    run(true);
    // The second Linker occupies the first one's storage.
    CHECK(run(false) == nullptr);
    CHECK_EQ(animtree_runtime_count(), size_t(0));
}
