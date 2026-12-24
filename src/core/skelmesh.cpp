// Skeletal mesh decoder: see skelmesh.h for the serialised layout and
// docs/SKELETAL.md for the inventory and the visual check.
#include "frame_timers.h"
#include "core/skelmesh.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#endif

#include "core/anim.h"  // read_cooked_body (generic tagged-list tail helper)
#include "core/linker.h"
#include "core/props.h"
#include "core/mesh.h"  // half_to_float, decode_packed_normal

namespace amr {
namespace {

inline uint16_t be16(const uint8_t* p) { return uint16_t((uint16_t(p[0]) << 8) | p[1]); }
inline uint32_t be32(const uint8_t* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}
inline int32_t bei32(const uint8_t* p) { return int32_t(be32(p)); }
inline float bef32(const uint8_t* p) {
    const uint32_t v = be32(p);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}
inline Vec3 bevec(const uint8_t* p) { return Vec3{bef32(p), bef32(p + 4), bef32(p + 8)}; }
inline bool in_range(size_t pos, size_t need, size_t size) {
    return pos <= size && need <= size - pos;
}
inline Vec3 v3(float x, float y, float z) { return Vec3{x, y, z}; }
inline Vec3 vadd(const Vec3& a, const Vec3& b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
inline Vec3 vsub(const Vec3& a, const Vec3& b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
inline Vec3 vmul(const Vec3& a, float s) { return v3(a.x * s, a.y * s, a.z * s); }
inline float vdot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 vcross(const Vec3& a, const Vec3& b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
inline Vec3 vnorm(const Vec3& a) {
    const float l = std::sqrt(vdot(a, a));
    return l > 1e-9f ? vmul(a, 1.0f / l) : v3(0, 0, 1);
}

// Signed GPU packed position: X 11 bits, Y 11, Z 10, decoded over the origin
// and extension carried by the vertex buffer. The fields are signed: the
// cook stores -74..74 in X, not 0..148.
inline Vec3 decode_packed_position(uint32_t w, const Vec3& origin, const Vec3& range) {
    auto sext = [](uint32_t v, int bits) -> int32_t {
        const uint32_t sign = 1u << (bits - 1);
        return int32_t((v ^ sign) - sign);
    };
    const int32_t x = sext(w & 0x7FFu, 11);
    const int32_t y = sext((w >> 11) & 0x7FFu, 11);
    const int32_t z = sext((w >> 22) & 0x3FFu, 10);
    return v3(float(x) / 1023.0f * range.x + origin.x,
              float(y) / 1023.0f * range.y + origin.y,
              float(z) / 511.0f * range.z + origin.z);
}

}  // namespace

// --- quaternion and transform math -----------------------------------------
Quat quat_normalize(const Quat& q) {
    const float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (n < 1e-20f) return Quat{};
    const float s = 1.0f / n;
    return Quat{q.x * s, q.y * s, q.z * s, q.w * s};
}

Quat quat_mul(const Quat& a, const Quat& b) {
    // (a.w + a.xyz)(b.w + b.xyz), Hamilton product. Rotates b first, then a.
    return Quat{
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    };
}

Quat quat_from_axes(Vec3 x, Vec3 y) {
    const auto unit = [](Vec3 a) {
        const float s = 1.f / std::sqrt(std::max(a.x*a.x + a.y*a.y + a.z*a.z, 1.e-12f));
        return Vec3{a.x*s, a.y*s, a.z*s};
    };
    const auto cross = [](Vec3 a, Vec3 b) { return Vec3{a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x}; };
    x = unit(x);
    const Vec3 z = unit(cross(x, y));
    y = cross(z, x);
    const float trace = x.x + y.y + z.z;
    if (trace > 0) return quat_normalize({y.z-z.y, z.x-x.z, x.y-y.x, 1.f+trace});
    if (x.x > y.y && x.x > z.z)
        return quat_normalize({1.f+x.x-y.y-z.z, x.y+y.x, x.z+z.x, y.z-z.y});
    if (y.y > z.z) return quat_normalize({x.y+y.x, 1.f+y.y-x.x-z.z, y.z+z.y, z.x-x.z});
    return quat_normalize({x.z+z.x, y.z+z.y, 1.f+z.z-x.x-y.y, x.y-y.x});
}

Quat quat_slerp(const Quat& a, const Quat& b, float t) {
    t = std::max(0.0f, std::min(1.0f, t));
    Quat q0 = quat_normalize(a);
    Quat q1 = quat_normalize(b);
    float d = q0.x * q1.x + q0.y * q1.y + q0.z * q1.z + q0.w * q1.w;
    if (d < 0.0f) {
        q1 = Quat{-q1.x, -q1.y, -q1.z, -q1.w};
        d = -d;
    }
    if (d > 0.9995f) {
        // Nearly identical: lerp and renormalise to avoid a division by zero.
        Quat r{q0.x + (q1.x - q0.x) * t, q0.y + (q1.y - q0.y) * t,
               q0.z + (q1.z - q0.z) * t, q0.w + (q1.w - q0.w) * t};
        return quat_normalize(r);
    }
    d = std::max(-1.0f, std::min(1.0f, d));
    const float theta = std::acos(d);
    const float sin_theta = std::sin(theta);
    if (std::fabs(sin_theta) < 1e-9f) return q0;
    const float wa = std::sin((1.0f - t) * theta) / sin_theta;
    const float wb = std::sin(t * theta) / sin_theta;
    return Quat{q0.x * wa + q1.x * wb, q0.y * wa + q1.y * wb, q0.z * wa + q1.z * wb,
                q0.w * wa + q1.w * wb};
}

Vec3 quat_rotate(const Quat& q, const Vec3& v) {
    // v' = q v q^-1, expanded with a unit quaternion.
    const Quat n = quat_normalize(q);
    const Vec3 u{n.x, n.y, n.z};
    const float s = n.w;
    const Vec3 uv = vcross(u, v);
    const Vec3 uuv = vcross(u, uv);
    return vadd(v, vmul(vadd(vmul(uv, 2.0f * s), vmul(uuv, 2.0f)), 1.0f));
}

BoneXform xform_mul(const BoneXform& parent, const BoneXform& child) {
    BoneXform r;
    r.rot = quat_mul(parent.rot, child.rot);
    r.pos = vadd(parent.pos, quat_rotate(parent.rot, child.pos));
    return r;
}

Vec3 xform_point(const BoneXform& x, const Vec3& p) {
    return vadd(x.pos, quat_rotate(x.rot, p));
}

Vec3 xform_dir(const BoneXform& x, const Vec3& d) { return quat_rotate(x.rot, d); }

Mat4 mat4_from_xform(const BoneXform& x) {
    Mat4 m;
    const Quat q = quat_normalize(x.rot);
    const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    m.m[0] = 1.0f - 2.0f * (yy + zz);
    m.m[1] = 2.0f * (xy + wz);
    m.m[2] = 2.0f * (xz - wy);
    m.m[3] = 0.0f;
    m.m[4] = 2.0f * (xy - wz);
    m.m[5] = 1.0f - 2.0f * (xx + zz);
    m.m[6] = 2.0f * (yz + wx);
    m.m[7] = 0.0f;
    m.m[8] = 2.0f * (xz + wy);
    m.m[9] = 2.0f * (yz - wx);
    m.m[10] = 1.0f - 2.0f * (xx + yy);
    m.m[11] = 0.0f;
    m.m[12] = x.pos.x;
    m.m[13] = x.pos.y;
    m.m[14] = x.pos.z;
    m.m[15] = 1.0f;
    return m;
}

Mat4 mat4_mul(const Mat4& a, const Mat4& b) {
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
    // ARMv7 NEON flushes subnormals, while the camera and simulation
    // use gradual underflow. If every nonzero operand is >= 2^-50 in
    // magnitude, rounded products (and their sums) are multiples of at
    // least 2^-123. Otherwise retain the scalar path. Compare the bits
    // so the test itself cannot flush an input. Zero wraps to UINT_MAX.
    auto minimum = vdupq_n_u32(UINT32_MAX);
    const auto magnitude = [](const float* p) {
        const auto bits = vreinterpretq_u32_f32(vld1q_f32(p));
        // Shift out the sign; the exponent now starts at bit 24.
        return vsubq_u32(vshlq_n_u32(bits, 1), vdupq_n_u32(1));
    };
    for (int c = 0; c < 16; c += 4)
        minimum = vminq_u32(minimum, vminq_u32(magnitude(a.m + c), magnitude(b.m + c)));
    const auto pairs = vmin_u32(vget_low_u32(minimum), vget_high_u32(minimum));
    if (vget_lane_u32(vpmin_u32(pairs, pairs), 0) >= ((127u - 50) << 24) - 1) {
        Mat4 r;
        // The SP01 palette composes two products per bone. Each lane is
        // one row, preserving the scalar accumulation order, including +0.
        const auto x = vld1q_f32(a.m);
        const auto y = vld1q_f32(a.m + 4);
        const auto z = vld1q_f32(a.m + 8);
        const auto w = vld1q_f32(a.m + 12);
        for (int c = 0; c < 16; c += 4) {
            const auto col = vld1q_f32(b.m + c);
            auto sum = vaddq_f32(vdupq_n_f32(0.f), vmulq_lane_f32(x, vget_low_f32(col), 0));
            sum = vaddq_f32(sum, vmulq_lane_f32(y, vget_low_f32(col), 1));
            sum = vaddq_f32(sum, vmulq_lane_f32(z, vget_high_f32(col), 0));
            sum = vaddq_f32(sum, vmulq_lane_f32(w, vget_high_f32(col), 1));
            vst1q_f32(r.m + c, sum);
        }
        return r;
    }
#endif
    Mat4 r;
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) sum += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = sum;
        }
    }
    return r;
}

Vec3 mat4_point(const Mat4& m, const Vec3& p) {
    return v3(m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12],
              m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13],
              m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14]);
}

Vec3 mat4_dir(const Mat4& m, const Vec3& d) {
    return vnorm(v3(m.m[0] * d.x + m.m[4] * d.y + m.m[8] * d.z,
                    m.m[1] * d.x + m.m[5] * d.y + m.m[9] * d.z,
                    m.m[2] * d.x + m.m[6] * d.y + m.m[10] * d.z));
}

Mat4 mat4_rigid_inverse(const Mat4& m) {
    Mat4 r;
    // Transpose the rotation.
    r.m[0] = m.m[0]; r.m[1] = m.m[4]; r.m[2] = m.m[8];
    r.m[4] = m.m[1]; r.m[5] = m.m[5]; r.m[6] = m.m[9];
    r.m[8] = m.m[2]; r.m[9] = m.m[6]; r.m[10] = m.m[10];
    // -R^T * t.
    const Vec3 t{m.m[12], m.m[13], m.m[14]};
    r.m[12] = -(r.m[0] * t.x + r.m[4] * t.y + r.m[8] * t.z);
    r.m[13] = -(r.m[1] * t.x + r.m[5] * t.y + r.m[9] * t.z);
    r.m[14] = -(r.m[2] * t.x + r.m[6] * t.y + r.m[10] * t.z);
    return r;
}

void skel_bind_world(const SkelMesh& mesh, std::vector<BoneXform>* out) {
    out->assign(mesh.bones.size(), BoneXform{});
    for (size_t i = 0; i < mesh.bones.size(); ++i) {
        const SkelBone& b = mesh.bones[i];
        if (b.parent >= 0 && size_t(b.parent) < i)
            (*out)[i] = xform_mul((*out)[size_t(b.parent)], b.ref);
        else
            (*out)[i] = b.ref;
    }
}

Vec3 skin_vertex_position(const SkelVertex& vertex, const std::vector<Mat4>& skin) {
    Vec3 p{0, 0, 0};
    // Rigid vertices have an exact unit factor. Preserve the initial
    // add (including signed zero) and the out-of-range bone behavior.
    if (vertex.weight[0] == 255 && !(vertex.weight[1] | vertex.weight[2] | vertex.weight[3])) {
        const auto bone = vertex.bone[0];
        return bone < skin.size() ? vadd(p, mat4_point(skin[bone], vertex.pos)) : p;
    }
    int total = 0;
    for (int i = 0; i < 4; ++i) total += int(vertex.weight[i]);
    if (total <= 0) return vertex.pos;
    const float scale = total == 255 ? 1.0f : 255.0f / float(total);
    for (int i = 0; i < 4; ++i) {
        const int w = int(vertex.weight[i]);
        if (!w) continue;
        const uint32_t bone = vertex.bone[i];
        if (bone >= skin.size()) continue;
        const float f = float(w) * scale / 255.0f;
        p = vadd(p, vmul(mat4_point(skin[bone], vertex.pos), f));
    }
    return p;
}

void skin_vertex(const SkelVertex& vertex, const std::vector<Mat4>& skin, Vec3* out_pos,
                 Vec3* out_normal) {
    Vec3 p{0, 0, 0};
    Vec3 n{0, 0, 0};
    int total = 0;
    for (int i = 0; i < 4; ++i) total += int(vertex.weight[i]);
    if (total <= 0) {
        *out_pos = vertex.pos;
        *out_normal = vertex.normal;
        return;
    }
    const float scale = total == 255 ? 1.0f : 255.0f / float(total);
    for (int i = 0; i < 4; ++i) {
        const int w = int(vertex.weight[i]);
        if (!w) continue;
        const uint32_t bone = vertex.bone[i];
        if (bone >= skin.size()) continue;
        const float f = float(w) * scale / 255.0f;
        p = vadd(p, vmul(mat4_point(skin[bone], vertex.pos), f));
        n = vadd(n, vmul(mat4_dir(skin[bone], vertex.normal), f));
    }
    *out_pos = p;
    *out_normal = vnorm(n);
}

// --- decoder ----------------------------------------------------------------
namespace {

struct SectionRaw {
    int16_t material = 0;
    int16_t chunk = 0;
    int32_t first_index = 0;
    uint16_t triangles = 0;
};

struct ChunkRaw {
    int32_t first_vertex = 0;
    std::vector<int16_t> bones;
    int32_t num_rigid = 0;
    int32_t num_soft = 0;
    int32_t max_influences = 0;
    // CPU vertex fallback (empty when the GPU skin buffer holds the data).
    struct CpuVertex {
        Vec3 pos;
        Vec3 normal;
        Vec3 tangent;
        float u = 0, v = 0;
        uint8_t bone[4] = {0, 0, 0, 0};
        uint8_t weight[4] = {0, 0, 0, 0};
    };
    std::vector<CpuVertex> rigid;
    std::vector<CpuVertex> soft;
};

Vec3 pc_vec(Reader& r) {
    const float x = r.f32(), y = r.f32(), z = r.f32();
    return {x, y, z};
}

bool pc_finite(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

uint32_t pc_skip_array(Reader& r, size_t stride) {
    const uint32_t count = r.u32();
    if (count > r.remaining() / stride) r.fail();
    else r.skip(size_t(count) * stride);
    return count;
}

// GOG 41238 retains the CPU arrays as well as the draw buffer. Use the
// latter: it has the final tangent basis and the half UVs to upload.
// Replaces the geometry of `mesh` and leaves `r` at the next level. Returns what is wrong.
const char* read_pc_level(Reader& r, SkelMesh* mesh) {
    const uint32_t bones = uint32_t(mesh->bones.size()), materials = uint32_t(mesh->materials.size());
    const uint32_t sections = r.u32();
    if (!sections || sections > 4096) return "bad section count";
    mesh->sections.clear();
    std::vector<uint16_t> section_chunks;
    for (uint32_t i = 0; i < sections; ++i) {
        SkelSection section;
        section.material_index = r.u16();
        section_chunks.push_back(r.u16());
        section.first_index = r.u32();
        section.index_count = 3u * r.u16();
        if (uint32_t(section.material_index) >= materials) return "bad material index";
        section.material = mesh->materials[section.material_index];
        mesh->sections.push_back(section);
    }
    if (r.u32() != 2) return "bad index stride";
    const uint32_t indices = r.u32();
    if (!indices || indices % 3 || indices > r.remaining() / 2) return "bad index count";
    mesh->bytes_indices = size_t(indices) * 2;
    mesh->indices.resize(indices);
    for (auto& index : mesh->indices) index = r.u16();
    pc_skip_array(r, 2);  // shadow indices, without a bulk stride
    pc_skip_array(r, 2);  // active bones
    pc_skip_array(r, 1);  // triangle shadow flags
    const uint32_t count = r.u32();
    if (!count || count > 256) return "bad chunk count";
    struct Chunk {
        uint32_t first, end;
        std::vector<uint8_t> palette;
    };
    std::vector<Chunk> chunks(count);
    uint32_t total = 0;
    for (auto& chunk : chunks) {
        chunk.first = r.u32();
        // Position, three normals, float2 UV, 16 licensee bytes, influences.
        const uint32_t rigid = pc_skip_array(r, 49), soft = pc_skip_array(r, 56);
        const uint32_t mapped = r.u32();
        if (!r.ok() || mapped > bones) return "bad chunk palette";
        for (uint32_t j = 0; j < mapped; ++j) {
            const uint16_t bone = r.u16();
            if (bone >= bones) return "bad palette entry";
            chunk.palette.push_back(uint8_t(bone));
        }
        const uint32_t nr = r.u32(), ns = r.u32(), influences = r.u32();
        if (chunk.first != total || nr != rigid || ns != soft || influences > 4 ||
            nr > 65536 - total || ns > 65536 - total - nr) return "bad chunk range";
        total += nr + ns;
        chunk.end = total;
    }
    r.skip(4);  // LOD size
    if (!total || r.u32() != total) return "bad vertex count";
    pc_skip_array(r, 16);  // shadow edges
    pc_skip_array(r, 1);   // required bones
    const uint32_t flags = r.u32();
    r.skip(4);  // raw point count
    const uint32_t bulk_bytes = r.u32();
    r.skip(4);  // absolute file offset
    if (!r.ok() || flags || bulk_bytes > r.remaining()) return "bad raw point bulk";
    r.skip(bulk_bytes);
    const uint32_t stride = 28 + 4 * mesh->num_uv_sets;
    if (r.u32() != mesh->num_uv_sets || r.u32() != 0 || r.u32() != stride || r.u32() != total ||
        total > r.remaining() / stride) return "bad GPU vertex buffer";
    mesh->bytes_positions = total * 12;
    mesh->bytes_uvs = total * 4 * mesh->num_uv_sets;
    mesh->extra_uvs.resize(size_t(total) * (mesh->num_uv_sets - 1));
    mesh->bytes_influences = total * 8;
    mesh->vertices.resize(total);
    auto basis = [&] {
        const uint8_t* p = r.here();
        const uint8_t reversed[] = {p[3], p[2], p[1], p[0]};
        r.skip(4);
        return decode_packed_normal(reversed);
    };
    for (const auto& chunk : chunks) {
        for (uint32_t i = chunk.first; i < chunk.end; ++i) {
            auto& v = mesh->vertices[i];
            v.pos = pc_vec(r);
            v.tangent = basis();
            v.normal = basis();
            uint8_t local[4];
            r.bytes(local, 4);
            r.bytes(v.weight, 4);
            int sum = 0;
            for (int j = 0; j < 4; ++j) {
                if (!v.weight[j]) continue;
                if (local[j] >= chunk.palette.size()) return "bad local influence";
                v.bone[j] = chunk.palette[local[j]];
                sum += v.weight[j];
            }
            v.u = half_to_float(r.u16());
            v.v = half_to_float(r.u16());
            for (uint32_t j = 1; j < mesh->num_uv_sets; ++j) {
                auto& uv = mesh->extra_uvs[size_t(i) * (mesh->num_uv_sets - 1) + j - 1];
                uv[0] = half_to_float(r.u16());
                uv[1] = half_to_float(r.u16());
            }
            if (sum != 255 || !pc_finite(v.pos) || !std::isfinite(v.u) || !std::isfinite(v.v))
                return "bad GPU vertex";
        }
    }
    for (size_t i = 0; i < sections; ++i) {
        const auto& s = mesh->sections[i];
        if (section_chunks[i] >= count || s.first_index > indices ||
            s.index_count > indices - s.first_index) return "bad section range";
        const auto& chunk = chunks[section_chunks[i]];
        for (uint32_t j = 0; j < s.index_count; ++j) {
            const uint16_t index = mesh->indices[s.first_index + j];
            if (index < chunk.first || index >= chunk.end) return "index outside chunk";
        }
    }
    return nullptr;
}

bool read_pc_mesh(const uint8_t* data, size_t size, size_t pos, Package* pkg, Linker* lk,
                  SkelMesh* out, std::string* error, bool bones_only, uint32_t level) {
    Reader r(data, size, false);
    r.seek(pos);
    SkelMesh mesh;
    auto fail = [&](const char* what) {
        out->ok = false;
        out->error = std::string("v536 ") + what + " at " + std::to_string(r.pos());
        if (error) *error = out->error;
        return false;
    };
    auto finish = [&] {
        mesh.name = std::move(out->name);
        mesh.ok = true;
        *out = std::move(mesh);
        if (error) error->clear();
        return true;
    };
    // GOG v536 repeats the UV channel count in the LOD vertex buffer.
    // Characters and shields use one set, SK_Bag two, firearms three.
    mesh.num_uv_sets = r.u32();
    if (!mesh.num_uv_sets || mesh.num_uv_sets > 3) return fail("bad native prefix");
    mesh.bounds_origin = pc_vec(r);
    mesh.bounds_extent = pc_vec(r);
    mesh.bounds_radius = r.f32();
    if (!pc_finite(mesh.bounds_origin) || !pc_finite(mesh.bounds_extent) ||
        !std::isfinite(mesh.bounds_radius)) return fail("bad bounds");
    const uint32_t materials = r.u32();
    if (materials > 1024) return fail("bad material count");
    for (uint32_t i = 0; i < materials; ++i) {
        const int32_t ref = r.i32();
        mesh.materials.push_back(pkg && lk ? lk->resolve(pkg, ref) : nullptr);
    }
    mesh.mesh_origin = pc_vec(r);
    for (auto& angle : mesh.rot_origin) angle = r.i32();
    const uint32_t bones = r.u32();
    if (!bones || bones > 256 || bones > r.remaining() / 52) return fail("bad skeleton size");
    mesh.bytes_bones = bones * 52;
    mesh.bones.resize(bones);
    for (uint32_t i = 0; i < bones; ++i) {
        SkelBone& b = mesh.bones[i];
        if (pkg) b.name = names().str(pkg->read_name(r));
        else {
            r.skip(8);
            b.name = "Bone" + std::to_string(i);
        }
        r.skip(4);
        const Quat q{r.f32(), r.f32(), r.f32(), r.f32()};
        b.ref.pos = pc_vec(r);
        r.skip(4);  // child count
        b.parent = r.i32();
        r.skip(4);
        if (!r.ok() || !pc_finite(b.ref.pos) ||
            !(std::fabs(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w - 1) < 0.01f))
            return fail("bad bind transform");
        if (i == 0 && b.parent == 0) b.parent = -1;
        if (i ? (b.parent < 0 || uint32_t(b.parent) >= i) : b.parent != -1)
            return fail("bad bone parent");
        b.ref.rot = quat_normalize(q);
    }
    mesh.skeletal_depth = r.i32();
    if (!r.ok() || mesh.skeletal_depth < 1 || mesh.skeletal_depth > int32_t(bones))
        return fail("bad skeleton depth");
    if (bones_only) return finish();

    mesh.levels = r.u32();
    if (!mesh.levels || mesh.levels > 16) return fail("bad LOD header");
    if (level >= mesh.levels) return fail("no such level");
    // Levels follow one another. Read each one to find the next; the last stays.
    for (uint32_t i = 0; i <= level; ++i)
        if (const char* what = read_pc_level(r, &mesh)) return fail(what);
    return finish();
}

}  // namespace

static bool read_skeletal_mesh_data(const uint8_t* d, size_t n, size_t pos, Package* pkg, Linker* lk,
                                    SkelMesh* out, std::string* error, bool bones_only,
                                    SkelPlatform platform, uint32_t level = 0) {
    if (pkg ? pkg->summary().is_me() : platform == SkelPlatform::GogPC)
        return read_pc_mesh(d, n, pos, pkg, lk, out, error, bones_only, level);
    out->ok = false;
    auto fail = [&](const char* why) {
        out->error = std::string(why) + " at " + std::to_string(pos);
        if (error) *error = out->error;
        return false;
    };
    if (level) return fail("no such level");
    auto ref = [&](int32_t index) -> Object* {
        return (pkg && lk) ? lk->resolve(pkg, index) : nullptr;
    };

    if (!in_range(pos, 28, n)) return fail("truncated bounds");
    out->bounds_origin = bevec(d + pos);
    out->bounds_radius = bef32(d + pos + 12);
    out->bounds_extent = bevec(d + pos + 16);
    pos += 28;

    if (!in_range(pos, 4, n)) return fail("truncated material count");
    const int32_t material_count = bei32(d + pos);
    pos += 4;
    if (material_count < 0 || material_count > 1024) return fail("bad material count");
    if (!in_range(pos, size_t(material_count) * 4, n)) return fail("truncated materials");
    out->materials.reserve(size_t(material_count));
    for (int32_t i = 0; i < material_count; ++i) {
        out->materials.push_back(ref(bei32(d + pos)));
        pos += 4;
    }

    if (!in_range(pos, 12 + 12, n)) return fail("truncated mesh origin");
    pos += 12;  // MeshOrigin: the GPU position bias, not a bind-pose transform
    for (int i = 0; i < 3; ++i) out->rot_origin[i] = bei32(d + pos + 4 * i);  // RotOrigin
    pos += 12;

    if (!in_range(pos, 4, n)) return fail("truncated bone count");
    const int32_t bone_count = bei32(d + pos);
    pos += 4;
    if (bone_count <= 0 || bone_count > 4096) return fail("bad bone count");
    if (!in_range(pos, size_t(bone_count) * 52, n)) return fail("truncated bones");
    out->bones.resize(size_t(bone_count));
    out->bytes_bones = size_t(bone_count) * 52;
    for (int32_t i = 0; i < bone_count; ++i) {
        SkelBone& b = out->bones[size_t(i)];
        if (pkg) {
            Reader r(d, n, true);
            r.seek(pos);
            const Name name = pkg->read_name(r);
            b.name = names().str(name);
        } else {
            b.name = "Bone" + std::to_string(i);
        }
        b.ref.rot = Quat{bef32(d + pos + 12), bef32(d + pos + 16), bef32(d + pos + 20),
                         bef32(d + pos + 24)};
        b.ref.rot = quat_normalize(b.ref.rot);
        b.ref.pos = bevec(d + pos + 28);
        b.parent = bei32(d + pos + 44);
        if (b.parent >= bone_count || (b.parent >= i && b.parent >= 0)) b.parent = -1;
        pos += 52;
    }
    if (!in_range(pos, 4, n)) return fail("truncated skeleton depth");
    out->skeletal_depth = bei32(d + pos);
    pos += 4;

    if (bones_only) {
        out->ok = true;
        if (error) error->clear();
        return true;
    }

    if (!in_range(pos, 4, n)) return fail("truncated LOD count");
    const int32_t lod_count = bei32(d + pos);
    pos += 4;
    if (lod_count < 1 || lod_count > 16) return fail("bad LOD count");
    // Only LOD0 is read; the remaining LODs are not needed for a five-inch
    // screen and would triple the memory.

    if (!in_range(pos, 4, n)) return fail("truncated section count");
    const int32_t section_count = bei32(d + pos);
    pos += 4;
    if (section_count < 0 || section_count > 4096) return fail("bad section count");
    std::vector<SectionRaw> raw_sections;
    raw_sections.reserve(size_t(section_count));
    for (int32_t i = 0; i < section_count; ++i) {
        if (!in_range(pos, 11, n)) return fail("truncated section");
        SectionRaw s;
        s.material = int16_t(be16(d + pos));
        s.chunk = int16_t(be16(d + pos + 2));
        s.first_index = bei32(d + pos + 4);
        s.triangles = be16(d + pos + 8);
        raw_sections.push_back(s);
        pos += 11;
    }

    if (!in_range(pos, 8, n)) return fail("truncated index header");
    const int32_t index_element = bei32(d + pos);
    const int32_t index_count = bei32(d + pos + 4);
    pos += 8;
    if (index_element != 2 || index_count < 0) return fail("bad index buffer");
    if (!in_range(pos, size_t(index_count) * 2, n)) return fail("truncated indices");
    out->indices.resize(size_t(index_count));
    for (int32_t i = 0; i < index_count; ++i)
        out->indices[size_t(i)] = be16(d + pos + size_t(i) * 2);
    out->bytes_indices = size_t(index_count) * 2;
    pos += size_t(index_count) * 2;

    if (!in_range(pos, 4, n)) return fail("truncated used-bone count");
    const int32_t used_bones = bei32(d + pos);
    pos += 4;
    if (used_bones < 0 || used_bones > 4096) return fail("bad used-bone count");
    if (!in_range(pos, size_t(used_bones) * 2, n)) return fail("truncated used bones");
    pos += size_t(used_bones) * 2;

    if (!in_range(pos, 4, n)) return fail("truncated chunk count");
    const int32_t chunk_count = bei32(d + pos);
    pos += 4;
    if (chunk_count <= 0 || chunk_count > 256) return fail("bad chunk count");
    std::vector<ChunkRaw> chunks{static_cast<size_t>(chunk_count)};
    for (int32_t c = 0; c < chunk_count; ++c) {
        ChunkRaw& ch = chunks[size_t(c)];
        if (!in_range(pos, 4, n)) return fail("truncated chunk");
        ch.first_vertex = bei32(d + pos);
        pos += 4;
        if (!in_range(pos, 4, n)) return fail("truncated rigid count");
        const int32_t rigid_count = bei32(d + pos);
        pos += 4;
        if (rigid_count < 0 || rigid_count > 1000000) return fail("bad rigid count");
        // FRigidVertex3 at v690: position 12, three packed normals 12, one UV
        // pair 8, bone index 1; the colour field appears only at v710+.
        if (!in_range(pos, size_t(rigid_count) * 33, n)) return fail("truncated rigid verts");
        ch.rigid.reserve(size_t(rigid_count));
        for (int32_t i = 0; i < rigid_count; ++i) {
            ChunkRaw::CpuVertex v;
            v.pos = bevec(d + pos);
            v.tangent = decode_packed_normal(d + pos + 12);
            v.normal = decode_packed_normal(d + pos + 20);
            v.u = half_to_float(be16(d + pos + 24));
            v.v = half_to_float(be16(d + pos + 26));
            v.bone[0] = d[pos + 32];
            v.weight[0] = 255;
            ch.rigid.push_back(v);
            pos += 33;
        }
        if (!in_range(pos, 4, n)) return fail("truncated soft count");
        const int32_t soft_count = bei32(d + pos);
        pos += 4;
        if (soft_count < 0 || soft_count > 1000000) return fail("bad soft count");
        // FSoftVertex3: position 12, normals 12, one UV pair 8, four bone
        // indices and four weights 8.
        if (!in_range(pos, size_t(soft_count) * 40, n)) return fail("truncated soft verts");
        ch.soft.reserve(size_t(soft_count));
        for (int32_t i = 0; i < soft_count; ++i) {
            ChunkRaw::CpuVertex v;
            v.pos = bevec(d + pos);
            v.tangent = decode_packed_normal(d + pos + 12);
            v.normal = decode_packed_normal(d + pos + 20);
            v.u = half_to_float(be16(d + pos + 24));
            v.v = half_to_float(be16(d + pos + 26));
            for (int k = 0; k < 4; ++k) v.bone[k] = d[pos + 32 + k];
            for (int k = 0; k < 4; ++k) v.weight[k] = d[pos + 36 + k];
            ch.soft.push_back(v);
            pos += 40;
        }
        if (!in_range(pos, 4, n)) return fail("truncated chunk bones");
        const int32_t bones = bei32(d + pos);
        pos += 4;
        if (bones < 0 || bones > 4096) return fail("bad chunk bones");
        if (!in_range(pos, size_t(bones) * 2, n)) return fail("truncated chunk bone list");
        ch.bones.resize(size_t(bones));
        for (int32_t i = 0; i < bones; ++i) ch.bones[size_t(i)] = int16_t(be16(d + pos + size_t(i) * 2));
        pos += size_t(bones) * 2;
        if (!in_range(pos, 12, n)) return fail("truncated chunk counts");
        ch.num_rigid = bei32(d + pos);
        ch.num_soft = bei32(d + pos + 4);
        ch.max_influences = bei32(d + pos + 8);
        pos += 12;
    }

    if (!in_range(pos, 8, n)) return fail("truncated LOD size");
    const int32_t lod_size = bei32(d + pos);
    const int32_t num_vertices = bei32(d + pos + 4);
    (void)lod_size;
    pos += 8;
    if (num_vertices <= 0 || num_vertices > 1000000) return fail("bad vertex count");

    if (!in_range(pos, 4, n)) return fail("truncated required bones");
    const int32_t required = bei32(d + pos);
    pos += 4;
    if (required < 0 || required > 4096) return fail("bad required bones");
    if (!in_range(pos, size_t(required), n)) return fail("truncated required bones data");
    pos += size_t(required);

    if (!in_range(pos, 16, n)) return fail("truncated bulk header");
    const uint32_t bulk_flags = be32(d + pos);
    const int32_t bulk_count = bei32(d + pos + 4);
    pos += 16;
    if (bulk_count > 0 && !(bulk_flags & (0x20u | 0x40u | 0x01u))) {
        if (!in_range(pos, size_t(bulk_count) * 2, n)) return fail("truncated bulk data");
        pos += size_t(bulk_count) * 2;
    }

    // GPU skin vertex buffer.
    if (!in_range(pos, 8, n)) return fail("truncated GPU skin header");
    out->full_precision_uvs = bei32(d + pos) != 0;
    out->packed_positions = bei32(d + pos + 4) != 0;
    pos += 8;
    if (!in_range(pos, 24, n)) return fail("truncated GPU skin range");
    const Vec3 extension = bevec(d + pos);
    const Vec3 origin = bevec(d + pos + 12);
    pos += 24;
    if (!in_range(pos, 8, n)) return fail("truncated GPU vertex bulk");
    const int32_t vertex_element = bei32(d + pos);
    const int32_t gpu_vertices = bei32(d + pos + 4);
    pos += 8;
    const int32_t stride = out->packed_positions
                               ? (out->full_precision_uvs ? 8 + 8 + 4 + 8 : 8 + 8 + 4 + 4)
                               : (out->full_precision_uvs ? 8 + 8 + 12 + 8 : 8 + 8 + 12 + 4);
    if (gpu_vertices > 0 && vertex_element != stride) return fail("GPU vertex stride mismatch");
    if (gpu_vertices < 0 || gpu_vertices > 1000000) return fail("bad GPU vertex count");
    if (!in_range(pos, size_t(gpu_vertices) * size_t(stride < 0 ? 0 : stride), n))
        return fail("truncated GPU vertices");

    // Resolve a chunk-local bone index to a skeleton bone index.
    auto global_bone = [&](int32_t chunk, int local) -> int32_t {
        if (chunk < 0 || size_t(chunk) >= chunks.size()) return -1;
        const ChunkRaw& ch = chunks[size_t(chunk)];
        if (local < 0 || size_t(local) >= ch.bones.size()) return -1;
        const int32_t bone = ch.bones[size_t(local)];
        return (bone >= 0 && bone < bone_count) ? bone : -1;
    };

    out->vertices.resize(size_t(gpu_vertices > 0 ? gpu_vertices : num_vertices));
    size_t chunk_index = 0;
    int32_t chunk_end = chunk_count ? chunks[0].first_vertex + chunks[0].num_rigid + chunks[0].num_soft : 0;
    for (int32_t i = 0; i < int32_t(out->vertices.size()); ++i) {
        while (chunk_index + 1 < chunks.size() && i >= chunk_end) {
            ++chunk_index;
            chunk_end = chunks[chunk_index].first_vertex + chunks[chunk_index].num_rigid +
                        chunks[chunk_index].num_soft;
        }
        const ChunkRaw& ch = chunks[std::min(chunk_index, chunks.size() - 1)];
        SkelVertex& v = out->vertices[size_t(i)];
        if (gpu_vertices > 0) {
            const uint8_t* vp = d + pos + size_t(i) * size_t(stride);
            if (platform == SkelPlatform::PS3) {
                // Only the two packed basis vectors are reversed. Bone slots,
                // weights, positions and UVs have the same order as Xenon.
                const uint8_t tangent[] = {vp[3], vp[2], vp[1], vp[0]};
                const uint8_t normal[] = {vp[7], vp[6], vp[5], vp[4]};
                v.tangent = decode_packed_normal(tangent);
                v.normal = decode_packed_normal(normal);
            } else {
                v.tangent = decode_packed_normal(vp);
                v.normal = decode_packed_normal(vp + 4);
            }
            const uint8_t* idx = vp + 8;
            const uint8_t* w = vp + 12;
            const uint8_t* body = vp + 16;
            int written = 0;
            for (int k = 0; k < 4; ++k) {
                if (!w[k]) continue;
                const int32_t bone = global_bone(int32_t(chunk_index), idx[k]);
                if (bone < 0) continue;
                v.bone[written] = uint8_t(bone);
                v.weight[written] = w[k];
                ++written;
            }
            if (out->packed_positions) {
                v.pos = decode_packed_position(be32(body), origin, extension);
                body += 4;
            } else {
                v.pos = bevec(body);
                body += 12;
            }
            if (out->full_precision_uvs) {
                v.u = bef32(body);
                v.v = bef32(body + 4);
            } else {
                v.u = half_to_float(be16(body));
                v.v = half_to_float(be16(body + 2));
            }
        } else {
            // CPU vertex fallback: rigid vertices first, then soft.
            const int32_t local = i - ch.first_vertex;
            if (local < 0) continue;
            if (local < ch.num_rigid && size_t(local) < ch.rigid.size()) {
                const ChunkRaw::CpuVertex& cv = ch.rigid[size_t(local)];
                v.pos = cv.pos;
                v.normal = cv.normal;
                v.tangent = cv.tangent;
                v.u = cv.u;
                v.v = cv.v;
                const int32_t bone = global_bone(int32_t(chunk_index), cv.bone[0]);
                if (bone >= 0) {
                    v.bone[0] = uint8_t(bone);
                    v.weight[0] = 255;
                }
            } else {
                const int32_t soft = local - ch.num_rigid;
                if (soft < 0 || size_t(soft) >= ch.soft.size()) continue;
                const ChunkRaw::CpuVertex& cv = ch.soft[size_t(soft)];
                v.pos = cv.pos;
                v.normal = cv.normal;
                v.tangent = cv.tangent;
                v.u = cv.u;
                v.v = cv.v;
                int written = 0;
                for (int k = 0; k < 4; ++k) {
                    if (!cv.weight[k]) continue;
                    const int32_t bone = global_bone(int32_t(chunk_index), cv.bone[k]);
                    if (bone < 0) continue;
                    v.bone[written] = uint8_t(bone);
                    v.weight[written] = cv.weight[k];
                    ++written;
                }
            }
        }
    }
    out->num_uv_sets = 1;
    out->bytes_positions = size_t(out->vertices.size()) * (out->packed_positions ? 4 : 12);
    out->bytes_uvs = size_t(out->vertices.size()) * (out->full_precision_uvs ? 8 : 4);
    out->bytes_influences = size_t(out->vertices.size()) * 8;

    out->sections.reserve(raw_sections.size());
    for (const SectionRaw& rs : raw_sections) {
        SkelSection s;
        s.material_index = rs.material;
        if (rs.material >= 0 && size_t(rs.material) < out->materials.size())
            s.material = out->materials[size_t(rs.material)];
        s.first_index = rs.first_index < 0 ? 0 : uint32_t(rs.first_index);
        s.index_count = uint32_t(rs.triangles) * 3u;
        if (s.first_index > out->indices.size()) s.first_index = 0;
        if (s.first_index + s.index_count > out->indices.size())
            s.index_count = uint32_t(out->indices.size()) - s.first_index;
        if (s.index_count) out->sections.push_back(s);
    }

    out->ok = true;
    if (error) error->clear();
    return true;
}

bool read_skeletal_mesh(const uint8_t* data, size_t size, size_t pos, Package* pkg, Linker* lk,
                        SkelMesh* out, std::string* error, SkelPlatform platform, uint32_t level) {
    return read_skeletal_mesh_data(data,size,pos,pkg,lk,out,error,false,platform,level);
}

// Retail GetAnimationPose (SPEC-W1-vorpal-slide-and-pose): a mesh with
// bUseRefBoxBone extracts and locks root motion on the RefBox bone.
static void mark_root_motion_bone(const Object* mesh, SkelMesh* out) {
    Property* flag = mesh->cls ? mesh->cls->find_prop(names().make("bUseRefBoxBone")) : nullptr;
    if (flag && flag->pk == PropKind::Bool && mesh->props && bool_get(flag, mesh->props + flag->offset))
        for (size_t i = 0; i < out->bones.size(); ++i)
            if (out->bones[i].name == "RefBox") out->root_motion_bone = int32_t(i);
}

constexpr size_t kSkeletonPrefix = 16*1024;

static bool load_mesh_data(Linker& lk, Object* mesh, SkelMesh* out, std::string* error,
                           bool bones_only, SkelPlatform platform, uint32_t level = 0) {
    perf::FrameTimer timer(&perf::FrameTimers::mesh);
    out->ok = false;
    if (!mesh || !mesh->package || mesh->export_index < 0) {
        out->error = "not a package export";
        if (error) *error = out->error;
        return false;
    }
    const auto index = size_t(mesh->export_index);
    const auto& package = *mesh->package;
    CookedBody body;
    out->name = names().str(mesh->name);
    if (bones_only && index < package.exports().size() &&
        package.exports()[index].serial_size > int32_t(kSkeletonPrefix) &&
        read_cooked_body_prefix(package,index,kSkeletonPrefix,&body)) {
        SkelMesh prefix;
        if (read_skeletal_mesh_data(body.data,body.size,body.tail,mesh->package,&lk,&prefix,nullptr,true,platform)) {
            prefix.name = std::move(out->name);
            *out = std::move(prefix);
            mark_root_motion_bone(mesh, out);
            if (error) error->clear();
            return true;
        }
    }
    if (!read_cooked_body(package,index,&body)) {
        out->error = body.error;
        if (error) *error = out->error;
        return false;
    }
    if (!read_skeletal_mesh_data(body.data,body.size,body.tail,mesh->package,&lk,out,error,bones_only,platform,level))
        return false;
    mark_root_motion_bone(mesh, out);
    return true;
}

bool load_skeletal_mesh(Linker& lk, Object* mesh, SkelMesh* out, std::string* error,
                        SkelPlatform platform, uint32_t level) {
    return load_mesh_data(lk,mesh,out,error,false,platform,level);
}

bool load_skeletal_bind_pose(Linker& lk, Object* mesh, SkelMesh* out, std::string* error) {
    return load_mesh_data(lk,mesh,out,error,true,SkelPlatform::Xenon);
}

bool peek_skeletal_bind_pose(Linker& lk, Object* mesh, SkelMesh* out) {
    perf::FrameTimer timer(&perf::FrameTimers::mesh);
    if (!mesh || !mesh->package || mesh->export_index < 0) return false;
    CookedBody body;
    out->name = names().str(mesh->name);
    if (!read_cooked_body_prefix(*mesh->package,size_t(mesh->export_index),kSkeletonPrefix,&body,true) ||
        !read_skeletal_mesh_data(body.data,body.size,body.tail,mesh->package,&lk,out,nullptr,true,SkelPlatform::Xenon))
        return false;
    mark_root_motion_bone(mesh, out);
    return true;
}

}  // namespace amr
