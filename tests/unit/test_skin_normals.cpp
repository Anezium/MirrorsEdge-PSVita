// Skinned character normals: the bind-pose normals a mesh caches at load, and
// the palette rotation the skin path writes into the draw stream (docs/NPC.md).
// The reference is character_world_normals, the pose-derived rule the renderer
// used before the normals moved into the skin: at bind pose it must agree, and
// under a rotation the skinned normals must turn with the mesh.
#include "test.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "vita/alice_file.h"
#include "vita/npc_light.h"

using namespace amr;
using namespace amr::vita;

namespace {

constexpr float kDeg = 3.14159265358979323846f / 180.0f;

// Row-major Mat4 (m[0], m[4], m[8], m[12] are the first row).
Mat4 identity() {
    Mat4 m{};
    m.m[0] = 1.0f;
    m.m[5] = 1.0f;
    m.m[10] = 1.0f;
    m.m[15] = 1.0f;
    return m;
}

// Rotation about Y through `pivot`, the wrist bend of the test arm.
Mat4 bend_y(float degrees, const Vec3& pivot) {
    const float c = std::cos(degrees * kDeg), s = std::sin(degrees * kDeg);
    Mat4 m{};
    // Ry stored row-major: row0 (c, 0, s), row1 (0, 1, 0), row2 (-s, 0, c).
    m.m[0] = c;  m.m[2] = s;
    m.m[5] = 1.0f;
    m.m[8] = -s; m.m[10] = c;
    m.m[15] = 1.0f;
    // Fixed point: p - R * pivot.
    m.m[12] = pivot.x - ((c * pivot.x) + (s * pivot.z));
    m.m[13] = pivot.y - pivot.y;
    m.m[14] = pivot.z - ((-s * pivot.x) + (c * pivot.z));
    return m;
}

void add_box(AliceMesh* mesh, const Vec3& lo, const Vec3& hi, uint8_t bone) {
    const uint16_t base = uint16_t(mesh->vertices.size());
    for (int i = 0; i < 8; ++i) {
        AliceVertex v;
        v.pos = Vec3{i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z};
        v.bone[0] = bone;
        v.weight[0] = 255;
        mesh->vertices.push_back(v);
    }
    // Outward winding is irrelevant: the rule votes on the mesh centre.
    static const int kFace[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6}, {0, 1, 5, 4},
                                    {2, 3, 7, 6}, {0, 2, 6, 4}, {1, 3, 7, 5}};
    for (const auto& f : kFace) {
        const uint16_t q[4] = {uint16_t(base + f[0]), uint16_t(base + f[1]),
                               uint16_t(base + f[2]), uint16_t(base + f[3])};
        const uint16_t tris[6] = {q[0], q[1], q[2], q[0], q[2], q[3]};
        mesh->indices.insert(mesh->indices.end(), tris, tris + 6);
    }
}

// A forearm split at x = 50 with a single bone per half: bending the second
// bone pivots the whole second box about the joint.
AliceMesh make_arm() {
    AliceMesh mesh;
    mesh.bones.resize(2);
    mesh.bones[0].parent = -1;
    mesh.bones[1].parent = 0;
    mesh.bones[1].ref.pos = Vec3{50, 0, 0};
    for (AliceBone& b : mesh.bones) b.ref.rot = Quat{0, 0, 0, 1};
    mesh.bind_world.resize(2);
    mesh.bind_world[0] = mesh.bones[0].ref;
    mesh.bind_world[1] = xform_mul(mesh.bind_world[0], mesh.bones[1].ref);
    add_box(&mesh, Vec3{0, 0, 0}, Vec3{50, 20, 20}, 0);
    add_box(&mesh, Vec3{50, 0, 0}, Vec3{100, 20, 20}, 1);
    AliceSection section;
    section.material = -1;
    section.first_index = 0;
    section.index_count = uint32_t(mesh.indices.size());
    mesh.sections.push_back(section);
    mesh.ok = true;
    return mesh;
}

void reference_normals(const std::vector<AliceDrawVertex>& skinned, const AliceMesh& mesh,
                       std::vector<float>* out) {
    out->assign(skinned.size() * 3, 0.0f);
    character_world_normals(skinned.data(), skinned.size(), mesh.indices.data(), mesh.sections,
                            out->data());
}

float packed_x(const AliceDrawVertex& v) { return float(v.nx) / 127.5f - 1.0f; }
float packed_y(const AliceDrawVertex& v) { return float(v.ny) / 127.5f - 1.0f; }
float packed_z(const AliceDrawVertex& v) { return float(v.nz) / 127.5f - 1.0f; }

// Angle between one packed normal and 3 reference floats, in degrees.
float angle_between(const AliceDrawVertex& v, const float* ref) {
    const float a[3] = {packed_x(v), packed_y(v), packed_z(v)};
    float la = 0, lb = 0, dot = 0;
    for (int k = 0; k < 3; ++k) {
        la += a[k] * a[k];
        lb += ref[k] * ref[k];
        dot += a[k] * ref[k];
    }
    if (!(la > 1e-12f) || !(lb > 1e-12f)) return 180.0f;
    float c = dot / std::sqrt(la * lb);
    c = std::max(-1.0f, std::min(1.0f, c));
    return std::acos(c) / kDeg;
}

// Every vertex's skinned normal against the rebuild: max and mean deviation.
void compare_to_reference(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                          const char* label, float bound_deg) {
    std::vector<AliceDrawVertex> skinned(mesh.vertices.size());
    alice_skin_vertices_range(mesh, palette, skinned.data(), 0, skinned.size());
    std::vector<float> reference;
    reference_normals(skinned, mesh, &reference);
    float worst = 0.0f, sum = 0.0f;
    int used = 0;
    for (size_t i = 0; i < skinned.size(); ++i) {
        const float* r = &reference[i * 3];
        if (r[0] == 0.0f && r[1] == 0.0f && r[2] == 0.0f) continue;
        const float a = angle_between(skinned[i], r);
        worst = std::max(worst, a);
        sum += a;
        ++used;
    }
    std::printf("skin normals %s: %d vertices, max %.2f deg, mean %.2f deg\n", label, used,
                double(worst), double(used ? sum / float(used) : 0.0f));
    CHECK(used > 0);
    CHECK(worst <= bound_deg);
}

}  // namespace

TEST(skin_normals_bind_pose_match_the_rebuild) {
    AliceMesh mesh = make_arm();
    alice_mesh_bind_normals(&mesh);
    CHECK_EQ(mesh.bind_normals.size(), mesh.vertices.size() * 4);
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        // A zero word would read as +Z in the shader, so no vertex may stay
        // unset.
        CHECK(!(mesh.bind_normals[i * 4] == 0 && mesh.bind_normals[i * 4 + 1] == 0 &&
                mesh.bind_normals[i * 4 + 2] == 0));
    }
    std::vector<Mat4> palette(2, identity());
    compare_to_reference(mesh, palette, "bind pose", 2.0f);
}

TEST(skin_normals_follow_a_rotated_bone) {
    AliceMesh mesh = make_arm();
    alice_mesh_bind_normals(&mesh);
    std::vector<AliceDrawVertex> bind(mesh.vertices.size());
    std::vector<Mat4> bind_palette(2, identity());
    alice_skin_vertices_range(mesh, bind_palette, bind.data(), 0, bind.size());
    std::vector<Mat4> bent(2, identity());
    bent[1] = bend_y(-90.0f, Vec3{50, 10, 10});
    // The skinned normals still agree with a rebuild of the bent mesh: a rigid
    // rotation of the second box turns its normals by the same angle.
    compare_to_reference(mesh, bent, "bent 90 deg", 2.0f);
    std::vector<AliceDrawVertex> posed(mesh.vertices.size());
    alice_skin_vertices_range(mesh, bent, posed.data(), 0, posed.size());
    // The second box is the one that moved; its normals must have turned, and
    // the first box's must not.
    int turned = 0, still = 0;
    for (size_t i = 8; i < 16; ++i) {
        const float ref[3] = {packed_x(bind[i]), packed_y(bind[i]), packed_z(bind[i])};
        // Corner normals of a box can turn as little as 39 degrees when the
        // box is rotated 90 degrees, so 30 separates "turned" from "stale".
        if (angle_between(posed[i], ref) > 30.0f) ++turned;
    }
    for (size_t i = 0; i < 8; ++i) {
        const float ref[3] = {packed_x(bind[i]), packed_y(bind[i]), packed_z(bind[i])};
        if (angle_between(posed[i], ref) < 1.0f) ++still;
    }
    CHECK_EQ(turned, 8);
    CHECK_EQ(still, 8);
}

TEST(skin_normals_only_touch_the_requested_range) {
    AliceMesh mesh = make_arm();
    alice_mesh_bind_normals(&mesh);
    std::vector<Mat4> palette(2, identity());
    std::vector<AliceDrawVertex> all(mesh.vertices.size());
    std::memset(all.data(), 0x5a, all.size() * sizeof(AliceDrawVertex));
    std::vector<AliceDrawVertex> expect = all;
    alice_skin_vertices_range(mesh, palette, all.data(), 4, 9);
    CHECK(std::memcmp(all.data(), expect.data(), 4 * sizeof(AliceDrawVertex)) == 0);
    CHECK(std::memcmp(all.data() + 9, expect.data() + 9,
                      (all.size() - 9) * sizeof(AliceDrawVertex)) == 0);
    // The written range carries a real normal in the stream's byte layout.
    CHECK(all[4].nx != 0 || all[4].ny != 0 || all[4].nz != 0);
}
