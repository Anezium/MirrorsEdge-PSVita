#include "me_world.h"

#include <stdexcept>
#include <utility>

#include "kismet.h"
#include "me_placement.h"
#include "me_runtime.h"
#include "natives_engine.h"

namespace amr {

void instance_me_meshes(World& world) {
    auto& lk = world.linker();
    auto* mesh_class = lk.find_class("Engine.StaticMeshComponent");
    if (!mesh_class || lk.profile() != GameProfile::MirrorsEdge)
        throw std::logic_error("expected PC mesh metadata");
    for (auto* actor : lk.objects()) {
        if (!me_placed_actor(actor) || !actor->archetype ||
            !(actor->archetype->flags & RF_ArchetypeObject)) continue;
        auto* source = me_primary_mesh(actor);
        if (!source || source->outer == actor) continue;
        if (source->outer != actor->archetype || !source->is_a(mesh_class) ||
            !(source->flags & RF_ArchetypeObject))
            throw std::runtime_error("invalid inherited mesh owner: " + actor->path());
        world.instance_template_children(actor, actor->archetype, mesh_class);
        auto* instance = me_inherited_mesh(actor);
        if (!instance || instance->archetype != source)
            throw std::runtime_error("cannot instance inherited mesh: " + actor->path());
        instance->package = actor->package;
    }
}

MeWorld::MeWorld(MeRuntime& runtime)
    : world(runtime.linker, *runtime.vm), runtime_(runtime) {
    world.set_game_config(runtime.config);
}

MeWorld::~MeWorld() {
    player_.reset();
    if (collision_world() == &collision) set_collision_world(nullptr);
}

bool MeWorld::prepare(const std::string& directory, std::string& error) {
    auto& lk = runtime_.linker;
    if (lk.profile() != GameProfile::MirrorsEdge || collision_world() || !levels_.empty()) {
        error = "expected a fresh PC world and no active collision provider";
        return false;
    }
    instance_me_meshes(world);
    LevelCollisionSourceHashes hashes;
    for (const auto& package : lk.packages()) {
        const auto& name = package->name();
        if (name.compare(0, 9, "Tutorial_")) continue;
        if (package->released()) {
            error = "level actor arrays must be read before releasing " + name;
            return false;
        }
        LevelCollisionIdentity id;
        if (!level_collision_identity(lk, name, "", &id, &error, &hashes, 3)) return false;
        auto load = [&](LevelCollisionWorld& target, const char* suffix) {
            auto image = std::make_unique<CollisionGeometry>();
            const std::string file = directory + "/" + name + suffix;
            if (!image->load_level_cooked(file, lk, id.key, id.sources, &error, 3) ||
                !target.adopt(name, std::move(image))) {
                error = file + ": cannot adopt ALC3: " + error;
                return false;
            }
            return true;
        };
        if (!load(collision, ".alc")) return false;
        // Only the persistent SP00 level has authored movement brushes.
        if (name == "Tutorial_p") {
            me_volume_key(id.key);
            if (!load(volumes, ".volumes.alc")) return false;
        }
        levels_.push_back(name);
    }
    if (levels_.size() != 7 || levels_.front() != "Tutorial_p") {
        error = "incomplete SP00 level closure";
        return false;
    }
    if (!world.adopt_levels(levels_, &error)) return false;
    for (const auto& package : lk.packages()) package->release_bytes();

    set_collision_world(&collision);
    world.register_natives();
    register_engine_actor_natives(*runtime_.vm, world);
    register_kismet_natives(*runtime_.vm, world);
    return true;
}

GameStartup MeWorld::start() {
    if (collision_world() != &collision || player_ || world.kismet()->initialized())
        throw std::logic_error("expected a prepared world before Kismet startup");
    player_ = std::make_unique<LocalPlayer>(world, *runtime_.vm);
    return start_game(world, *runtime_.vm, "?Name=Player", player_.get());
}

}  // namespace amr
