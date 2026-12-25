// A mover whose mesh Kismet changes has the collision of the new mesh (PC 0x00be5380: out of the level and in again).
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <random>

#include "core/actor_collision.h"
#include "core/collision.h"
#include "core/level_collision.h"
#include "core/me_mesh_bodies.h"
#include "core/movement.h"
#include "me_one_map.h"
#include "temp_dir.h"
#include "test.h"

using namespace amr;

namespace {

std::string packages_with(const std::string& level) {
    const char *plain = std::getenv("ME_CAMPAIGN_PLAIN"), *root = std::getenv("ME_CAMPAIGN_DATA_ROOT");
    for (const std::string& folder : {std::string(plain ? plain : ""), root ? std::string(root) + "/plain" : std::string()})
        if (!folder.empty() && std::filesystem::exists(folder + "/" + level + ".upk")) return folder;
    return {};
}

struct Tally { int swaps = 0, casts = 0, hits = 0, other = 0, wrong = 0; };

// Gives each actor each of its meshes through the native of the game. After each one the cooked level must answer like
// a level cooked as it stands now.
Tally wear_everything(const std::string& level, size_t actors_wanted) {
    Tally tally;
    Map map(level, std::getenv("ME_SP01_DATA"), packages_with(level));
    auto& w = *map.world;
    auto& lk = map.rt.linker;
    amrtest::TempDir dir("me-worn-XXXXXX");
    LevelCollisionIdentity id;
    std::string why;
    CHECK(level_collision_identity(lk, level, "", &id, &why, nullptr, 3));
    const auto path = dir.path + "/" + level + ".alc";
    CollisionGeometry cooked;
    CHECK(cooked.cook_level_instanced(path, lk, level, id.key, id.sources, &why));
    auto loaded = std::make_unique<CollisionGeometry>();
    CHECK(loaded->load_level_cooked(path, lk, id.key, id.sources, &why, 3));
    if (!why.empty()) std::printf("    %s\n", why.c_str());
    CHECK(cooked.same_triangles(*loaded, &why));
    set_level_collision_world(std::make_unique<LevelCollisionWorld>());
    CHECK(level_collision_world()->adopt(level, std::move(loaded)));

    me::MeshChoices choices;
    for (size_t i = 0; i < lk.packages().size(); ++i)
        if (lk.packages()[i]->name() == level) me::add_mesh_choices(lk.package_exports(i), choices);
    std::vector<Object*> actors;
    for (const auto& [actor, meshes] : choices)
        if (w.get_bool(const_cast<Object*>(actor), "bCollideActors")) actors.push_back(const_cast<Object*>(actor));
    std::sort(actors.begin(), actors.end(), [](auto* a, auto* b) { return a->export_index < b->export_index; });
    CHECK_EQ(actors.size(), actors_wanted);
    std::mt19937 random(7);
    for (auto* actor : actors) {
        auto* component = w.get_object(actor, "StaticMeshComponent");
        for (auto* mesh : choices[actor]) {
            w.event_parms(component, "SetStaticMesh", [&](Function* fn, uint8_t* to) {
                for (auto* p : fn->own_props)
                    if ((p->prop_flags & CPF_Parm) && !(p->prop_flags & CPF_ReturnParm) && p->pk == PropKind::Object)
                        std::memcpy(to + p->offset, &mesh, sizeof mesh);
            });
            CHECK(w.get_object(component, "StaticMesh") == mesh);
            ++tally.swaps;
            // Cooked anew, the mesh of now is the one of the package.
            CollisionGeometry fresh, now;
            CHECK(fresh.cook_level_instanced(path, lk, level, id.key, id.sources, &why));
            CHECK(now.load_level_cooked(path, lk, id.key, id.sources, &why, 3));
            Vec3 lo{}, hi{};
            const bool there = level_collision_world()->component_box(component, &lo, &hi);
            if (!there) { lo = hi = w.get_vec(actor, "Location"); }
            for (int i = 0; i < 400; ++i) {
                const auto in = [&](float a, float b) { return std::uniform_real_distribution<float>(a - 100, b + 100)(random); };
                const Vec3 from{in(lo.x, hi.x), in(lo.y, hi.y), in(lo.z, hi.z)}, to{in(lo.x, hi.x), in(lo.y, hi.y), in(lo.z, hi.z)};
                const Vec3 extent = i & 1 ? Vec3{30, 30, 86} : Vec3{};
                const auto ours = level_collision_world()->trace(from, to, extent, component);
                const auto plain = now.line_trace(from, to, extent, component);
                ++tally.casts;
                tally.hits += plain.hit;
                tally.wrong += ours.hit != plain.hit || ours.time != plain.time || std::memcmp(&ours.normal, &plain.normal, sizeof ours.normal);
                tally.other += there != now.component_box(component, &lo, &hi);
            }
        }
    }
    uninstall_level_collision();
    std::printf("    %s: %zu actors, %d changes, %d casts, %d hits, %d wrong, %d boxes wrong\n", level.c_str(), actors.size(), tally.swaps, tally.casts, tally.hits, tally.wrong, tally.other);
    return tally;
}

}  // namespace

TEST(me_worn_mesh_gives_its_collision) {
    if (!std::getenv("ME_SP01_DATA") || packages_with("Subway_Train_Spt").empty() || packages_with("Subway_Roof_Spt").empty()) {
        amrtest::skip("requires ME_SP01_DATA, and ME_CAMPAIGN_PLAIN or ME_CAMPAIGN_DATA_ROOT with chapter 4");
        return;
    }
    const auto train = wear_everything("Subway_Train_Spt", 4), roof = wear_everything("Subway_Roof_Spt", 3);
    CHECK(train.hits > 1000);
    CHECK_EQ(train.wrong, 0);
    CHECK_EQ(roof.wrong, 0);
    CHECK_EQ(train.other + roof.other, 0);
}
