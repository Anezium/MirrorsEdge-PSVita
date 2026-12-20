#include "test.h"
#include "vita/alice_file.h"
#include "vita/me_skin.h"
#include <cstring>
using namespace amr;
using namespace amr::vita;
TEST(skin_neon_oracle_ranges_cadence_and_invalid_influences) {
    AliceMesh mesh; mesh.vertices.resize(131); mesh.bind_normals.resize(131*4);
    std::vector<Mat4> palette(4);
    for(int b=0;b<4;++b) palette[b]=alice_actor_matrix_scaled({float(b*31),-23,48},b*2345,1.25f);
    for(size_t i=0;i<131;++i) {
        auto& v=mesh.vertices[i]; v.pos={float(i)*.13f,-17,23}; v.u=17; v.v=35;
        for(int k=0;k<4;++k) { v.bone[k]=(i+k)%6; v.weight[k]=i%5>size_t(k) ? uint8_t(17+k*37) : 0; }
        mesh.bind_normals[i*4]=165; mesh.bind_normals[i*4+1]=143; mesh.bind_normals[i*4+2]=232;
    }
    alice_prepare_skin_stream(&mesh);
    std::vector<float> rot; alice_normal_palette(palette,&rot);
    std::vector<AliceDrawVertex> scalar(131),neon(131);
    for(bool normals : {true,false,true}) {
        set_skin_impl(SkinImpl::Scalar);
        alice_skin_vertices_range(mesh,palette,rot,scalar.data(),3,130,normals);
        set_skin_impl(SkinImpl::Neon);
        alice_skin_vertices_range(mesh,palette,rot,neon.data(),3,130,normals);
        for(size_t i=0;i<scalar.size();++i) {
            CHECK_NEAR(scalar[i].x,neon[i].x,0.0001);
            CHECK_NEAR(scalar[i].y,neon[i].y,0.0001);
            CHECK_NEAR(scalar[i].z,neon[i].z,0.0001);
            CHECK(std::abs(int(scalar[i].nx)-neon[i].nx)<=1);
            CHECK(std::abs(int(scalar[i].ny)-neon[i].ny)<=1);
            CHECK(std::abs(int(scalar[i].nz)-neon[i].nz)<=1);
            CHECK(scalar[i].u==neon[i].u && scalar[i].v==neon[i].v);
            if(i<3 || i>=130) CHECK(std::memcmp(&scalar[i],&neon[i],sizeof(scalar[i]))==0);
        }
    }
    set_skin_impl(SkinImpl::Scalar);
}

TEST(me_skin_vsk_normals_and_positions_match_split_draws) {
    constexpr size_t count = 267;
    AliceMesh mesh;
    mesh.vertices.resize(count);
    mesh.bind_normals.resize(4 * count);
    mesh.bones.resize(7);
    std::vector<Mat4> palette;
    for (size_t i = 0; i < mesh.bones.size(); ++i)
        palette.push_back(alice_actor_matrix_scaled({float(i * 35), -23.f, 48.f}, int(i * 3341), 1.25f));
    for (size_t i = 0; i < count; ++i) {
        auto& v = mesh.vertices[i];
        v.pos = {float(i) * .13f, -17.f, 23.f};
        v.u = uint16_t(i);
        v.v = uint16_t(2 * i);
        for (size_t k = 0; k < 4; ++k) {
            v.bone[k] = uint8_t((i + k) % palette.size());
            v.weight[k] = k < i % 5 ? uint8_t(17 + k * 37) : 0;
        }
        mesh.bind_normals[i * 4] = i % 2 ? 165 : 128;
        mesh.bind_normals[i * 4 + 1] = i % 2 ? 143 : 128;
        mesh.bind_normals[i * 4 + 2] = i % 2 ? 232 : 255;
    }
    alice_prepare_skin_stream(&mesh);
    std::vector<float> normals;
    me_skin::normal_palette(palette, normals);
    CHECK_EQ(normals.size(), palette.size() * 9 + 1);
    std::vector<AliceDrawVertex> expected(count);
    for (auto& vertex : expected) {
        vertex.reserved = 137;
        vertex.u2 = 0x7d37;
        vertex.v2 = 0xbe40;
    }
    auto actual = expected;
    const auto previous = skin_impl();
    set_skin_impl(SkinImpl::Scalar);
    alice_skin_vertices_range(mesh, palette, normals, expected.data(), 3, count - 2);
    set_skin_impl(SkinImpl::Neon);
    const me_skin::Segment range{&mesh, &palette, &normals, actual.data(), count};
    me_skin::skin_range(range, 3, count / 2);
    me_skin::skin_range(range, count / 2, count - 2);
    set_skin_impl(previous);
    CHECK(std::memcmp(expected.data(), actual.data(), count * sizeof(AliceDrawVertex)) == 0);
}
