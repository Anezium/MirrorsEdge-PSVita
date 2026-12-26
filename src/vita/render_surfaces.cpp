#ifdef ME_VITA
#include "vita/render.h"
#include "vita/scene_batch.h"
#include <cstdlib>
#include <cstring>

namespace amr::vita {

bool Renderer::create_motion(LogFn log) {
    for (int vc=0;vc<2;++vc) {
        auto& m=motion_[vc];
        if (!load_program(vc ? "tex_move_vc_v" : "tex_move_lit_v","app0:shaders",true,&m.program,log)) return false;
        const auto find=[&](const char* name){ return sceGxmProgramFindParameterByName(m.program.gxm,name); };
        m.matrix=find("wvp");
        m.u=find("uRowU");
        m.v=find("uRowV");
        if (vc) m.emission=find("uEmission");
        if (!m.matrix || !m.u || !m.v || (vc && !m.emission)) return false;
        SceGxmVertexAttribute a[3]{};
        for (int i=0;i<3;++i) {
            const auto* p=find(i==0 ? "aPosition" : i==1 ? "aTexcoord" : vc ? "aColor" : "aLightmap");
            if (!p) return false;
            a[i].offset=i==0 ? 0 : i==1 ? 12 : 16;
            a[i].format=i==1 || (i==2 && vc) ? SCE_GXM_ATTRIBUTE_FORMAT_F16 : SCE_GXM_ATTRIBUTE_FORMAT_F32;
            a[i].componentCount=i==0 ? 3 : i==2 && vc ? 4 : 2;
            a[i].regIndex=sceGxmProgramParameterGetResourceIndex(p);
        }
        SceGxmVertexStream stream{};
        stream.stride=sizeof(SceneVertex);
        stream.indexSource=SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
        if (sceGxmShaderPatcherCreateVertexProgram(patcher_,m.program.id,a,3,&stream,1,&m.vs)<0) return false;
    }
    return true;
}

void Renderer::move_surface(const SurfaceMotion& motion, bool vertex, float emission, const float* wvp, int mover) {
    const auto& shader=motion_[vertex];
    void* buffer=nullptr;
    if (sceGxmReserveVertexDefaultUniformBuffer(context_,&buffer)<0 || !buffer) return;
    float moved[16];
    if (mover>=0) scene_matrix_multiply(wvp,tables_.movers()[size_t(mover)].delta,moved);
    const auto rows=motion.rows(surface_time_);
    sceGxmSetUniformDataF(buffer,shader.matrix,0,16,mover>=0 ? moved : wvp);
    sceGxmSetUniformDataF(buffer,shader.u,0,4,rows.data());
    sceGxmSetUniformDataF(buffer,shader.v,0,4,rows.data()+4);
    if (vertex) sceGxmSetUniformDataF(buffer,shader.emission,0,1,&emission);
}

// The two additional scenes are made only after the first visible displacement field.
// A separate render target leaves the ordinary world's scenesPerFrame and memory unchanged.
bool Renderer::create_distortion() {
    auto& d=bend_;
    if (d.attempted) return d.target!=nullptr;
    d.attempted=true;
    if (!load_program("distort_add_f","app0:shaders",false,&d.add,log_) ||
        !load_program("distort_apply_f","app0:shaders",false,&d.apply,log_)) return false;
    const auto sampler=[](const Program& prog,const char* name,unsigned& unit){
        const auto* p=sceGxmProgramFindParameterByName(prog.gxm,name);
        if (!p) return false;
        unit=sceGxmProgramParameterGetResourceIndex(p);
        return true;
    };
    d.uv=sceGxmProgramFindParameterByName(d.add.gxm,"uField");
    d.scale=sceGxmProgramFindParameterByName(d.add.gxm,"uScale");
    if (!d.uv || !d.scale || !sampler(d.add,"field",d.field) || !sampler(d.apply,"scene",d.scene) ||
        !sampler(d.apply,"offsets",d.offsets)) return false;
    SceGxmBlendInfo blend{};
    blend.colorMask=SCE_GXM_COLOR_MASK_ALL;
    blend.colorFunc=blend.alphaFunc=SCE_GXM_BLEND_FUNC_ADD;
    blend.colorSrc=blend.colorDst=blend.alphaSrc=blend.alphaDst=SCE_GXM_BLEND_FACTOR_ONE;
    if (sceGxmShaderPatcherCreateFragmentProgram(patcher_,d.add.id,SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE,&blend,prog_tex_v_.gxm,&d.accumulate)<0 ||
        sceGxmShaderPatcherCreateFragmentProgram(patcher_,d.apply.id,SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
            SCE_GXM_MULTISAMPLE_NONE,nullptr,prog_tex_v_.gxm,&d.resolve)<0) return false;
    const auto rollback=[&] {
        // Keep the normal scene available even if only one of the two colour blocks fit.
        free_block(&d.opaque.block);
        free_block(&d.sum.block);
        free_block(&d.fields);
        d.target=nullptr;
        if (log_) log_("render: distortion disabled, intermediate targets unavailable");
        return false;
    };
    const unsigned w=scene_width_, h=scene_height_;
    for (auto* p : {&d.opaque,&d.sum}) {
        if (!alloc_block(&p->block,w*h*4,SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                         SCE_GXM_MEMORY_ATTRIB_READ|SCE_GXM_MEMORY_ATTRIB_WRITE,"distortion",log_)) return rollback();
        if (sceGxmColorSurfaceInit(&p->color,SCE_GXM_COLOR_FORMAT_A8B8G8R8,SCE_GXM_COLOR_SURFACE_LINEAR,
                SCE_GXM_COLOR_SURFACE_SCALE_NONE,SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,w,h,w,p->block.base)<0 ||
            sceGxmTextureInitLinear(&p->texture,p->block.base,SCE_GXM_TEXTURE_FORMAT_A8B8G8R8,w,h,1)<0) return rollback();
        sceGxmTextureSetMinFilter(&p->texture,SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMagFilter(&p->texture,SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetUAddrMode(&p->texture,SCE_GXM_TEXTURE_ADDR_CLAMP);
        sceGxmTextureSetVAddrMode(&p->texture,SCE_GXM_TEXTURE_ADDR_CLAMP);
    }
    if (!alloc_block(&d.fields,64*SurfaceEffect::bytes,SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                     SCE_GXM_MEMORY_ATTRIB_READ,"surface_fields",log_)) return rollback();
    SceGxmRenderTargetParams params{};
    params.width=w;
    params.height=h;
    params.scenesPerFrame=2;
    params.multisampleMode=SCE_GXM_MULTISAMPLE_NONE;
    params.driverMemBlock=-1;
    if (sceGxmCreateRenderTarget(&params,&d.target)<0) return rollback();
    stats_.user_bytes+=d.opaque.block.size+d.sum.block.size+d.fields.size;
    return true;
}

void Renderer::draw_distortion(const std::vector<SceneDraw>& draws,const float* wvp,SceGxmCullMode front,bool wide) {
    auto& d=bend_;
    sceGxmMidSceneFlush(context_,SCE_GXM_MEMORY_ATTRIB_READ,nullptr,nullptr);
    end_scene(GpuScene::Opaque);
    auto depth=scene_depth_;
    sceGxmDepthStencilSurfaceSetForceLoadMode(&depth,SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED);
    const auto begin=[&](SceGxmRenderTarget* target,SceGxmColorSurface* color){
        sceGxmBeginScene(context_,0,target,nullptr,nullptr,nullptr,color,&depth);
        sceGxmSetDefaultRegionClipAndViewport(context_,unsigned(scene_width_),unsigned(scene_height_));
        sceGxmSetFrontDepthFunc(context_,SCE_GXM_DEPTH_FUNC_ALWAYS);
        sceGxmSetFrontDepthWriteEnable(context_,SCE_GXM_DEPTH_WRITE_DISABLED);
        sceGxmSetTwoSidedEnable(context_,SCE_GXM_TWO_SIDED_DISABLED);
        sceGxmSetCullMode(context_,SCE_GXM_CULL_NONE);
        sceGxmSetVertexProgram(context_,vertex_program_);
        set_identity_wvp();
        sceGxmSetVertexStream(context_,0,upscale_vertices_);
    };
    const auto quad=[&]{
        sceGxmDraw(context_,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,clear_indices_,6);
        ++draw_calls_;
        sceGxmSetFrontDepthFunc(context_,SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
    };
    begin(d.target,&d.sum.color);
    bind_material_fragment(0,false);
    const float zero[4]={};
    set_fragment_tint(zero);
    sceGxmSetFragmentTexture(context_,texture_unit_,&white_texture_);
    quad();
    sceGxmSetFragmentProgram(context_,d.accumulate);
    // The renderer waits for the previous frame before writing the shared vertex and field buffers.
    const SurfaceEffect* fields[64]{};
    unsigned used=0;
    for (const auto& entry : d.draws) {
        const auto& draw=draws[entry.index];
        const auto* mat=tables_.picture(draw).material;
        const auto& effect=*mat->surface;
        unsigned i=0;
        while (i<used && fields[i]!=&effect) ++i;
        if (i==64) continue;
        auto* data=static_cast<uint8_t*>(d.fields.base)+i*SurfaceEffect::bytes;
        if (i==used) {
            fields[used++]=&effect;
            std::memcpy(data,effect.field.data(),SurfaceEffect::bytes);
        }
        SceGxmTexture field{};
        if (sceGxmTextureInitLinear(&field,data,SCE_GXM_TEXTURE_FORMAT_U8U8_00GR,SurfaceEffect::side,SurfaceEffect::side,1)<0) continue;
        sceGxmTextureSetMagFilter(&field,SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetMinFilter(&field,SCE_GXM_TEXTURE_FILTER_LINEAR);
        sceGxmTextureSetUAddrMode(&field,SCE_GXM_TEXTURE_ADDR_REPEAT);
        sceGxmTextureSetVAddrMode(&field,SCE_GXM_TEXTURE_ADDR_REPEAT);
        sceGxmSetFragmentTexture(context_,d.field,&field);
        float moved[16];
        if (entry.mover>=0) scene_matrix_multiply(wvp,tables_.movers()[size_t(entry.mover)].delta,moved);
        set_vertex_matrix(entry.mover>=0 ? moved : wvp);
        void* buffer=nullptr;
        if (sceGxmReserveFragmentDefaultUniformBuffer(context_,&buffer)<0 || !buffer) continue;
        sceGxmSetUniformDataF(buffer,d.uv,0,4,effect.sample(surface_time_).data());
        sceGxmSetUniformDataF(buffer,d.scale,0,1,&effect.scale);
        sceGxmSetCullMode(context_,mat->flags & kMaterialTwoSided ? SCE_GXM_CULL_NONE : front);
        sceGxmSetVertexStream(context_,0,static_cast<uint8_t*>(vertex_base_)+size_t(draw.first_vertex)*sizeof(SceneVertex));
        const void* indices=wide ? static_cast<const void*>(static_cast<uint32_t*>(index_mem_.base)+draw.first_index)
                                 : static_cast<const void*>(index_base_+draw.first_index);
        sceGxmDraw(context_,SCE_GXM_PRIMITIVE_TRIANGLES,wide ? SCE_GXM_INDEX_FORMAT_U32 : SCE_GXM_INDEX_FORMAT_U16,indices,draw.index_count);
        ++draw_calls_;
    }
    sceGxmMidSceneFlush(context_,SCE_GXM_MEMORY_ATTRIB_READ,nullptr,nullptr);
    end_scene(GpuScene::Distortion);
    begin(scene_target_,&scene_color_);
    sceGxmSetFragmentProgram(context_,d.resolve);
    sceGxmSetFragmentTexture(context_,d.scene,&d.opaque.texture);
    sceGxmSetFragmentTexture(context_,d.offsets,&d.sum.texture);
    quad();
    sceGxmSetFrontDepthWriteEnable(context_,SCE_GXM_DEPTH_WRITE_ENABLED);
}

void Renderer::release_surfaces() {
    auto& d=bend_;
    if (d.target) sceGxmDestroyRenderTarget(d.target);
    for (auto* fs : {d.accumulate,d.resolve}) if (fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_,fs);
    for (auto& m : motion_) if (m.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_,m.vs);
    for (auto* p : {&motion_[0].program,&motion_[1].program,&d.add,&d.apply}) {
        if (p->id) sceGxmShaderPatcherUnregisterProgram(patcher_,p->id);
        std::free(p->data);
    }
    free_block(&d.fields);
    free_block(&d.opaque.block);
    free_block(&d.sum.block);
    d={};
    for (auto& m : motion_) m={};
}
} // namespace amr::vita
#endif
