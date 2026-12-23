// Collision unit tests: synthetic triangles and boxes over the BVH and the
// UE3-style line/box/point queries. The real level probe is amr_collision.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

#include "core/collision_instanced.h"
#include "hull_reference.h"
#include <random>
#include "pkg_builder.h"

#include "core/collision.h"
#include "core/level_collision.h"
#include "core/linker.h"
#include "core/me_placement.h"
#include "core/me_runtime.h"
#include "core/mesh.h"
#include "core/world.h"
#include "temp_dir.h"
#include "test.h"

using namespace amr;

namespace {

Vec3 v(float x, float y, float z) { return Vec3{x, y, z}; }

}  // namespace

// Optional GOG 41238 fixture: expanded boot packages and the Plaza checkpoint
// set from me_sp01_graph.py. Keep retail bytes out of the public unit suite.
TEST(collision_flight_plaza_mesh_lightmaps_and_alc3) {
    const char* plain = std::getenv("ME_PLAZA_PLAIN");
    if (!plain) return;
    MeRuntime runtime;
    auto& lk = runtime.linker;
    std::string why;
    const std::vector<std::string> levels{
        "Escape_p", "Escape_bac", "Escape_Ext_Lgts", "Escape_St1-Plaza_Slc",
        "Escape_St1-Plaza_Spt", "Escape_St1-Plaza_Aud", "Escape_St1-Plaza_Slc_Lgts",
        "Escape_Plaza", "Escape_Plaza_Spt", "Escape_Plaza_Art", "Escape_Plaza_Aud",
        "Escape_Plaza_LW", "Escape_Plaza_Bac", "Escape_Plaza_Lgts", "Edge_SB02_Mus", "Escape_LookAt"};
    std::vector<std::string> packages{"Core", "Engine", "GameFramework", "Ts", "Tp",
                                      "TdGame", "TdSharedContent", "TdSpContent"};
    packages.insert(packages.end(), levels.begin(), levels.end());
    for (const auto& name : packages) {
        auto pkg = Package::load_file(std::string(plain) + "/" + name + ".upk", &why);
        CHECK(pkg);
        if (!pkg) return;
        lk.add_package(std::move(pkg));
    }
    CHECK(lk.link());
    CHECK(instantiate_all(lk, &runtime.instances));
    Vm vm(lk);
    vm.register_core_natives();
    World world(lk, vm);
    instance_me_meshes(world);
    CHECK(world.adopt_levels(levels, &why));
    CollisionGeometry collision;
    size_t found = 0;
    for (auto* component : lk.objects()) {
        if (!component || !component->package || component->package->name() != "Escape_Plaza" ||
            !component->cls || component->cls->name != names().make("StaticMeshComponent") ||
            !me_placed_actor(component->outer)) continue;
        auto* asset = world.get_object(component, "StaticMesh");
        if (!asset || asset->package != component->package) continue;
        const auto id = asset->export_index + 1;
        if (id != 9831 && id != 9846 && id != 9853) continue;
        found |= id == 9831 ? 1 : id == 9846 ? 2 : 4;
        RenderMesh mesh;
        CHECK(load_static_mesh(lk, asset, &mesh, &why));
        if (!mesh.ok) continue;
        CHECK_EQ(mesh.vertices.size(), id == 9831 ? 2923u : id == 9846 ? 1155u : 1298u);
        CHECK_EQ(mesh.indices.size(), 3u * (id == 9831 ? 2550u : id == 9846 ? 980u : 1032u));
        CHECK_EQ(mesh.lightmap_channel, 0);
        CHECK_EQ(mesh.num_tex_coords, 2u);
        for (const auto& v : mesh.vertices) {
            CHECK(v.u >= 0 && v.u <= 1 && v.v >= 0 && v.v <= 1);
            CHECK(std::isfinite(v.u2) && std::isfinite(v.v2));
        }
        std::vector<MeLightMap> maps;
        CHECK(read_me_lightmaps(lk, component, &maps, &why));
        CHECK_EQ(maps.size(), id == 9831 ? 1u : 4u);
        if (!maps.empty()) {
            CHECK(maps[0].type == (id == 9846 ? MeLightMap::Type::Vertex : MeLightMap::Type::Atlas));
            if (id == 9846) CHECK_EQ(maps[0].directional.size(), mesh.vertices.size());
        }
        CHECK(collision.replace_static_mesh(lk, component));
    }
    CHECK_EQ(found, 7u);
    amrtest::TempDir dir("me-plaza-XXXXXX");
    const auto path = dir.path + "/Escape_Plaza.alc";
    LevelCollisionIdentity id;
    CHECK(level_collision_identity(lk, "Escape_Plaza", "", &id, &why, nullptr, 3));
    CollisionGeometry cooked, loaded;
    CHECK(cooked.cook_level_instanced(path, lk, "Escape_Plaza", id.key, id.sources, &why));
    CHECK_EQ(cooked.stats().missing_meshes, 0u);
    CHECK_EQ(cooked.stats().bad_exports, 0u);
    CHECK_EQ(cooked.stats().mesh_triangles, 167071u);
    CHECK(loaded.load_level_cooked(path, lk, id.key, id.sources, &why, 3));
    CHECK(cooked.same_triangles(loaded, &why));
}

TEST(collision_ray_hits_triangle) {
    CollisionGeometry g;
    g.add_triangle(v(-1, -1, 0), v(1, -1, 0), v(0, 1, 0));
    g.finalize();
    const CollisionHit h = g.line_trace(v(0, 0, 10), v(0, 0, -10));
    CHECK(h.hit);
    CHECK_NEAR(h.time, 0.5, 1e-4);
    CHECK_NEAR(h.location.x, 0.0, 1e-4);
    CHECK_NEAR(h.location.y, 0.0, 1e-4);
    CHECK_NEAR(h.location.z, 0.0, 1e-4);
    CHECK_NEAR(h.normal.z, 1.0, 1e-4);
    CHECK(h.source == CollisionSource::Synthetic);
}

TEST(collision_ray_returns_nearest_triangle) {
    CollisionGeometry g;
    g.add_triangle(v(-10, -10, 0), v(10, -10, 0), v(0, 10, 0));
    g.add_triangle(v(-10, -10, 5), v(10, -10, 5), v(0, 10, 5));
    g.finalize();
    const CollisionHit h = g.line_trace(v(0, 0, 10), v(0, 0, -10));
    CHECK(h.hit);
    CHECK_NEAR(h.location.z, 5.0, 1e-4);
    CHECK_NEAR(h.time, 0.25, 1e-4);
}

TEST(collision_ray_misses_outside_triangle) {
    CollisionGeometry g;
    g.add_triangle(v(-1, -1, 0), v(1, -1, 0), v(0, 1, 0));
    g.finalize();
    CHECK(!g.line_trace(v(10, 10, 10), v(10, 10, -10)).hit);
}

TEST(collision_ray_stops_at_segment_end) {
    CollisionGeometry g;
    g.add_triangle(v(-1, -1, 0), v(1, -1, 0), v(0, 1, 0));
    g.finalize();
    CHECK(!g.line_trace(v(0, 0, 10), v(0, 0, 1)).hit);
}

TEST(collision_box_sweep_hits_triangle_surface) {
    CollisionGeometry g;
    g.add_triangle(v(-4, -4, 0), v(4, -4, 0), v(0, 4, 0));
    g.finalize();
    const CollisionHit h = g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0.5f, 0.5f, 0.5f));
    CHECK(h.hit);
    // The box centre stops half an extent above the plane: z = 0.5.
    CHECK_NEAR(h.location.z, 0.5, 1e-3);
    CHECK_NEAR(h.normal.z, 1.0, 1e-4);
}

TEST(collision_box_sweep_side_hit) {
    CollisionGeometry g;
    // A vertical wall at x = 0 facing -X.
    g.add_triangle(v(0, -4, 0), v(0, 4, 0), v(0, 0, 4));
    g.finalize();
    const CollisionHit h = g.line_trace(v(-10, 0, 1), v(10, 0, 1), v(0.5f, 0.5f, 0.5f));
    CHECK(h.hit);
    CHECK_NEAR(h.location.x, -0.5, 1e-3);
    CHECK_NEAR(std::fabs(h.normal.x), 1.0, 1e-4);
}

TEST(collision_point_check_inside_and_outside) {
    CollisionGeometry g;
    g.add_triangle(v(-1, -1, 0), v(1, -1, 0), v(0, 1, 0));
    g.finalize();
    CHECK(g.point_check(v(0, 0, 0), v(0, 0, 0)));
    CHECK(!g.point_check(v(0, 0, 2), v(0.1f, 0.1f, 0.1f)));
    CHECK(g.point_check(v(0, 0, 0.05f), v(0.1f, 0.1f, 0.1f)));
    CollisionHit h;
    CHECK(g.point_check(v(0, 0, 0), v(0, 0, 0), &h));
    CHECK(h.hit);
    CHECK_NEAR(h.normal.z, 1.0, 1e-4);
}

TEST(collision_box_primitive) {
    CollisionGeometry g;
    g.add_box(v(0, 0, 0), v(1, 1, 1));
    g.finalize();
    CHECK_EQ(g.triangle_count(), size_t(12));
    const CollisionHit h = g.line_trace(v(0, 0, 5), v(0, 0, -5));
    CHECK(h.hit);
    CHECK_NEAR(h.location.z, 1.0, 1e-4);
    CHECK_NEAR(h.normal.z, 1.0, 1e-4);
    CHECK(g.point_check(v(0.9f, 0.9f, 0.9f), v(0.2f, 0.2f, 0.2f)));
    CHECK(!g.point_check(v(1.3f, 0.0f, 0.0f), v(0.1f, 0.1f, 0.1f)));
}

TEST(collision_flags_filter_zero_and_nonzero_extent) {
    CollisionGeometry g;
    g.add_triangle(v(-2, -2, 0), v(2, -2, 0), v(0, 2, 0), nullptr, nullptr,
                   CollisionSource::Synthetic, true, false);
    g.finalize();
    CHECK(g.line_trace(v(0, 0, 10), v(0, 0, -10)).hit);
    CHECK(!g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0.2f, 0.2f, 0.2f)).hit);
    CHECK(g.point_check(v(0, 0, 0), v(0, 0, 0)));
    CHECK(!g.point_check(v(0, 0, 0), v(0.2f, 0.2f, 0.2f)));
}

TEST(collision_bvh_many_triangles) {
    CollisionGeometry g;
    for (int i = 0; i < 40; ++i) {
        const float z = float(i) * 2.0f;
        g.add_triangle(v(-5, -5, z), v(5, -5, z), v(0, 5, z));
    }
    g.finalize();
    CHECK_EQ(g.triangle_count(), size_t(40));
    const CollisionHit h = g.line_trace(v(0, 0, 100), v(0, 0, -1));
    CHECK(h.hit);
    CHECK_NEAR(h.location.z, 78.0, 1e-3);
}

TEST(collision_empty_world_misses) {
    CollisionGeometry g;
    g.finalize();
    CHECK(!g.line_trace(v(0, 0, 10), v(0, 0, -10)).hit);
    CHECK(!g.point_check(v(0, 0, 0), v(1, 1, 1)));
}

TEST(collision_degenerate_triangle_is_ignored) {
    CollisionGeometry g;
    g.add_triangle(v(0, 0, 0), v(1, 0, 0), v(2, 0, 0));
    g.finalize();
    CHECK_EQ(g.triangle_count(), size_t(0));
}

TEST(collision_component_filter) {
    CollisionGeometry g;
    Object a, b, c;
    g.add_triangle(v(-5, -5, 5), v(5, -5, 5), v(0, 5, 5), &a, &a);
    g.add_triangle(v(-5, -5, 2), v(5, -5, 2), v(0, 5, 2), &a, &b);
    g.finalize();
    const CollisionHit all = g.line_trace(v(0, 0, 10), v(0, 0, -10));
    CHECK(all.hit);
    CHECK_NEAR(all.location.z, 5.0, 1e-4);
    const CollisionHit only_b = g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0, 0, 0), &b);
    CHECK(only_b.hit);
    CHECK_NEAR(only_b.location.z, 2.0, 1e-4);
    CHECK(only_b.component == &b);
    CHECK(!g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0, 0, 0), &c).hit);
}

TEST(collision_vertex_pool_merges_exact_duplicates) {
    CollisionGeometry g;
    g.add_triangle(v(-1, -1, 0), v(1, -1, 0), v(0, 1, 0));
    g.add_triangle(v(1, -1, 0), v(3, -1, 0), v(0, 1, 0));
    g.finalize();
    CHECK_EQ(g.triangle_count(), size_t(2));
    // Two shared corners: six references resolve to four positions.
    CHECK_EQ(g.stats().vertices, size_t(4));
    CHECK_EQ(g.stats().triangles, size_t(2));
    CHECK(g.stats().bytes > 0);
    const CollisionHit h = g.line_trace(v(0, 0, 10), v(0, 0, -10));
    CHECK(h.hit);
    CHECK_NEAR(h.location.z, 0.0, 1e-4);
}

TEST(collision_groups_share_owner_fields) {
    CollisionGeometry g;
    Object actor, comp_a, comp_b;
    g.add_triangle(v(-5, -5, 0), v(5, -5, 0), v(0, 5, 0), &actor, &comp_a);
    g.add_triangle(v(-5, -5, 2), v(5, -5, 2), v(0, 5, 2), &actor, &comp_a);
    g.add_triangle(v(-5, -5, 4), v(5, -5, 4), v(0, 5, 4), &actor, &comp_b);
    g.finalize();
    CHECK_EQ(g.stats().groups, size_t(2));
    const CollisionHit h = g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0, 0, 0), &comp_b);
    CHECK(h.hit);
    CHECK_NEAR(h.location.z, 4.0, 1e-4);
    CHECK(h.actor == &actor);
    CHECK(h.component == &comp_b);
    CHECK_EQ(h.triangle, int32_t(2));
}

TEST(collision_normal_filter_and_backface_cull) {
    CollisionGeometry g;
    // A ceiling wound downward (normal -Z) above a +Z floor.
    g.add_triangle(v(-5, 5, 5), v(5, 5, 5), v(0, -5, 5));
    g.add_triangle(v(-5, -5, 0), v(5, -5, 0), v(0, 5, 0));
    g.finalize();
    const CollisionHit all = g.line_trace(v(0, 0, 10), v(0, 0, -10));
    CHECK(all.hit);
    CHECK_NEAR(all.location.z, 5.0, 1e-4);
    CHECK(all.normal.z < -0.9f);
    // A floor query only accepts normals above WalkableFloorZ (0.7).
    const CollisionHit floor = g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0, 0, 0), nullptr, 0.7f);
    CHECK(floor.hit);
    CHECK_NEAR(floor.location.z, 0.0, 1e-4);
    CHECK(floor.normal.z > 0.9f);
    // The pawn sweeps cull a surface the move points away from: from below,
    // the +Z floor is a backface, so a culled upward trace misses it.
    CHECK(g.line_trace(v(0, 0, -1), v(0, 0, 1)).hit);
    CHECK(!g.line_trace(v(0, 0, -1), v(0, 0, 1), v(0, 0, 0), nullptr, -2.0f, true).hit);
}

TEST(collision_live_actor_and_component_enable_flags) {
    // A disabled component can retain both extent flags. It must neither block
    // motion nor steal the nearest trace/point result from the real floor.
    Class actor_class, component_class;
    Property actor_enable, component_enable;
    actor_enable.name = names().make("bCollideActors");
    component_enable.name = names().make("CollideActors");
    for (auto* p : {&actor_enable, &component_enable}) {
        p->pk = PropKind::Bool; p->bool_mask = 4; p->elem_size = 4;
    }
    actor_class.own_props = {&actor_enable};
    component_class.own_props = {&component_enable};
    uint32_t actor_flags = 4, component_flags = 0;
    Object actor, component;
    actor.cls = &actor_class; actor.props = reinterpret_cast<uint8_t*>(&actor_flags);
    component.cls = &component_class; component.props = reinterpret_cast<uint8_t*>(&component_flags);
    CollisionGeometry g;
    g.add_box(v(0, 0, 5), v(2, 2, 1), &actor, &component);
    g.add_triangle(v(-10, -10, 0), v(10, -10, 0), v(0, 10, 0));
    g.finalize();
    auto ray = [&] { return g.line_trace(v(0, 0, 10), v(0, 0, -10)); };
    auto box = [&] { return g.line_trace(v(0, 0, 10), v(0, 0, -10), v(.2f, .2f, .2f)); };
    CHECK(ray().component == nullptr);
    // An explicit component line check bypasses broadphase eligibility.
    CHECK(g.line_trace(v(0, 0, 10), v(0, 0, -10), v(0, 0, 0), &component).component == &component);
    CHECK_NEAR(ray().location.z, 0, .001);
    CHECK(box().component == nullptr);
    CHECK(!g.point_check(v(0, 0, 6), v(.2f, .2f, .2f)));
    // No geometry rebuild: live collision changes must immediately apply.
    component_flags = 4;
    CHECK(ray().component == &component);
    CHECK(box().component == &component);
    CHECK(g.point_check(v(0, 0, 6), v(.2f, .2f, .2f)));
    actor_flags = 0;
    CHECK(g.line_trace(v(0, 0, 10), v(0, 0, -10), v(.2f, .2f, .2f), &component).actor == &actor);
    CHECK(ray().component == nullptr);
    CHECK(box().component == nullptr);
    CHECK(!g.point_check(v(0, 0, 6), v(.2f, .2f, .2f)));
    actor_flags = 4;
    CHECK(ray().actor == &actor);
    // A disabled owner must not leak its component into a multi-hit
    // query. Neighbouring packed bits cannot enable either gate.
    for (uint32_t flags : {8u, 12u, 8u, 4u}) {
        actor_flags = flags;
        std::vector<CollisionHit> hits;
        LineTraceQuery query;
        query.hits = &hits;
        const auto best = g.line_trace(v(0,0,10), v(0,0,-10), {}, nullptr,
                                       -2.f, false, SweepContact::Any, nullptr, &query);
        CHECK_EQ(hits.size(), (flags & 4) ? 2u : 1u);
        const auto single = ray();
        CHECK(best.actor == single.actor);
        CHECK(best.component == single.component);
        CHECK_EQ(best.triangle, single.triangle);
        CHECK_EQ(best.time, single.time);
        CHECK_EQ(best.normal.z, single.normal.z);
    }
}

TEST(collision_initial_edge_overlap_uses_minkowski_exit_normal) {
    CollisionGeometry g;
    // Face normal -Y, but the box overlaps through the triangle's left edge.
    g.add_triangle(Vec3{0,0,-10}, Vec3{10,0,-10}, Vec3{0,0,10});
    g.finalize();
    const Vec3 start{-.9f,0,0}, extent{1,1,1};
    auto escape = g.line_trace(start, Vec3{-2,.1f,0}, extent, nullptr,-2,true);
    CHECK(!escape.hit); // leaving the expanded edge despite facing into -Y
    auto inward = g.line_trace(start, Vec3{.2f,.1f,0}, extent, nullptr,-2,true);
    CHECK(inward.hit);
    CHECK_EQ(inward.time, 0.f);
    CHECK_NEAR(inward.normal.x, -1.f, 1e-6f);
    CHECK_NEAR(inward.normal.y, 0.f, 1e-6f);
    // Staying tangent to the edge must not authorize entering the face.
    auto tangent = g.line_trace(start, Vec3{-.9f,.1f,0}, extent, nullptr,-2,true);
    CHECK(tangent.hit);
    CHECK_NEAR(tangent.normal.y, -1.f, 1e-6f);
}

TEST(collision_flush_against_a_jamb_edge_slides_along_it) {
    // A wall face in the plane y=0 for x <= 0 (BlockingVolume_11's door jamb).
    // The box stands in the doorway with its -x face exactly on the jamb edge
    // (centre x=1, extent 1) and its y range across the face plane, which is the
    // state every slide along the wall ends in. Moving along the edge must not
    // touch the wall; only a move that heads past the edge may block.
    CollisionGeometry g;
    g.add_triangle(Vec3{-10,0,-10}, Vec3{0,0,-10}, Vec3{0,0,10});
    g.finalize();
    const Vec3 start{1,0,0}, extent{1,1,1};
    for (const float dy : {5.f, -5.f}) {
        const CollisionHit along = g.line_trace(start, Vec3{1, dy, 0}, extent, nullptr, -2, true);
        CHECK(!along.hit);  // along the jamb edge, the box never enters the wall
    }
    const CollisionHit jamb = g.line_trace(start, Vec3{-4, 5, 0}, extent, nullptr, -2, true);
    CHECK(jamb.hit);  // past the edge and into the wall
    CHECK_EQ(jamb.time, 0.f);
    CHECK_NEAR(jamb.normal.x, 1.f, 1e-6f);
    CHECK_NEAR(jamb.normal.y, 0.f, 1e-6f);
}

TEST(collision_empty_streamed_level_preserves_resident_bvh) {
    CollisionGeometry g;
    for (int i = 0; i < 20; ++i)
        g.add_triangle(v(-10, -10, float(i)), v(10, -10, float(i)), v(0, 10, float(i)));
    g.finalize();
    const auto before = g.line_trace(v(0, 0, 30), v(0, 0, -10));
    const auto bytes = g.stats().bytes;
    Linker lk; std::string why;
    CHECK(g.append_level(lk, "Empty", &why));
    const auto after = g.line_trace(v(0, 0, 30), v(0, 0, -10));
    CHECK_EQ(before.time, after.time); CHECK_EQ(before.triangle, after.triangle);
    CHECK_EQ(bytes, g.stats().bytes);
}

TEST(collision_repeat_floor_sweep_rechecks_filters_delta_and_reloaded_level) {
    amrtest::TempDir dir("amr-collision-repeat-XXXXXX");
    const auto path = dir.path + "/floor.alc";
    const std::vector<uint8_t> key{1,2,3,4,5,6,7,8};
    LevelCollisionWorld world;
    Linker linker;
    auto load = [&](float z) {
        CollisionGeometry flat;
        flat.add_triangle({-20,-20,z}, {20,-20,z}, {0,20,z});
        flat.finalize();
        std::string error;
        CHECK(flat.save_level_instanced(path, linker, key, {}, &error));
        auto level = std::make_unique<CollisionGeometry>();
        CHECK(level->load_level_cooked(path, linker, key, {}, &error, 3));
        CHECK(world.adopt("floor", std::move(level)));
    };
    bool enabled = true;
    int calls = 0;
    CollisionActorFilter gate = [&](const Object*) { ++calls; return enabled; };
    LineTraceQuery query;
    query.filter = &gate;
    auto drop = [&](float dz, float height, float min_z) {
        const Vec3 delta{0,0,dz};
        return world.trace({0,0,10}, {0,0,10}, {1,1,height}, nullptr, min_z, true,
                           SweepContact::Blocking, &delta, &query);
    };
    load(0.f);
    const auto first = drop(-20, 1, .6f);
    CHECK(first.hit);
    CHECK_EQ(first.time, drop(-20, 1, .6f).time);
    CHECK_EQ(calls, 2);
    enabled = false;
    CHECK(!drop(-20, 1, .6f).hit);
    enabled = true;
    CHECK(!drop(-20, 1, 1.1f).hit);
    CHECK_EQ(drop(-10, 1, .6f).time, first.time * 2);
    CHECK(drop(-20, 2, .6f).time < first.time);
    CHECK_EQ(drop(-20, 1, .6f).time, first.time);
    world.drop("floor");
    CHECK(!drop(-20, 1, .6f).hit);
    load(4.f);
    const auto second = drop(-20, 1, .6f);
    CHECK(second.hit && second.time < first.time);
    CHECK_EQ(drop(-20, 1, .6f).time, second.time);
}

TEST(collision_nearby_leaves_match_full_walk_with_live_base_and_streaming) {
    amrtest::TempDir dir("amr-moving-floor-XXXXXX");
    const auto source = dir.path + "/Lift.upk";
    const auto path = dir.path + "/floor.alc";
    const std::vector<uint8_t> key{1,2,3,4,5,6,7,8};
    amrtest::PkgBuilder pkg;
    const int core = pkg.import("Core", "Package", 0, "Core");
    const int object = pkg.import("Core", "Class", core, "Object");
    pkg.add_export(object, 0, 0, "Lift");
    pkg.add_export(object, 0, 1, "Component");
    const auto data = pkg.build();
    std::ofstream(source, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), data.size());

    Linker linker;
    std::string error;
    linker.add_package(Package::load_file(source, &error));
    CHECK(linker.link());
    auto* package = linker.packages().front().get();
    auto* actor = linker.resolve(package, 1);
    auto* component = linker.resolve(package, 2);
    Class mover;
    mover.name = names().make("InterpActor");
    Property location;
    location.name = names().make("Location");
    location.pk = PropKind::Struct;
    location.elem_size = sizeof(Vec3);
    mover.own_props = {&location};
    Vec3 pose{512,0,4};
    actor->cls = &mover;
    actor->props = reinterpret_cast<uint8_t*>(&pose);
    LevelCollisionWorld world;
    auto load = [&](float z, int copies) {
        CollisionGeometry flat;
        // The mover is authored outside the short-sweep window.
        alc3::Cook cook;
        const alc3::LocalTriangle lift{{{-8,-8,0}, {8,-8,0}, {0,8,0}}, CollisionSource::StaticMesh};
        cook.meshes.push_back({lift});
        cook.placements.push_back({0, 1, 0, {1,0,0, 0,1,0, 0,0,1, 512,0,4}, {1,1,1}});
        flat.add_triangle({504,-8,4}, {520,-8,4}, {512,8,4}, actor, component, lift.source);
        // Coincident faces test rank ties. The dense variant overflows the
        // bounded leaf list and must take the full traversal.
        for (int i = -32; i <= 32; ++i) {
            const float x = float(i * 16);
            for (int j = 0; j < copies; ++j)
                flat.add_triangle({x-9,-9,z}, {x+9,-9,z}, {x,9,z});
        }
        flat.finalize();
        const std::vector<std::string> sources{package->name()};
        CHECK(flat.save_level_instanced(path, linker, key, sources, &error, &cook));
        auto level = std::make_unique<CollisionGeometry>();
        CHECK(level->load_level_cooked(path, linker, key, sources, &error, 3));
        CHECK(world.adopt("floor", std::move(level)));
    };
    auto compare = [&](float x, float dx) {
        const Vec3 from{x,0,12}, to{x+dx,0,-8}, extent{2,2,1};
        const auto expected = world.level("floor")->line_trace(from, to, extent, nullptr, .6f, true,
                                                               SweepContact::Blocking);
        const auto hit = world.trace(from, to, extent, nullptr, .6f, true, SweepContact::Blocking);
        CHECK_EQ(hit.hit, expected.hit);
        CHECK_EQ(hit.triangle, expected.triangle);
        CHECK_EQ(hit.mesh_triangle, expected.mesh_triangle);
        CHECK(hit.actor == expected.actor && hit.component == expected.component);
        CHECK(!std::memcmp(&hit.time, &expected.time, sizeof(float)));
        CHECK(!std::memcmp(&hit.depth, &expected.depth, sizeof(float)));
        CHECK(!std::memcmp(&hit.location, &expected.location, sizeof(Vec3)));
        CHECK(!std::memcmp(&hit.normal, &expected.normal, sizeof(Vec3)));
        return hit;
    };
    load(0, 2);
    const auto floor = compare(0, 0);
    CHECK(floor.hit && floor.actor == nullptr);
    for (int i = -160; i <= 160; ++i) compare(i * .75f, (i % 7) * .5f);
    pose = {0,0,4};
    CHECK(compare(0, 0).actor == actor);
    pose.z = -4;
    CHECK_EQ(compare(0, 0).time, floor.time);
    world.drop("floor");
    load(2, 32);
    CHECK(compare(0, 0).time < floor.time);
    compare(16, 1);
    actor->props = nullptr;
    actor->cls = nullptr;
}

TEST(collision_point_filter_keeps_searching_for_a_blocking_surface) {
    Object volume, floor;
    CollisionGeometry g;
    g.add_box({0, 0, 0}, {1, 4, 4}, &volume);
    g.add_box({0, 0, -1}, {4, 4, 1}, &floor);
    g.finalize();
    const CollisionActorFilter filter = [&](const Object* actor) { return actor != &volume; };
    const Vec3 extent{.2f, .2f, .2f};
    CHECK(g.point_check({1, 0, 2}, extent));
    CHECK(!g.point_check({1, 0, 2}, extent, nullptr, false, &filter));
    CollisionHit hit;
    CHECK(g.point_check({1, 0, 0}, extent, &hit, false, &filter));
    CHECK(hit.actor == &floor);
}

// Boxes with a leaning top, swept from outside. The reference (tests/unit/hull_reference.h) clips the sweep against the
// whole hull like the PC. Ours goes triangle by triangle and must give the same time and the same side.
// Box-like hulls of eight corners, cooked and loaded like the brushes of a level. Hull i stands at x = 1024 i.
struct HullLevel {
    amrtest::TempDir dir{"amr-hull-sweep-XXXXXX"};
    Linker linker;
    CollisionGeometry level;
    std::vector<hull_reference::Hull> hulls;
    std::vector<std::vector<std::array<Vec3, 3>>> shapes;

    static hull_reference::V v(const Vec3& p) { return {p.x, p.y, p.z}; }

    explicit HullLevel(const std::vector<std::array<Vec3, 8>>& corners) {
        namespace hr = hull_reference;
        const auto source = dir.path + "/Hull.upk", path = dir.path + "/hull.alc";
        const std::vector<uint8_t> key{1,2,3,4,5,6,7,8};
        amrtest::PkgBuilder pkg;
        const int core = pkg.import("Core", "Package", 0, "Core");
        const int object = pkg.import("Core", "Class", core, "Object");
        pkg.add_export(object, 0, 0, "Volume");
        pkg.add_export(object, 0, 1, "Component");
        const auto data = pkg.build();
        std::ofstream(source, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), data.size());
        std::string error;
        linker.add_package(Package::load_file(source, &error));
        CHECK(linker.link());
        auto* package = linker.packages().front().get();
        auto* actor = linker.resolve(package, 1);
        auto* component = linker.resolve(package, 2);
        // The PC shape rules follow the version of the package.
        auto& summary = const_cast<PackageSummary&>(package->summary());
        summary.version = 536;
        summary.licensee = 43;
        CollisionGeometry flat;
        alc3::Cook cook;
        for (size_t i = 0; i < corners.size(); ++i) {
            const auto& p = corners[i];
            const float at = i * 1024.f;
            constexpr int quads[6][4] = {{0,2,3,1}, {4,5,7,6}, {0,1,5,4}, {2,6,7,3}, {0,4,6,2}, {1,3,7,5}};
            std::vector<alc3::LocalTriangle> mesh;
            auto& shape = shapes.emplace_back();
            auto& hull = hulls.emplace_back();
            for (const auto& c : p) hull.points.push_back(v(c));
            for (const auto& q : quads)
                for (const auto& t : {std::array<int, 3>{q[0], q[1], q[2]}, std::array<int, 3>{q[0], q[2], q[3]}}) {
                    mesh.push_back({{p[t[0]], p[t[1]], p[t[2]]}, CollisionSource::Brush});
                    shape.push_back({p[t[0]], p[t[1]], p[t[2]]});
                    hull.faces.push_back(hr::unit(hr::cross(v(p[t[1]]) - v(p[t[0]]), v(p[t[2]]) - v(p[t[0]]))));
                    for (int k = 0; k < 3; ++k) hull.edges.push_back(hr::unit(v(p[t[(k + 1) % 3]]) - v(p[t[k]])));
                    flat.add_triangle({p[t[0]].x + at, p[t[0]].y, p[t[0]].z}, {p[t[1]].x + at, p[t[1]].y, p[t[1]].z},
                                      {p[t[2]].x + at, p[t[2]].y, p[t[2]].z}, actor, component, CollisionSource::Brush);
                }
            cook.placements.push_back({uint32_t(i * 12), 12, uint32_t(i), {1,0,0, 0,1,0, 0,0,1, at,0,0}, {1,1,1}});
            cook.meshes.push_back(std::move(mesh));
        }
        flat.finalize();
        const std::vector<std::string> sources{package->name()};
        CHECK(flat.save_level_instanced(path, linker, key, sources, &error, &cook));
        CHECK(level.load_level_cooked(path, linker, key, sources, &error, 3));
    }
    SweepHit sweep(size_t hull, Vec3 from, Vec3 move, Vec3 extent) const {
        from.x += hull * 1024.f;
        return level.line_trace(from, {from.x + move.x, from.y + move.y, from.z + move.z}, extent, nullptr, -2.f, true,
                                SweepContact::Blocking, &move);
    }
};

TEST(collision_hull_sweep_matches_the_pc_line_check) {
    namespace hr = hull_reference;
    std::mt19937 rng(7);
    const auto pick = [&](float lo, float hi) { return lo + (hi - lo) * float(rng() >> 8) / float(1 << 24); };
    std::vector<std::array<Vec3, 8>> corners;
    for (int i = 0; i < 48; ++i) {
        // The top leans by a hair up to 60 degrees, the sides stand or lean inwards by up to 20.
        const float turn = pick(0, 6.28f), lean = i % 3 == 0 ? .015f : i % 3 == 1 ? pick(.05f, .4f) : pick(.4f, 1.7f);
        const float x = pick(20, 90), y = pick(20, 90), z = pick(170, 220), in = i % 2 ? pick(.8f, .97f) : 1.f;
        auto& p = corners.emplace_back();
        for (int k = 0; k < 8; ++k) {
            const float shrink = k & 4 ? in : 1.f, px = (k & 1 ? x : -x) * shrink, py = (k & 2 ? y : -y) * shrink;
            p[k] = {px * std::cos(turn) - py * std::sin(turn), px * std::sin(turn) + py * std::cos(turn),
                    k & 4 ? z + py * lean : -z};
        }
    }
    const HullLevel scene(corners);
    const auto& [hulls, shapes] = std::tie(scene.hulls, scene.shapes);
    const auto v = HullLevel::v;

    const Vec3 extent{30, 30, 90};
    int hits = 0, hit_or_not = 0, time = 0, side = 0, flush_time = 0;
    for (int i = 0; i < 80000; ++i) {
        const int at = int(rng() % hulls.size());
        const auto& t = shapes[at][rng() % 12];
        const auto n = hr::unit(hr::cross(v(t[1]) - v(t[0]), v(t[2]) - v(t[0])));
        float a = pick(0, 1), b = pick(0, 1);
        if (a + b > 1) a = 1 - a, b = 1 - b;
        const hr::V on = v(t[0]) + (v(t[1]) - v(t[0])) * a + (v(t[2]) - v(t[0])) * b;
        hr::V from = on + hr::V{pick(-32, 32), pick(-32, 32), pick(-92, 92)};
        const float reach = extent.x * (std::fabs(n.x) + std::fabs(n.y)) + extent.z * std::fabs(n.z);
        from = from + n * (reach + pick(.1f, 12) - hr::dot(n, from - on));
        const bool flush = i % 4 == 0;
        if (flush) {
            // Flush with a second face, like feet at the height of a ledge beside a wall.
            const auto& o = shapes[at][rng() % 12];
            const auto m = hr::unit(hr::cross(v(o[1]) - v(o[0]), v(o[2]) - v(o[0])));
            const auto along = m - n * hr::dot(m, n);
            const float size = hr::dot(along, along), out = extent.x * (std::fabs(m.x) + std::fabs(m.y)) + extent.z * std::fabs(m.z);
            if (size < .2f) continue;
            from = from + along * ((pick(-.004f, .004f) - (hr::dot(m, from - v(o[0])) - out)) / size);
        }
        const float speed = pick(1, 25), angle = pick(0, 6.28f);
        const hr::V move = i % 3 == 0 ? hr::V{0, 0, i % 2 ? 37.f : -37.f}
                                      : hr::V{speed * std::cos(angle), speed * std::sin(angle), i % 3 == 1 ? 0.f : pick(-25, 15)};
        const auto pc = hr::line_check(hulls[at], from, from + move, v(extent));
        if (pc.kind != hr::Hit::Entry && !(pc.kind == hr::Hit::Miss && pc.enter < -1e30f)) continue;
        const auto hit = scene.sweep(at, {from.x, from.y, from.z}, {move.x, move.y, move.z}, extent);
        const bool expected = pc.kind == hr::Hit::Entry && pc.time < 1.f;
        hits += expected;
        // Flush with a face the ride slack decides between hit and no hit.
        if (hit.hit != expected) hit_or_not += !flush;
        else if (expected && std::fabs(hit.time - pc.time) * std::sqrt(hr::dot(move, move)) > .1f) ++(flush ? flush_time : time);
        else if (expected && hr::dot(v(hit.normal), pc.normal) < .99985f) ++side;
    }
    std::printf("  %d hits of the PC, differences: hit %d, time %d, time beside a flush face %d, normal %d\n",
                hits, hit_or_not, time, flush_time, side);
    CHECK(hits > 10000);
    // What is left grazes an edge by less than the contact skin, or meets a face and an edge plane within .1 unit: the
    // PC then answers with either. The two earlier forms of the rule gave 1.8 and 2.1 percent.
    CHECK(hit_or_not * 1000 < hits);
    CHECK(time * 1000 < hits);
    CHECK(flush_time * 1000 < hits);
    CHECK(side * 100 < hits);
}

// A press like the one on the training wall that dropped the player. The hull beside her begins at the height of her feet
// and its underside leans by a hair. She meets the side, the underside is no floor.
TEST(collision_underside_at_foot_height_is_no_floor) {
    namespace hr = hull_reference;
    // Turned by 5 degrees. The underside falls by .0052 along the wall and by .0286 across it.
    const float c = std::cos(.0868f), si = std::sin(.0868f);
    std::array<Vec3, 8> p;
    for (int k = 0; k < 8; ++k) {
        const float x = k & 1 ? 300.f : -300.f, y = k & 2 ? 14.f : 0.f;
        p[k] = {x * c - y * si, x * si + y * c, k & 4 ? 143.f : -.0052f * x - .0286f * y};
    }
    const HullLevel scene({p});
    const Vec3 extent{30, 30, 90}, press{-37.f * si, 37.f * c, 0.f};
    int sides = 0, floors = 0;
    for (float x = -200; x <= 200; x += 5)
        for (float sunk = -.3f; sunk < .3f; sunk += .01f) {
            // The corner of the box is .06 in front of the side.
            const float away = 30.f * (c + si) + .06f;
            const Vec3 at{x * c + away * si, x * si - away * c, 90.f - .0052f * (x - 30.f) - sunk};
            const auto pc = hr::line_check(scene.hulls[0], HullLevel::v(at), HullLevel::v({at.x + press.x, at.y + press.y, at.z}),
                                           HullLevel::v(extent));
            CHECK(pc.kind == hr::Hit::Entry && std::fabs(pc.normal.z) < .1f);
            const auto hit = scene.sweep(0, at, press, extent);
            CHECK(hit.hit);
            ++sides;
            floors += hit.normal.z > .1f;
        }
    std::printf("  %d sides on the PC, %d floors here\n", sides, floors);
    CHECK(sides > 3000);
    CHECK_EQ(floors, 0);
}

// A shutter that comes down through a crouched player. Past its middle and on the way out she may go on.
TEST(collision_box_leaves_a_closing_door_by_the_nearer_side) {
    namespace hr = hull_reference;
    std::array<Vec3, 8> p;
    for (int k = 0; k < 8; ++k) {
        const float x = k & 1 ? 8.27f : -8.27f;
        p[k] = {x, k & 2 ? 250.f : -250.f, (k & 4 ? 280.f : 0.f) - .00078f * x};
    }
    const HullLevel scene({p});
    const Vec3 extent{30, 30, 61};
    int out = 0, held = 0, wrong = 0;
    for (float x = -36; x <= 36; x += 3)
        for (float overlap : {.4f, 1.6f, 7.f, 40.f, 90.f})
            for (float dx : {-4.7f, -1.35f, 1.35f, 4.7f}) {
                const Vec3 at{x, 12.f, overlap - 61.f}, move{dx, .13f * dx, 0.f};
                const auto pc = hr::line_check(scene.hulls[0], HullLevel::v(at),
                                               HullLevel::v({at.x + move.x, at.y + move.y, at.z}), HullLevel::v(extent));
                const auto hit = scene.sweep(0, at, move, extent);
                if (pc.kind == hr::Hit::Miss) {
                    ++out;
                    wrong += hit.hit;
                } else if (pc.kind == hr::Hit::Inside) {
                    ++held;
                }
            }
    // Ours works per triangle: the diagonal of a side can hold her for the tick in which the door passes it.
    std::printf("  %d ways out on the PC, %d closed here\n", out, wrong);
    CHECK(out > 200 && held > 100);
    CHECK(wrong * 50 < out);
}
