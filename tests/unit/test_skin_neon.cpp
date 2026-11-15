#include "test.h"
#include "vita/alice_file.h"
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
