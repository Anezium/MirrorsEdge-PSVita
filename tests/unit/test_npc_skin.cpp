// View-frustum culling for the level's skeletal actors (vita/npc_cull.h) and
// the parallel NPC pose/skin dispatch (vita/skin_workers.h). Host-only, no
// game data: the mesh, clips and cameras are synthetic.
#include "test.h"

#include <cmath>
#include <cstring>
#include <vector>

#include "core/skelmesh.h"
#include "vita/alice_file.h"
#include "vita/camera.h"
#include "vita/npc_cull.h"
#include "vita/skin_workers.h"

using namespace amr;
using namespace amr::vita;

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kAspect = 960.0f / 544.0f;

Camera looking_forward() {
    Camera camera;
    camera.x = 0.0f; camera.y = 0.0f; camera.z = 0.0f;
    camera.yaw = 0.0f; camera.pitch = 0.0f;
    camera.fov_y = 60.0f * kPi / 180.0f;
    camera.znear = 16.0f;
    camera.zfar = 20000.0f;
    return camera;
}

// Distance from a point to a frustum plane, positive inside.
float plane_distance(const Frustum& f, int index, const Vec3& p) {
    const float* n = f.plane[index];
    return n[0] * p.x + n[1] * p.y + n[2] * p.z + n[3];
}

void make_box_mesh(AliceMesh* mesh) {
    mesh->bones.resize(1);
    mesh->bones[0].parent = -1;
    mesh->bones[0].ref = BoneXform{};
    mesh->bones[0].inv_bind = Mat4{};
    const Vec3 corners[8] = {{-20, -10, 0}, {20, -10, 0}, {20, 10, 0}, {-20, 10, 0},
                             {-20, -10, 40}, {20, -10, 40}, {20, 10, 40}, {-20, 10, 40}};
    for (const Vec3& c : corners) {
        AliceVertex v;
        v.pos = c;
        v.bone[0] = 0;
        v.weight[0] = 255;
        mesh->vertices.push_back(v);
    }
    mesh->ok = true;
}

// Three-bone mesh with mixed weights and one three-key clip per bone.
void make_skinned_mesh(AliceMesh* mesh, AliceAnim* anim) {
    mesh->bones.resize(3);
    for (int i = 0; i < 3; ++i) {
        mesh->bones[i].parent = int16_t(i - 1);
        mesh->bones[i].ref.pos = Vec3{0.0f, float(i) * 10.0f, 0.0f};
        const float a = 0.1f * float(i + 1);
        mesh->bones[i].ref.rot = Quat{0.0f, 0.0f, std::sin(a), std::cos(a)};
        mesh->bones[i].inv_bind = Mat4{};
    }
    for (size_t i = 0; i < 61; ++i) {
        AliceVertex v;
        v.pos = Vec3{float(i) * 0.7f, float(i % 5) * 3.0f, float(i % 7) * 2.0f};
        v.u = uint16_t(0x3800 + i);
        v.v = uint16_t(0x3c00 + i);
        for (int k = 0; k < 4; ++k) {
            v.bone[k] = uint8_t((i + size_t(k)) % 3);
            v.weight[k] = uint8_t(k == 0 ? 200 : (k == 1 ? 30 : (k == 2 ? 25 : 0)));
        }
        mesh->vertices.push_back(v);
    }
    mesh->ok = true;
    anim->name = "synthetic";
    anim->duration = 1.0f;
    anim->ok = true;
    for (int b = 0; b < 3; ++b) {
        AliceTrack track;
        track.bone = uint16_t(b);
        for (int k = 0; k < 3; ++k) {
            track.pos.push_back(Vec3{float(k), float(b) + float(k) * 0.5f, float(k) * 0.25f});
            const float a = 0.2f * float(k + 1) + 0.1f * float(b);
            track.rot.push_back(Quat{0.0f, 0.0f, std::sin(a), std::cos(a)});
        }
        anim->tracks.push_back(track);
    }
}

}  // namespace

TEST(npc_sphere_contains_bind_vertices) {
    AliceMesh mesh;
    make_box_mesh(&mesh);
    const NpcSphere sphere = npc_bind_sphere(mesh, 0.25f, 6.0f);
    // Centre of the box (z from 0 to 40) and a radius past every corner.
    CHECK_NEAR(sphere.center.x, 0.0, 1e-4);
    CHECK_NEAR(sphere.center.y, 0.0, 1e-4);
    CHECK_NEAR(sphere.center.z, 20.0, 1e-4);
    CHECK(sphere.radius > std::sqrt(20.0f * 20.0f + 10.0f * 10.0f + 20.0f * 20.0f));
    for (const AliceVertex& v : mesh.vertices) {
        const Vec3 d{v.pos.x - sphere.center.x, v.pos.y - sphere.center.y,
                     v.pos.z - sphere.center.z};
        CHECK(std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z) <= sphere.radius);
    }
}

TEST(npc_world_sphere_scales_with_draw_scale) {
    const NpcSphere local{Vec3{0, 0, 20}, 10.0f};
    const Mat4 actor = alice_actor_matrix_scaled(Vec3{100, 200, 300}, 0, 2.0f);
    const NpcSphere world = npc_world_sphere(local, actor);
    CHECK_NEAR(world.center.x, 100.0, 1e-3);
    CHECK_NEAR(world.center.y, 200.0, 1e-3);
    CHECK_NEAR(world.center.z, 300.0 + 40.0, 1e-3);  // local +Z at scale 2, yaw 0 (-90 deg label)
    CHECK_NEAR(world.radius, 20.0, 1e-4);
}

TEST(npc_frustum_keeps_the_view_and_drops_what_is_behind) {
    const Frustum f = frustum_from_camera(looking_forward(), kAspect);
    CHECK(sphere_in_frustum(f, Vec3{2000, 0, 0}, 50.0f));      // in front, on axis
    CHECK(!sphere_in_frustum(f, Vec3{-2000, 0, 0}, 50.0f));    // behind the camera
    CHECK(!sphere_in_frustum(f, Vec3{0, 0, 0}, 5.0f));         // inside the near plane
    CHECK(sphere_in_frustum(f, Vec3{0, 0, 0}, 40.0f));         // crosses the near plane
    CHECK(!sphere_in_frustum(f, Vec3{30000, 0, 0}, 50.0f));    // past the far plane
}

TEST(npc_frustum_keeps_a_sphere_straddling_the_edge) {
    const Frustum f = frustum_from_camera(looking_forward(), kAspect);
    const float radius = 40.0f;
    const float* n = f.plane[3];  // right plane, inward normal
    // Slide 2000 units ahead along the camera right axis until the point sits
    // exactly on the right plane, then step out along its outward normal.
    Vec3 base{2000, 0, 0};
    const float along = -(n[0] * base.x + n[1] * base.y + n[2] * base.z) / n[1];
    base.y += along;
    CHECK_NEAR(plane_distance(f, 3, base), 0.0, 1e-2);
    const Vec3 just_outside{base.x - n[0] * radius * 0.5f, base.y - n[1] * radius * 0.5f,
                            base.z - n[2] * radius * 0.5f};
    CHECK_NEAR(plane_distance(f, 3, just_outside), -radius * 0.5f, 1e-2);
    // Half a radius past the plane: still kept, the sphere crosses the edge.
    CHECK(sphere_in_frustum(f, just_outside, radius));
    const Vec3 clearly_outside{base.x - n[0] * radius * 1.5f, base.y - n[1] * radius * 1.5f,
                               base.z - n[2] * radius * 1.5f};
    CHECK(!sphere_in_frustum(f, clearly_outside, radius));
}

TEST(npc_skin_parallel_matches_serial) {
    AliceMesh mesh;
    AliceAnim anim;
    make_skinned_mesh(&mesh, &anim);
    std::vector<BoneXform> bind(mesh.bones.size());
    for (size_t i = 0; i < bind.size(); ++i) bind[i] = mesh.bones[i].ref;

    // Eight instances: two are the bind pose, the rest sample the clip at
    // different times and actor transforms.
    std::vector<NpcSkinJob> jobs(8);
    std::vector<std::vector<AliceDrawVertex>> serial(8), parallel(8);
    for (size_t i = 0; i < jobs.size(); ++i) {
        jobs[i].mesh = &mesh;
        jobs[i].bind = &bind;
        jobs[i].world = alice_actor_matrix_scaled(Vec3{float(i) * 100.0f, 0, 0},
                                                  int(i) * 4096, 1.0f + 0.05f * float(i));
        if (i >= 2) {
            jobs[i].clip = &anim;
            jobs[i].time = 0.13f * float(i);
        }
        serial[i].resize(mesh.vertices.size());
        parallel[i].assign(mesh.vertices.size(), AliceDrawVertex{});
        jobs[i].dst = parallel[i].data();
    }
    // Serial reference: exactly the loop this replaces.
    std::vector<BoneXform> pose;
    std::vector<Mat4> palette;
    for (size_t i = 0; i < jobs.size(); ++i) {
        const std::vector<BoneXform>* src = jobs[i].bind;
        if (jobs[i].clip) {
            alice_pose(mesh, *jobs[i].clip, jobs[i].time, true, false, &pose);
            src = &pose;
        }
        alice_skin_palette(mesh, *src, jobs[i].world, &palette);
        alice_skin_vertices_range(mesh, palette, serial[i].data(), 0, mesh.vertices.size());
    }
    for (unsigned lanes = 1; lanes <= 3; ++lanes) {
        SkinWorkers workers(lanes);
        CHECK_EQ(workers.participants(), lanes);
        for (auto& v : parallel) v.assign(mesh.vertices.size(), AliceDrawVertex{});
        workers.skin_npcs(jobs);
        for (size_t i = 0; i < jobs.size(); ++i)
            CHECK(std::memcmp(serial[i].data(), parallel[i].data(),
                              serial[i].size() * sizeof(AliceDrawVertex)) == 0);
    }
    // A null dst job is skipped and does not disturb the others.
    jobs[3].dst = nullptr;
    SkinWorkers workers(3);
    workers.skin_npcs(jobs);
    for (size_t i = 0; i < jobs.size(); ++i) {
        if (i == 3) continue;
        CHECK(std::memcmp(serial[i].data(), parallel[i].data(),
                          serial[i].size() * sizeof(AliceDrawVertex)) == 0);
    }
}
