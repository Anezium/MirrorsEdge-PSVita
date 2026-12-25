// The shapes that a mesh takes beside its bones (morph targets), and the turn of a forearm that puts them on.
// docs/engine/rule-arm-shapes.md
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/instance.h"
#include "core/linker.h"
#include "core/me_campaign.h"
#include "core/morph.h"
#include "core/package.h"
#include "core/particle_source.h"
#include "test.h"
#include "vita/mesh_shapes.h"

using namespace amr;
using namespace amr::vita;

namespace {
AliceMesh small_mesh(SkinLayout layout) {
    AliceMesh m;
    m.bones.resize(1);
    for (int i = 0; i < 6; ++i) {
        AliceVertex v;
        v.pos = {float(i), .1f * float(i), -3.f};
        v.weight[0] = 255;
        v.normal = {0, 0, 1};
        m.vertices.push_back(v);
        for (uint8_t b : {uint8_t(128), uint8_t(128), uint8_t(255), uint8_t(0)}) m.bind_normals.push_back(b);
    }
    if (layout == SkinLayout::Lines) {
        CHECK(alice_prepare_skin_lines(&m));
        m.bind_normals.clear();
    } else alice_prepare_skin_stream(&m);
    return m;
}
Vec3 place(const AliceMesh& m, size_t i) {
    return m.lines.empty() ? m.skin_stream[i].pos : Vec3{m.lines[i].x, m.lines[i].y, m.lines[i].z};
}
const uint8_t* normal(const AliceMesh& m, size_t i) { return m.lines.empty() ? &m.bind_normals[4 * i] : m.lines[i].normal; }
bool same(const AliceMesh& a, const AliceMesh& b, size_t i) {
    const Vec3 p = place(a, i), q = place(b, i);
    return !std::memcmp(&p, &q, sizeof p) && !std::memcmp(normal(a, i), normal(b, i), 3);
}
}  // namespace

TEST(mesh_shapes_move_their_vertices_and_give_them_back) {
    const Name one = names().make("One"), two = names().make("Two");
    MorphShape a{one, 6, {{{1, 0, 0}, {255, 128, 0}, 1}, {{0, 2, 0}, {128, 128, 128}, 3}}};
    MorphShape b{two, 6, {{{0, 0, 4}, {128, 128, 128}, 3}, {{0, 0, 8}, {128, 128, 128}, 5}}};
    for (const auto layout : {SkinLayout::Split, SkinLayout::Lines}) {
        const AliceMesh bind = small_mesh(layout);
        AliceMesh mesh = bind;
        MeshShapes shapes;
        std::string why;
        CHECK(shapes.add(mesh, a, &why) && shapes.add(mesh, b, &why));
        MorphShape other = a;
        other.base_vertices = 7;
        CHECK(!shapes.add(mesh, other, &why));
        shapes.apply(mesh, {{one, .5f}, {two, .25f}, {names().make("Nobody"), 1.f}});
        CHECK(std::fabs(place(mesh, 1).x - 1.5f) < 1e-6f);
        CHECK(std::fabs(place(mesh, 3).y - 1.3f) < 1e-6f);
        CHECK(std::fabs(place(mesh, 3).z + 2.f) < 1e-6f);
        CHECK(std::fabs(place(mesh, 5).z + 1.f) < 1e-6f);
        // (0, 0, 1) + (1, 0, -1)/2 leans by 45 degrees.
        CHECK(std::abs(int(normal(mesh, 1)[0]) - 218) <= 1);
        CHECK(std::abs(int(normal(mesh, 1)[2]) - 218) <= 1);
        for (size_t i : {0, 2, 4}) CHECK(same(mesh, bind, i));
        // One goes off, the other stays: the shared vertex keeps only the second.
        shapes.apply(mesh, {{two, .25f}});
        CHECK(same(mesh, bind, 1));
        CHECK(std::fabs(place(mesh, 3).y - .3f) < 1e-6f);
        CHECK(std::fabs(place(mesh, 3).z + 2.f) < 1e-6f);
        shapes.apply(mesh, {});
        for (size_t i = 0; i < 6; ++i) CHECK(same(mesh, bind, i));
    }
}

// A quarter turn of the wrist is a whole shape, and the two ways have different signs.
TEST(mesh_shapes_follow_the_turn_of_a_forearm) {
    const Mat4 still = mat4_from_xform({});
    for (const float degrees : {-90.f, -45.f, 0.f, 10.f, 90.f}) {
        const float half = degrees * 3.14159265f / 360.f;
        BoneXform x;
        x.rot = {std::sin(half), 0, 0, std::cos(half)};
        const Mat4 roll = mat4_from_xform(x);
        // The Z axis of the turned bone, seen from the other one, by hand from its own matrix.
        const float want = roll.m[9] > 0 ? std::fabs(degrees) / 90.f : -std::fabs(degrees) / 90.f;
        CHECK(std::fabs(forearm_turn(still, roll) - want) < 1e-3f);
        // The whole arm may point anywhere.
        BoneXform arm;
        arm.rot = quat_normalize({.3f, -.5f, .2f, .7f});
        const Mat4 around = mat4_from_xform(arm);
        CHECK(std::fabs(forearm_turn(mat4_mul(around, still), mat4_mul(around, roll)) - want) < 1e-3f);
    }
}

// The four shapes of the package on her cooked arms: as many vertices as the package says, and each on that arm.
TEST(mesh_shapes_of_the_player_fit_her_cooked_arms) {
    const char *data = std::getenv("ME_SP01_DATA"), *stage = std::getenv("ME_FLIGHT_STAGE");
    const std::string arms = stage ? std::string(stage) + "/characters/faith-upper.vsk" : "";
    if (!data || !stage || !std::filesystem::exists(arms)) {
        amrtest::skip("requires ME_SP01_DATA and ME_FLIGHT_STAGE with characters/faith-upper.vsk");
        return;
    }
    Linker lk;
    auto wanted = campaign::chapter_packages(campaign::chapter_for_map("Escape_p")->zones.front());
    wanted.resize(8);  // the scripts and the start-up package
    std::string why;
    for (const auto& name : wanted) {
        auto p = Package::load_file(std::string(data) + "/plain/" + name + ".upk", Package::Mode::kStream, &why);
        if (!p) throw std::runtime_error(name + ": " + why);
        lk.add_package(std::move(p));
    }
    lk.link();
    InstanceStats stats;
    instantiate_all(lk, &stats);
    (void)take_native_export_errors();
    auto* pawn = lk.find_class("TdGame.TdPlayerPawn");
    CHECK(pawn != nullptr);
    const auto targets = morph_targets(apt::property(pawn->cdo, "Mesh1p").object());
    CHECK_EQ(targets.size(), 4u);

    // The weights of her own tree: each node puts one shape on, and a weight under .01 is nothing (PC 0x00d0e620).
    auto* component = apt::property(pawn->cdo, "Mesh1p").object();
    auto* tree = apt::property(component, "AnimTreeTemplate").object();
    CHECK(tree != nullptr);
    if (!tree) return;
    const auto* animations = component->cls->find_prop(names().make("Animations"));
    std::memcpy(component->props + animations->offset, &tree, sizeof tree);
    std::vector<float*> weights;
    for (size_t i = 0; i < lk.packages().size(); ++i)
        for (auto* object : lk.package_exports(i))
            if (object && object->cls && object->outer == tree && names().str(object->cls->name) == "MorphNodeWeight")
                weights.push_back(reinterpret_cast<float*>(object->props + object->cls->find_prop(names().make("NodeWeight"))->offset));
    CHECK_EQ(weights.size(), 4u);
    std::vector<ActiveMorph> active;
    std::vector<Name> seen;
    for (auto* weight : weights) {
        for (auto* other : weights) *other = 0.f;
        active_morphs(component, &active);
        CHECK(active.empty());
        *weight = .0099f;
        active_morphs(component, &active);
        CHECK(active.empty());
        *weight = .375f;
        active_morphs(component, &active);
        CHECK_EQ(active.size(), 1u);
        if (active.size() != 1) continue;
        CHECK(active[0].weight == .375f);
        CHECK(std::find(seen.begin(), seen.end(), active[0].name) == seen.end());
        CHECK(std::any_of(targets.begin(), targets.end(), [&](Object* t) { return t->name == active[0].name; }));
        seen.push_back(active[0].name);
    }
    for (auto* weight : weights) *weight = .5f;
    active_morphs(component, &active);
    CHECK_EQ(active.size(), 4u);

    AliceMesh mesh;
    CHECK(load_alice_mesh(arms, &mesh, &why, BindNormals::Authored, SkinLayout::Lines));
    const AliceMesh bind = mesh;
    MeshShapes shapes;
    const struct { const char* name; size_t count; float most; } want[] = {
        {"LeftForeArmRollBlend90", 257, 2.1802f}, {"LeftForeArmRollBlend90m", 230, 1.9285f},
        {"RightForeArmRollBlend90", 253, 2.5472f}, {"RightForeArmRollBlend90m", 233, 2.0893f}};
    for (size_t i = 0; i < targets.size() && i < 4; ++i) {
        MorphShape shape;
        if (!load_morph_shape(targets[i], &shape, &why)) throw std::runtime_error(why);
        CHECK(shape.name == names().make(want[i].name));
        CHECK_EQ(shape.deltas.size(), want[i].count);
        CHECK(shapes.add(mesh, shape, &why));
        shapes.apply(mesh, {{shape.name, 1.f}});
        float most = 0;
        size_t moved = 0;
        const std::string side = std::string(want[i].name).substr(0, want[i].name[0] == 'L' ? 4 : 5);
        for (size_t v = 0; v < mesh.vertices.size(); ++v) {
            if (same(mesh, bind, v)) continue;
            ++moved;
            const Vec3 a = place(mesh, v), b = place(bind, v);
            most = std::max(most, std::hypot(a.x - b.x, std::hypot(a.y - b.y, a.z - b.z)));
            bool on_arm = false;
            for (int k = 0; k < 4; ++k)
                on_arm = on_arm || (mesh.vertices[v].weight[k] && mesh.bones[mesh.vertices[v].bone[k]].name.rfind(side, 0) == 0);
            CHECK(on_arm);
        }
        CHECK(moved > want[i].count * 9 / 10 && moved <= want[i].count);
        CHECK(std::fabs(most - want[i].most) < 1e-3f);
        shapes.apply(mesh, {});
        for (size_t v = 0; v < mesh.vertices.size(); ++v) CHECK(same(mesh, bind, v));
    }
}
