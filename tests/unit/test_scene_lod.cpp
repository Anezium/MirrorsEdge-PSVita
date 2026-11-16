#include "test.h"
#include "vita/scene_lod.h"
using namespace amr::vita;
TEST(lod_options_are_strict_and_disabled_by_default){SceneLodOptions o;CHECK(!o.enabled);CHECK(o.set("lod","1"));CHECK(o.enabled);CHECK(!o.set("lod","2"));CHECK(!o.set("lod_bias","nan"));CHECK(!o.set("lod_bias","9"));CHECK(!o.set("lod_bias","1 junk"));CHECK(o.set("lod_bias","-2"));CHECK_EQ(o.bias,-2.f);}
TEST(lod_screen_error_has_hysteresis_and_protects_near_geometry){SceneLodCluster c;c.bounds={{100,-1,-1},{102,1,1}};c.error[1]=.2;c.error[2]=.4;Camera cam;cam.fov_y=camera_vertical_fov(90,960.f/544);CHECK_EQ(scene_lod_choice(c,cam,960,0,-1),1);c.error[1]=.19;CHECK_EQ(scene_lod_choice(c,cam,960,0,0),0);CHECK_EQ(scene_lod_choice(c,cam,960,0,1),1);cam.x=100;CHECK_EQ(scene_lod_choice(c,cam,960,8,2),0);}
TEST(lod_plan_culls_and_submits_one_level_then_caches_selection){SceneLods l;l.groups={0};SceneLodCluster c;c.bounds={{100,-1,-1},{102,1,1}};c.first[0]=0;c.first[1]=3;c.first[2]=6;c.count[0]=c.count[1]=c.count[2]=3;l.indices={0,1,2,0,1,2,0,1,2};l.clusters={c};std::vector<SceneDraw>source(1),draws;std::vector<uint32_t>indices;std::vector<float>centers;std::vector<int>selection;Camera cam;CHECK(scene_lod_plan(l,source,cam,960,960.f/544,0,&selection,&draws,&indices,&centers));CHECK_EQ(indices.size(),3u);CHECK_EQ(draws.size(),1u);CHECK(!scene_lod_plan(l,source,cam,960,960.f/544,0,&selection,&draws,&indices,&centers));cam.yaw=3.14159265;CHECK(scene_lod_plan(l,source,cam,960,960.f/544,0,&selection,&draws,&indices,&centers));CHECK(indices.empty());}

TEST(lod_sidecar_binds_source_and_rejects_corruption){
    const std::string vsc="dm-lod-test-source.tmp",side=vsc+".vsl";{FILE*f=std::fopen(vsc.c_str(),"wb");CHECK(f);if(!f)return;std::fputs("source identity",f);std::fclose(f);}
    SceneData data;data.vertices.resize(3);data.vertices[0].x=100;data.vertices[1].x=101;data.vertices[2].x=102;
    data.indices={0,1,2};SceneDraw draw;draw.vertex_count=3;draw.index_count=3;data.draws={draw};
    SceneLods l;l.levels={"Level"};l.groups={0};l.indices={0,1,2,0,1,2,0,1,2};SceneLodCluster c;c.bounds={{100,0,0},{102,0,0}};for(int k=0;k<3;++k){c.first[k]=k*3;c.count[k]=3;}l.clusters={c};
    std::string error;SceneLods loaded;
    CHECK(write_scene_lods(side,vsc,l,&error));CHECK(load_scene_lods(side,vsc,data,&loaded,&error));CHECK_EQ(loaded.indices.size(),9u);
    l.clusters[0].bounds.hi[0]=101;CHECK(write_scene_lods(side,vsc,l,&error));CHECK(!load_scene_lods(side,vsc,data,&loaded,&error));
    l.clusters[0]=c;l.indices[0]=1;CHECK(write_scene_lods(side,vsc,l,&error));CHECK(!load_scene_lods(side,vsc,data,&loaded,&error));
    l.indices[0]=0;l.indices[3]=999;CHECK(write_scene_lods(side,vsc,l,&error));CHECK(!load_scene_lods(side,vsc,data,&loaded,&error));
    l.indices[3]=0;CHECK(write_scene_lods(side,vsc,l,&error));{FILE*f=std::fopen(vsc.c_str(),"ab");CHECK(f);if(f){std::fputs("changed",f);std::fclose(f);}}CHECK(!load_scene_lods(side,vsc,data,&loaded,&error));
    std::remove(vsc.c_str());std::remove(side.c_str());
}

TEST(lod_fast_frustum_matches_corner_oracle){
    SceneLods l;l.groups={0};std::vector<SceneDraw>source(1),draws;std::vector<uint32_t>indices;std::vector<float>centers;std::vector<int>selection;
    Camera cam;cam.x=-54030;cam.y=-134505;cam.z=-128152;cam.yaw=1.895807;cam.pitch=-.100803;
    for(int i=0;i<1000;++i){SceneLodCluster c;float x=cam.x+float((i*733)%40000-20000),y=cam.y+float((i*997)%40000-20000),z=cam.z+float((i*431)%10000-5000);c.bounds={{x,y,z},{x+500,y+300,z+200}};for(int k=0;k<3;++k){c.first[k]=0;c.count[k]=3;}l.clusters.push_back(c);}l.indices={0,1,2};
    CHECK(scene_lod_plan(l,source,cam,960,960.f/544,0,&selection,&draws,&indices,&centers));float m[16];camera_view_projection(cam,960.f/544,m);
    for(size_t i=0;i<l.clusters.size();++i)CHECK((selection[i]>=0)==scene_bounds_visible(l.clusters[i].bounds,m));
}
