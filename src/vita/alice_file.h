// Readers and CPU skinning for Alice's character files (docs/SKELETAL.md).
//
// `alice.vsk` is the converted SK_AliceW mesh: 104 bones with their local
// reference transforms and inverse bind matrices, 4,757 vertices with four
// bone indices/weights, 23,727 uint16 indices, four material sections and the
// three diffuse texture names. `alice_idle.van` / `alice_run.van` are the
// converted AnimSequences: int16-quantised position and rotation keys, evenly
// spaced over the sequence duration.
//
// The reader has no <psp2/...> dependency so the host builds can read the same
// files; render.cpp uploads the result to GXM. The mesh is authored Z up with
// the bind pose facing +Y, origin at the feet; the pawn's actor rotation faces
// +X, so the actor-to-mesh yaw is the pawn yaw minus 90 degrees.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/skelmesh.h"  // Vec3, Quat, BoneXform, Mat4 (core build, no psp2)

namespace amr {
class Linker;
namespace vita {

// VSK1 material flags (same values as the level scene file).
enum : uint32_t {
    kAliceTwoSided = 1,
    kAliceMasked = 2,
    kAliceTranslucent = 4,
};

struct AliceBone {
    std::string name;
    int16_t parent = -1;       // 0xFFFF in the file is the root
    uint16_t flags = 0;
    BoneXform ref;             // local reference (bind) transform
    Mat4 inv_bind;             // inverse of the bind-pose world transform
};

struct AliceVertex {
    Vec3 pos{0, 0, 0};
    Vec3 normal{0, 0, 1};
    uint16_t u = 0, v = 0;     // half float bits, as stored
    uint8_t bone[4] = {0, 0, 0, 0};
    uint8_t weight[4] = {0, 0, 0, 0};  // 0..255, 0 means unused
};

struct AliceSection {
    int32_t material = -1;
    uint32_t first_index = 0;
    uint32_t index_count = 0;
    uint32_t flags = 0;
};

struct AliceMaterial {
    int32_t texture = -1;      // into AliceMesh::textures, -1 none
    uint32_t flags = 0;
    std::string name;
};

struct AliceMesh {
    std::vector<AliceBone> bones;
    std::vector<AliceVertex> vertices;
    std::vector<uint16_t> indices;
    std::vector<AliceSection> sections;
    std::vector<AliceMaterial> materials;
    std::vector<std::string> textures;
    Vec3 bounds_min{0, 0, 0};
    Vec3 bounds_max{0, 0, 0};
    int root_bone = -1;        // "Bip01", whose baked translation is root motion
    std::vector<BoneXform> bind_world;  // filled by load_alice_mesh
    // Smooth bind-space normals, 4 bytes per vertex (nx, ny, nz, 0), packed the
    // way the 24-byte draw stream stores them. Filled once when the mesh is
    // built; the skin path rotates them by the weighted palette so the vertex
    // buffer is only ever written, never read back.
    std::vector<uint8_t> bind_normals;
    size_t file_bytes = 0;
    bool ok = false;
};

// Packs one normal component into the draw stream's 0..255 byte.
inline uint8_t pack_normal_unorm8(float c) {
    const float b = std::min(255.0f, std::max(0.0f, c * 127.5f + 127.5f));
    return uint8_t(b + 0.5f);
}

// Area-weighted triangle normals for one vertex array, oriented away from the
// mesh centre (winding order irrelevant). `out` is 3 floats per vertex. This is
// the rule the character light was derived with, applied to whichever space the
// positions are in.
void mesh_smooth_normals(const float* positions, size_t vertex_count,
                         const uint16_t* indices, const std::vector<AliceSection>& sections,
                         float* out);

// Computes mesh->bind_normals from the mesh's own bind-pose vertices. Both
// loaders call it, so every character mesh arrives with its normals cached.
void alice_mesh_bind_normals(AliceMesh* mesh);

// Unpacks one vertex's cached bind normal into three components.
inline void alice_bind_normal(const AliceMesh& mesh, size_t i, float* x, float* y, float* z) {
    const uint8_t* b = mesh.bind_normals.data() + i * 4;
    *x = float(b[0]) * (1.0f / 127.5f) - 1.0f;
    *y = float(b[1]) * (1.0f / 127.5f) - 1.0f;
    *z = float(b[2]) * (1.0f / 127.5f) - 1.0f;
}

// Stacked palette rotation of one bind normal: the same weights, the same 255
// scale and the palette's basis vectors the position blend uses (a uniform
// actor scale cancels in the normalize below).
inline void alice_blend_normal(const AliceVertex& v, const std::vector<Mat4>& palette, float bx,
                               float by, float bz, int total, float scale, float* nx, float* ny,
                               float* nz) {
    *nx = bx;
    *ny = by;
    *nz = bz;
    if (total <= 0) return;
    *nx = *ny = *nz = 0.0f;
    for (int k = 0; k < 4; ++k) {
        const int w = v.weight[k];
        if (!w || v.bone[k] >= palette.size()) continue;
        const Mat4& m = palette[v.bone[k]];
        const float f = float(w) * scale / 255.0f;
        *nx += (m.m[0] * bx + m.m[4] * by + m.m[8] * bz) * f;
        *ny += (m.m[1] * bx + m.m[5] * by + m.m[9] * bz) * f;
        *nz += (m.m[2] * bx + m.m[6] * by + m.m[10] * bz) * f;
    }
}

// Normalizes one blended normal and writes the stream's three bytes.
inline void alice_pack_normal(float nx, float ny, float nz, uint8_t* out_nx, uint8_t* out_ny,
                              uint8_t* out_nz) {
    const float len2 = nx * nx + ny * ny + nz * nz;
    if (len2 > 1e-12f) {
        const float inv = 1.0f / std::sqrt(len2);
        nx *= inv;
        ny *= inv;
        nz *= inv;
    }
    *out_nx = pack_normal_unorm8(nx);
    *out_ny = pack_normal_unorm8(ny);
    *out_nz = pack_normal_unorm8(nz);
}

// Reads and validates one VSK1 file. On failure sets *error and returns false.
bool load_alice_mesh(const std::string& path, AliceMesh* out, std::string* error);

// Builds the runtime mesh from the live AnimTree's SkelMesh: bones, vertices,
// indices and sections as decoded, and each material resolved to its diffuse
// texture and blend flags through the linker. Used by the game loop so the
// drawn body is the tree's mesh, not a separately chosen file.
bool alice_mesh_from_skel(Linker& linker, const SkelMesh& mesh, AliceMesh* out,
                          std::string* error);

struct AliceTrack {
    uint16_t bone = 0;
    uint16_t flags = 0;        // 1 positions, 2 rotations
    uint32_t frames = 0;
    std::vector<Vec3> pos;     // decoded, one per position key
    std::vector<Quat> rot;     // decoded local rotations, one per rotation key
};

struct AliceAnim {
    std::string name;          // "AliceW_Idle"
    float duration = 0.0f;
    float rate = 30.0f;
    uint32_t frames = 0;
    std::vector<AliceTrack> tracks;  // one per skeleton bone in practice
    size_t key_count = 0;
    size_t file_bytes = 0;
    bool ok = false;
};

// Reads and validates one VAN1 file. On failure sets *error and returns false.
bool load_alice_anim(const std::string& path, AliceAnim* out, std::string* error);

// Samples every track at `time` (seconds) into local bone transforms, starting
// from the bind pose for bones without a channel. Looping wraps the last key
// interval; a non-looping sample clamps at the end. `drop_root_motion` resets
// the root bone's forward (mesh +Y) translation to its bind value, so the
// baked run/walk translation does not move the mesh away from its pawn.
void alice_pose(const AliceMesh& mesh, const AliceAnim& anim, float time, bool loop,
                bool drop_root_motion, std::vector<BoneXform>* out);

// Per-bone world-space skin matrix: world * anim_world * inverse(bind_world).
void alice_skin_palette(const AliceMesh& mesh, const std::vector<BoneXform>& pose,
                        const Mat4& world, std::vector<Mat4>* out);

// 24-byte GXM vertex: position, UV half bits, packed normal bytes, unused
// second UV. It shares the level renderer's tex_v stream layout.
struct AliceDrawVertex {
    float x = 0, y = 0, z = 0;
    uint16_t u = 0, v = 0;
    uint8_t nx = 128, ny = 128, nz = 255, reserved = 0;
    uint16_t u2 = 0, v2 = 0;
};
static_assert(sizeof(AliceDrawVertex) == 24, "Alice vertex matches the tex_v stride");

// Skins every vertex with the palette (world-space matrices) into `out`, which
// is resized to mesh.vertices.size(). The packed normal bytes are the bind
// normal rotated by the same weights, so the character light follows the pose.
void alice_skin_vertices(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                         std::vector<AliceDrawVertex>* out);

// Caller sizes/owns the output before dispatch. Writes only [begin, end).
void alice_skin_vertices_range(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                               AliceDrawVertex* out, size_t begin, size_t end);

// Actor-to-mesh transform: origin at `feet`, yaw = pawn yaw - 90 degrees so the
// +Y bind pose faces the pawn's +X forward. `pawn_yaw` is a UE rotator.
Mat4 alice_actor_matrix(const Vec3& feet, int pawn_yaw);

// The same transform with a uniform actor scale on the mesh basis (the level's
// SkeletalMeshActors carry DrawScale 1.25).
Mat4 alice_actor_matrix_scaled(const Vec3& feet, int pawn_yaw, float scale);

}  // namespace vita
}  // namespace amr
