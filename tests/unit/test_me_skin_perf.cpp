#include "test.h"
#include "vita/me_skin.h"
#include "vita/me_sp01_vita.h"
#include "vita/skin_workers.h"

#include <cstring>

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
