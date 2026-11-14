// Exercise the production converter rather than a second implementation of
// its UV math. Renaming its CLI keeps the helpers private to this test TU.
#define main amr_meshes_cli_for_test
#include "../../src/host/amr_meshes.cpp"
#undef main
#include "vita/scene_file.h"
#include "test.h"
#include <unistd.h>

TEST(scene_lightmap_component_charts_share_batch) {
    Scene scene;
    SlotTable slots;
    MaterialInfo material;
    material.name = "synthetic";
    RenderMesh mesh;
    mesh.vertices.resize(3);
    mesh.vertices[0].pos = {1, 2, 3};
    mesh.vertices[1].pos = {2, 2, 3};
    mesh.vertices[2].pos = {1, 3, 3};
    for (auto& v : mesh.vertices) { v.u=.25f; v.v=.75f; v.u2=.5f; v.v2=.25f; }
    mesh.indices = {0, 1, 2};
    RenderSection section;
    section.index_count=3;
    float matrix[16] = {}; for (int k=0;k<4;++k) matrix[5*k]=1;
    LightMapBinding first, second;
    first.uv_scale[0]=.25f; first.uv_scale[1]=.5f;
    first.uv_bias[0]=.125f; first.uv_bias[1]=.25f;
    second.uv_scale[0]=.5f; second.uv_scale[1]=.25f;
    second.uv_bias[0]=.5f; second.uv_bias[1]=.625f;
    auto& a=get_slot(&slots,&scene,material,"atlas","synthetic",0,0);
    CHECK(add_mesh_section(&a,&scene,mesh,section,matrix,{1,1,1},0,&first));
    auto& b=get_slot(&slots,&scene,material,"atlas","synthetic",0,0);
    CHECK(&a==&b);
    CHECK(add_mesh_section(&b,&scene,mesh,section,matrix,{1,1,1},0,&second));
    CHECK_EQ(b.verts.size(),6u);
    CHECK_NEAR(b.verts[0].u2,.25f,1e-7);
    CHECK_NEAR(b.verts[0].v2,.375f,1e-7);
    CHECK_NEAR(b.verts[3].u2,.75f,1e-7);
    CHECK_NEAR(b.verts[3].v2,.6875f,1e-7);
    for(int k=0;k<3;++k) {
        CHECK_NEAR(b.verts[k].u,b.verts[k+3].u,0);
        CHECK_NEAR(b.verts[k].v,b.verts[k+3].v,0);
        CHECK_NEAR(b.verts[k].pos.x,b.verts[k+3].pos.x,0);
        CHECK_NEAR(b.verts[k].pos.y,b.verts[k+3].pos.y,0);
        CHECK_NEAR(b.verts[k].pos.z,b.verts[k+3].pos.z,0);
    }
    flush_slot(&b,&scene);
    CHECK_EQ(scene.draws.size(),1u);
    CHECK_EQ(scene.draws[0].binding,-1);
    CHECK_EQ(scene.draws[0].lightmap,0);
}

TEST(scene_lightmap_unlit_and_bound_paths_roundtrip) {
    Scene scene;
    SlotTable slots;
    MaterialInfo material; material.name="synthetic";
    RenderMesh mesh; mesh.vertices.resize(3); mesh.indices={0,1,2};
    mesh.vertices[0].pos={1,2,3}; mesh.vertices[1].pos={2,2,3}; mesh.vertices[2].pos={1,3,3};
    for(auto& v:mesh.vertices) {v.u=.25f;v.v=.75f;v.u2=.5f;v.v2=.25f;}
    RenderSection section; section.index_count=3;
    float matrix[16]={}; for(int k=0;k<4;++k)matrix[5*k]=1;
    matrix[12]=100; matrix[13]=200; matrix[14]=300;
    auto& unlit=get_slot(&slots,&scene,material,"atlas","unlit",0,-1);
    CHECK(add_mesh_section(&unlit,&scene,mesh,section,matrix,{2,3,4},0,nullptr));
    CHECK_NEAR(unlit.verts[0].u2,.5,0); CHECK_NEAR(unlit.verts[0].v2,.25,0);
    CHECK_NEAR(unlit.verts[0].pos.x,102,0); CHECK_NEAR(unlit.verts[0].pos.y,206,0);
    CHECK_NEAR(unlit.verts[0].pos.z,312,0);
    flush_slot(&unlit,&scene);
    LightMapBinding lm; lm.uv_scale[0]=.25f;lm.uv_scale[1]=.5f;lm.uv_bias[0]=.125f;lm.uv_bias[1]=.25f;
    auto& bound=get_slot(&slots,&scene,material,"atlas","bound",0,0,0);
    CHECK(add_mesh_section(&bound,&scene,mesh,section,matrix,{2,3,4},0,&lm));
    flush_slot(&bound,&scene);
    SceneBinding binding; binding.actor="actor";binding.component="component";binding.level="level";
    for(int k=0;k<4;++k)binding.baked_actor[5*k]=1;
    scene.bindings.push_back(binding);
    scene.lightmaps.emplace_back(); scene.lightmaps[0].texture="atlas";
    char path[]="/tmp/amr-lightmap-roundtrip-XXXXXX";
    int fd=mkstemp(path); CHECK(fd>=0); if(fd<0)return; close(fd);
    std::string error;
    CHECK(write_scene_file(&scene,path,&error));
    vita::SceneData decoded; CHECK(vita::load_scene_file(path,&decoded,&error)); unlink(path);
    CHECK_EQ(decoded.draws.size(),2u); CHECK_EQ(decoded.bindings.size(),1u);
    CHECK_EQ(decoded.draws[0].binding_index,-1); CHECK_EQ(decoded.draws[1].binding_index,0);
    CHECK_NEAR(half_to_float(decoded.vertices[0].u2),.5,0);
    CHECK_NEAR(half_to_float(decoded.vertices[3].u2),.25,0);
    CHECK_NEAR(half_to_float(decoded.vertices[3].v2),.375,0);
    CHECK_NEAR(decoded.vertices[0].x,decoded.vertices[3].x,0);
    CHECK_EQ(decoded.indices[0],decoded.indices[3]);
}

TEST(scene_lightmap_cooked_components_end_to_end) {
    const char* package_env=std::getenv("AMR_PACKAGE_DIR");
    const char* texture_env=std::getenv("AMR_TEXTURE_DIR");
    const char* baseline_env=std::getenv("AMR_BOUND_SCENE");
    CHECK(package_env && texture_env && baseline_env); if(!package_env||!texture_env||!baseline_env)return;
    std::string dir=package_env,error;
    char output[]="/tmp/amr-cooked-lightmap-XXXXXX";
    char* made=mkdtemp(output); CHECK(made); if(!made)return;
    const char* candidate=std::getenv("AMR_CONVERTED_SCENE");
    std::string scene_path=candidate?candidate:std::string(output)+"/Chapter1_L1.vsc";
    if(!candidate) {
        std::vector<std::string> args={"amr_meshes","--packages",dir,"--textures",texture_env,
            "--scene",output,"--no-obj","--no-render"};
        std::vector<char*> argv;for(auto& a:args)argv.push_back(a.data());
        CHECK_EQ(amr_meshes_cli_for_test(int(argv.size()),argv.data()),0);
    }
    vita::SceneData converted,baseline;
    CHECK(vita::load_scene_file(scene_path,&converted,&error));
    CHECK(vita::load_scene_file(baseline_env,&baseline,&error));
    CHECK_EQ(converted.vertices.size(),baseline.vertices.size());
    CHECK_EQ(converted.indices.size(),baseline.indices.size());
    // Directional scales split the former colour-only batches. Compare the
    // geometry canonically below, rather than requiring obsolete draw order.
    CHECK(converted.textures==baseline.textures);
    Linker lk;
    for(const char* n:kBasePackages) {auto p=Package::load_file(dir+"/"+n+".upk",&error);CHECK(p);if(!p)return;lk.add_package(std::move(p));}
    for(const char* n:{"Chapter1_L1_P","Chapter1_L1_Doctor_Ins"}) {
        auto p=Package::load_file(dir+"/"+n+".upk",&error);CHECK(p);if(!p)return;lk.add_package(std::move(p));
    }
    lk.link();CHECK(instantiate_all(lk,nullptr));
    // The converter now applies the cooked material tiling to UV0, so a vertex
    // is compared as baseline * material scale. Position and normals must stay
    // bit-identical, and the scale comes from the same resolver the converter
    // uses, not from a second copy of the material table.
    std::unordered_map<std::string,std::array<float,2>> uv_scale;
    for(Object* o:lk.objects()) {
        if(!o||!o->cls)continue;
        const std::string n=names().str(o->name);
        if(uv_scale.count(n))continue;
        if(class_named(o,"MaterialInstanceConstant")||class_named(o,"MaterialInstance")||
           class_named(o,"Material")) {
            MaterialInfo mi=resolve_material(lk,o);
            uv_scale[n]={mi.uv_scale[0],mi.uv_scale[1]};
        }
    }
    auto vertices_by_material = [&](const vita::SceneData& scene, bool scale_uv) {
        std::map<std::string,std::vector<vita::SceneVertex>> result;
        for (const auto& d:scene.draws) {
            const auto& m=scene.materials.at(size_t(d.material_index));
            const auto scale=uv_scale.at(m.name);
            const std::string key=m.name+"|"+std::to_string(m.flags)+"|"+
                std::to_string(d.flags)+"|"+std::to_string(d.binding_index);
            auto& v=result[key];
            for (uint32_t k=0;k<d.vertex_count;++k) {
                auto x=scene.vertices.at(size_t(d.first_vertex)+k);
                if (scale_uv) {x.u=float_to_half(half_to_float(x.u)*scale[0]);
                               x.v=float_to_half(half_to_float(x.v)*scale[1]);}
                v.push_back(x);
            }
        }
        for(auto& group:result) std::sort(group.second.begin(),group.second.end(),[](const auto& a,const auto& b) {
            int c=std::memcmp(&a,&b,12); if(c)return c<0;
            c=std::memcmp(&a.nx,&b.nx,4);if(c)return c<0;
            if(a.u!=b.u)return half_to_float(a.u)<half_to_float(b.u);
            return half_to_float(a.v)<half_to_float(b.v);
        });
        return result;
    };
    auto actual=vertices_by_material(converted,false),expected=vertices_by_material(baseline,true);
    CHECK_EQ(actual.size(),expected.size());
    for(const auto& group:expected) {
        CHECK(actual.count(group.first));if(!actual.count(group.first))continue;
        const auto& a=actual.at(group.first);const auto& b=group.second;
        CHECK_EQ(a.size(),b.size());
        for(size_t k=0;k<std::min(a.size(),b.size());++k) {
            CHECK(std::memcmp(&a[k],&b[k],12)==0);
            CHECK(std::memcmp(&a[k].nx,&b[k].nx,4)==0);
            const double eu=half_to_float(b[k].u),ev=half_to_float(b[k].v);
            CHECK_NEAR(double(half_to_float(a[k].u)),eu,1e-3+3e-3*std::fabs(eu));
            CHECK_NEAR(double(half_to_float(a[k].v)),ev,1e-3+3e-3*std::fabs(ev));
        }
    }
    auto triangles = [](const vita::SceneData& scene) {
        std::vector<std::string> out;
        for(const auto& d:scene.draws) for(uint32_t j=0;j<d.index_count;j+=3) {
            std::string sig=scene.materials.at(size_t(d.material_index)).name+"|";
            for(uint32_t k=0;k<3;++k) {
                const auto& v=scene.vertices.at(size_t(d.first_vertex)+scene.indices.at(size_t(d.first_index)+j+k));
                sig.append(reinterpret_cast<const char*>(&v),12);
                sig.append(reinterpret_cast<const char*>(&v.nx),4);
            }
            out.push_back(sig);
        }
        std::sort(out.begin(),out.end());return out;
    };
    CHECK(triangles(converted)==triangles(baseline));
    // Every cooked directional scale must survive batching, including values
    // shared by the same two atlas names. This fails the old colour-only key.
    size_t checked_scales=0;
    for(Object* o:lk.objects()) if(o && class_named(o,"StaticMeshComponent") && o->package &&
                                 o->package->name()=="Chapter1_L1_Doctor_Ins") {
        LightMapBinding binding;
        if(!read_static_mesh_component_lightmap(lk,o,&binding,&error)||!binding.valid)continue;
        bool found=false;
        for(const auto& lm:converted.lightmaps)
            if(std::memcmp(lm.color_scale,binding.color_scale,sizeof binding.color_scale)==0 &&
               std::memcmp(lm.directional_scale,binding.directional_scale,sizeof binding.directional_scale)==0)
                found=true;
        CHECK(found);++checked_scales;
    }
    CHECK_EQ(checked_scales,242u);
    Object* collection=lk.find("Chapter1_L1_Doctor_Ins.TheWorld.PersistentLevel.StaticMeshCollectionActor_13");
    CHECK(collection);if(!collection)return;
    ScriptArray* components=prop_array(collection,"StaticMeshComponents");
    std::vector<float> matrices;CHECK(collision_collection_matrices(collection,&matrices)>0);
    CHECK(components && components->data);if(!components||!components->data)return;
    LightMapBinding bindings[2];unsigned total_checked=0;
    const char* wanted[]={"StaticMeshActor_0_SMC","StaticMeshActor_110_SMC"};
    for(int fixture=0;fixture<2;++fixture) {
        Object* component=lk.find(collection->path()+"."+wanted[fixture]);CHECK(component);if(!component)return;
        CHECK(read_static_mesh_component_lightmap(lk,component,&bindings[fixture],&error));
        auto& lm=bindings[fixture];CHECK(lm.valid);
        int ci=-1;auto** objects=static_cast<Object**>(components->data);
        for(int i=0;i<components->num;++i)if(objects[i]==component)ci=i;
        CHECK(ci>=0);if(ci<0)return;
        RenderMesh mesh;CHECK(load_static_mesh(lk,prop_object(component,"StaticMesh"),&mesh,&error));
        const Vec3 scale=prop_vec(component,"Scale3D",v3(1,1,1));
        unsigned checked=0;
        for(const auto& vertex:mesh.vertices) {
            const Vec3 world=transform_point(matrices.data()+ci*16,scale,vertex.pos);
            const float eu=half_to_float(float_to_half(vertex.u2*lm.uv_scale[0]+lm.uv_bias[0]));
            const float ev=half_to_float(float_to_half(vertex.v2*lm.uv_scale[1]+lm.uv_bias[1]));
            bool found=false,correct=false;
            for(const auto& v:converted.vertices) if(std::fabs(v.x-world.x)<.001 &&
                std::fabs(v.y-world.y)<.001 && std::fabs(v.z-world.z)<.001 &&
                v.u==float_to_half(vertex.u) && v.v==float_to_half(vertex.v)) {
                found=true;correct|=v.u2==float_to_half(eu)&&v.v2==float_to_half(ev);
            }
            CHECK(found);CHECK(correct);++checked;
        }
        total_checked+=checked;
        std::printf("    cooked chart %s checked %u vertices, scale %.9f %.9f bias %.9f %.9f\n",wanted[fixture],checked,lm.uv_scale[0],lm.uv_scale[1],lm.uv_bias[0],lm.uv_bias[1]);
    }
    CHECK(bindings[0].color==bindings[1].color);
    for(int k=0;k<3;++k)CHECK_NEAR(bindings[0].color_scale[k],bindings[1].color_scale[k],0);
    CHECK(bindings[0].uv_scale[0]!=bindings[1].uv_scale[0]);
    CHECK(bindings[0].uv_bias[0]!=bindings[1].uv_bias[0]);
    CHECK(total_checked>0);
    if(!candidate)unlink(scene_path.c_str());rmdir(output);
}

TEST(lightmap_directional_coefficients_are_unsigned_and_scaled) {
    const float color[3] = {1,1,1};
    const float zero[3] = {0,0,0}, unit[3] = {1,1,1}, scale[3] = {3,6,9};
    const float red[3] = {1,0,0};
    CHECK_NEAR(vita::flat_directional_light(zero,scale),0,0);
    CHECK_NEAR(vita::flat_directional_light(unit,unit),1,1e-7);
    CHECK_NEAR(vita::flat_directional_light(red,scale),1,1e-7);
    CHECK_NEAR(vita::flat_directional_light(color,scale),6,1e-7);
}
TEST(lightmap_xbox_transfer_anchors_and_monotonicity) {
    CHECK_NEAR(vita::xbox_gamma_to_linear(0),0,0);
    CHECK_NEAR(vita::xbox_gamma_to_linear(1),1,0);
    CHECK_NEAR(vita::xbox_gamma_to_linear(64.0f/255),64.0f/1023,1e-7);
    CHECK_NEAR(vita::xbox_gamma_to_linear(96.0f/255),128.0f/1023,1e-7);
    CHECK_NEAR(vita::xbox_gamma_to_linear(192.0f/255),516.0f/1023,1e-7);
    float last=-1;
    for (int i=0;i<256;++i) {
        const float x=i/255.0f, linear=vita::xbox_gamma_to_linear(x);
        CHECK(linear>=last); last=linear;
        CHECK_NEAR(vita::xbox_linear_to_gamma(linear),x,1.01/255);
    }
    CHECK_NEAR(vita::xbox_linear_to_gamma(0),0,0);
    CHECK_NEAR(vita::xbox_linear_to_gamma(1),1,0);
    CHECK_NEAR(vita::xbox_linear_to_gamma(8),1,0); // display clamps, not a tone map
}

TEST(lightmap_preview_sampler_filters_at_texel_centres) {
    Image im; im.w=im.h=2;
    im.rgba={255,0,0,255, 0,255,0,255, 0,0,255,255, 0,0,0,255};
    std::vector<Image> images{im};float c[4];
    sample_image(images,0,.25f,.25f,c,true);
    CHECK_NEAR(c[0],1,0); CHECK_NEAR(c[1],0,0);
    sample_image(images,0,.5f,.5f,c,true);
    for(int k=0;k<3;++k)CHECK_NEAR(c[k],.25f,1e-7);
    CHECK_NEAR(c[3],1,0);
    sample_image(images,0,1.25f,-.75f,c,true);
    CHECK_NEAR(c[0],1,0);CHECK_NEAR(c[2],0,0);
    sample_image(images,0,.5f,.5f,c,false);
    CHECK_NEAR(c[0],0,0);CHECK_NEAR(c[1],0,0);CHECK_NEAR(c[2],0,0);
}
