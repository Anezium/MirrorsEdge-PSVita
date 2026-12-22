#include "test.h"
#include "vita/me_skin.h"
#include "vita/skin_kernel.h"
#include "vita/me_sp01_vita.h"
#include "vita/skin_workers.h"

#include <cmath>
#include <cstring>
#include <random>

using namespace amr;
using namespace amr::vita;

TEST(me_sp01_skin_chunked_direct_cached_and_retained_match_scalar) {
    AliceMesh mesh;
    mesh.bones.resize(4);
    std::vector<Mat4> palette;
    for (int i = 0; i < 4; ++i)
        palette.push_back(alice_actor_matrix_scaled({float(i * 35), -23.f, 48.f}, i * 16384, 1.25f));
    std::vector<float> normals;
    me_skin::normal_palette(palette, normals);
    const auto previous = skin_impl();
    for (size_t count : {1u, 255u, 256u, 257u, 4099u}) {
        mesh.vertices.resize(count);
        mesh.bind_normals.resize(4 * count);
        for (size_t i = 0; i < count; ++i) {
            auto& v = mesh.vertices[i];
            v.pos = {float(i) * .13f, -17.f, 23.f};
            v.u = uint16_t(i);
            v.v = uint16_t(2 * i);
            // All influence masks, including holes with invalid unused indices,
            // non-255 totals, rigid vertices and nearly cancelling rotations.
            const unsigned mask = i % 16;
            for (unsigned k = 0; k < 4; ++k) {
                v.weight[k] = (mask & (1u << k)) ? uint8_t(1 + (i / 16 + k * 37) % 255) : 0;
                v.bone[k] = v.weight[k] ? uint8_t((i + k) % 4) : 255;
            }
            if (mask == 1) v.weight[0] = 255;
            if (mask == 5) { v.weight[0] = 127; v.weight[2] = 128; }
            mesh.bind_normals[4*i] = 253;
            mesh.bind_normals[4*i+1] = 128;
            mesh.bind_normals[4*i+2] = 128;
        }
        alice_prepare_skin_stream(&mesh);
        AliceDrawVertex sentinel;
        sentinel.reserved = 137;
        sentinel.u2 = 0x7d37;
        sentinel.v2 = 0xbe40;
        const std::vector<AliceDrawVertex> blank(count + 2, sentinel);
        auto reference = blank;
        set_skin_impl(SkinImpl::Scalar);
        alice_skin_vertices_range(mesh, palette, normals, reference.data() + 1, 0, count);
        set_skin_impl(SkinImpl::Neon);
        for (unsigned lanes : {1u, 2u}) {
            SkinWorkers workers(lanes);
            auto direct = blank, cache = blank, upload = blank, retained = blank;
            auto saved = reference;
            Sp01SkinSegment segments[] = {
                {&mesh, &palette, &normals, direct.data() + 1, nullptr},
                {&mesh, nullptr, nullptr, retained.data() + 1, saved.data() + 1},
                {&mesh, &palette, &normals, upload.data() + 1, cache.data() + 1},
            };
            Sp01SkinBatch batch{segments, 3};
            auto run = [&] { batch.run_lane(); };
            workers.run_auxiliary(run, run);
            for (auto* result : {&direct, &cache, &upload, &retained, &saved})
                CHECK(std::memcmp(result->data(), reference.data(), reference.size() * sizeof(sentinel)) == 0);
        }
    }
    set_skin_impl(previous);
}

namespace {
// The two layouts of one mesh. A cooked mesh always holds full or empty weights.
struct TwoLayouts {
    AliceMesh split, lines;
    void prepare(std::vector<uint8_t> normals) {
        lines = split;
        split.bind_normals = lines.bind_normals = std::move(normals);
        alice_prepare_skin_stream(&split);
        CHECK(alice_prepare_skin_lines(&lines));
        CHECK(lines.bind_normals.empty() && lines.skin_stream.empty());
        CHECK_EQ(reinterpret_cast<uintptr_t>(lines.lines.data()) % sizeof(SkinLine), 0u);
    }
};

size_t different(const TwoLayouts& mesh, const std::vector<Mat4>& palette, bool regular, size_t chunk) {
    const size_t count = mesh.split.vertices.size();
    std::vector<float> normals;
    me_skin::normal_palette(palette, normals);
    SkinPalette bones;
    bones.build(palette);
    CHECK_EQ(bones.regular, regular);
    std::vector<AliceDrawVertex> old(count + 2), now(count + 2);
    for (auto& v : old) v = {}, v.nx = 1;
    for (auto& v : now) v = {}, v.nx = 1, v.reserved = 0;
    for (size_t at = 0; at < count; at += chunk) {
        me_skin::skin_split_range(mesh.split, palette, normals, old.data() + 1, at, std::min(count, at + chunk));
        skin_lines_range(mesh.lines, bones, now.data() + 1, at, std::min(count, at + chunk));
    }
    size_t bad = 0;
    for (size_t i = 0; i < old.size(); ++i) bad += std::memcmp(&old[i], &now[i], sizeof old[i]) != 0;
    return bad;
}
}  // namespace

// Same bits for every mix of influences, runs of rigid vertices of every
// length and alignment, negative zeros, blends that cancel, and bones that
// shrink or shear. The last ones must refuse the short cut, not lose a normal.
TEST(me_skin_lines_match_the_split_kernel) {
    const auto previous = skin_impl();
    std::mt19937 random(20261222);
    auto real = [&](float lo, float hi) { return lo + (hi - lo) * float(random() % 65536) / 65535.f; };
    for (const auto impl : {SkinImpl::Scalar, SkinImpl::Neon}) {
        set_skin_impl(impl);
        for (size_t count : {1u, 3u, 4u, 5u, 255u, 256u, 257u, 4099u}) {
            TwoLayouts mesh;
            constexpr size_t kBones = 32;
            mesh.split.bones.resize(kBones);
            mesh.split.vertices.resize(count);
            std::vector<uint8_t> normals(4 * count);
            for (size_t i = 0; i < count;) {
                // A stretch of vertices with the same number of influences.
                const unsigned influences = random() % 5;
                const uint8_t bone = uint8_t(random() % kBones);
                for (size_t left = 1 + random() % 11; left && i < count; --left, ++i) {
                    auto& v = mesh.split.vertices[i];
                    v.pos = {real(-90, 90), random() % 9 ? real(-90, 90) : -0.f, real(-5, 190)};
                    if (random() % 9 == 0) v.pos = {0.f, 0.f, 0.f};
                    v.u = uint16_t(random());
                    v.v = uint16_t(random());
                    unsigned rest = 255;
                    const unsigned first = random() % 4;
                    for (unsigned k = 0; k < influences; ++k) {
                        const unsigned slot = (first + k) % 4;
                        const unsigned more = influences - 1 - k;
                        const unsigned w = more ? 1 + random() % (rest - more) : rest;
                        rest -= w;
                        v.weight[slot] = uint8_t(w);
                        v.bone[slot] = influences == 1 ? bone : uint8_t(random() % kBones);
                    }
                    float n[3] = {real(-1, 1), real(-1, 1), real(-1, 1)};
                    const float length = std::sqrt(n[0]*n[0] + n[1]*n[1] + n[2]*n[2]);
                    for (int k = 0; k < 3; ++k)
                        normals[4*i + size_t(k)] =
                            pack_normal_unorm8((length > .01f ? n[k] / length : k == 2) * kNormalHeadroom);
                }
            }
            mesh.prepare(normals);
            CHECK(mesh.lines.unit_normals);
            for (int pose = 0; pose < 24; ++pose) {
                std::vector<Mat4> palette;
                for (size_t b = 0; b < kBones; ++b) {
                    BoneXform x;
                    x.rot = quat_normalize({real(-1, 1), real(-1, 1), real(-1, 1), real(-1, 1)});
                    x.pos = {real(-9000, 9000), real(-9000, 9000), pose % 5 ? real(-900, 900) : -0.f};
                    Mat4 m = mat4_from_xform(x);
                    const float actor = pose % 2 ? 1.25f : 1.f;
                    for (int c = 0; c < 12; ++c) m.m[c] *= actor;
                    // Every eighth pose has a bone that crushes one axis.
                    if (pose % 8 == 7 && b == 5)
                        for (int c = 0; c < 3; ++c) m.m[4 + c] *= .2f;
                    palette.push_back(m);
                }
                for (size_t chunk : {size_t(256), size_t(7)})
                    CHECK_EQ(different(mesh, palette, pose % 8 != 7, chunk), 0u);
            }
        }
    }
    set_skin_impl(previous);
}

// A bind normal that lost its length keeps the exact test as well.
TEST(me_skin_lines_keep_the_short_normal_test) {
    TwoLayouts mesh;
    mesh.split.bones.resize(1);
    mesh.split.vertices.resize(8);
    std::vector<uint8_t> normals(32, 128);
    for (auto& v : mesh.split.vertices) v.weight[0] = 255;
    normals[4 * 5 + 1] = 150;
    mesh.prepare(normals);
    CHECK(!mesh.lines.unit_normals);
    CHECK_EQ(different(mesh, {alice_actor_matrix_scaled({3, 4, 5}, 9000, 1.f)}, true, 256), 0u);
}

// The format holds what the VSK1 reader accepts, and nothing else.
TEST(me_skin_lines_refuse_unusual_weights) {
    AliceMesh mesh;
    mesh.bones.resize(2);
    mesh.vertices.resize(1);
    mesh.bind_normals.assign(4, 200);
    mesh.vertices[0].weight[0] = 254;
    CHECK(!alice_prepare_skin_lines(&mesh));
    mesh.vertices[0].weight[0] = 255;
    mesh.vertices[0].bone[0] = 2;
    CHECK(!alice_prepare_skin_lines(&mesh));
    mesh.vertices[0].bone[0] = 1;
    CHECK(alice_prepare_skin_lines(&mesh));
    mesh.bind_normals.clear();
    CHECK(!alice_prepare_skin_lines(&mesh));
}
