// The marks of shots on the GPU: a sheet of factors with one draw, a sheet of light with one draw a mark. me_mark_draw.h.
#include "vita/render.h"

#include <cstdio>
#include <string>

#include "vita/decal.h"
#include "vita/me_mark_draw.h"

namespace amr::vita {
namespace {
size_t padded(size_t n) { return (n + 15) & ~size_t{15}; }
}  // namespace

bool Renderer::upload_marks(const std::string& texture_dir, const MeMarkDraw& marks, LogFn log) {
    reset_marks();
    const bool brightens = marks.brightens();
    if (!decal_light_[brightens].fs || !vertex_program_vc_) return false;
    const size_t bank = padded(MeMarkDraw::kCorners * sizeof(SceneVertex));
    const std::string file = texture_dir + "/marks.vtex";
    VitaTextureChain chain;
    TextureData data;
    std::string why;
    size_t used = 0;
    if (!scan_vita_texture_chain(file, &chain, &why) || !read_vita_texture(file, &data, &why)) {
        if (log) log(("render: marks: " + why).c_str());
        return false;
    }
    if (!alloc_block(&mark_mem_, 2 * bank + MeMarkDraw::kCorners * sizeof(uint16_t), SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                     SCE_GXM_MEMORY_ATTRIB_READ, "amr_marks", log)) return false;
    stats_.user_bytes += mark_mem_.size;
    if (!alloc_block(&mark_tex_mem_, padded(chain.chain_bytes), SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, SCE_GXM_MEMORY_ATTRIB_READ, "amr_marks_tex", log)) {
        reset_marks();
        return false;
    }
    stats_.cdram_bytes += mark_tex_mem_.size;
    if (!upload_texture_chain(data, chain, static_cast<uint8_t*>(mark_tex_mem_.base), mark_tex_mem_.size, &used, &mark_texture_, "marks", log)) {
        reset_marks();
        return false;
    }
    auto* base = static_cast<uint8_t*>(mark_mem_.base);
    for (int i = 0; i < 2; ++i) mark_vertices_[i] = reinterpret_cast<SceneVertex*>(base + size_t(i) * bank);
    mark_indices_ = reinterpret_cast<uint16_t*>(base + 2 * bank);
    for (size_t i = 0; i < MeMarkDraw::kCorners; ++i) mark_indices_[i] = uint16_t(i);
    mark_brightens_ = brightens;
    if (marks.shine_gain() > 0 && !upload_shines(texture_dir, marks.shine_gain(), log) && log) log("render: the marks on glass are not drawn");
    if (log) {
        char line[120];
        std::snprintf(line, sizeof line, "render: marks: a sheet of %d, RAM %u B, CDRAM %u B", data.width, unsigned(mark_mem_.size), unsigned(mark_tex_mem_.size));
        log(line);
    }
    return true;
}

void Renderer::set_marks(unsigned bank, const MeMarkDraw& marks) {
    mark_bank_ = bank & 1, mark_corners_ = marks.plain();
    if (marks.corners() && shine_gain_ > 0) shines_ = marks.shines();
    else shines_.clear();
}

bool Renderer::upload_shines(const std::string& texture_dir, float gain, LogFn log) {
    const std::string file = texture_dir + "/shines.vtex";
    VitaTextureChain chain;
    TextureData data;
    std::string why;
    size_t used = 0;
    if ((!added_[2].fs && !create_light_shaders(log)) || !scan_vita_texture_chain(file, &chain, &why) || !read_vita_texture(file, &data, &why) ||
        !alloc_block(&shine_mem_, padded(chain.chain_bytes), SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, SCE_GXM_MEMORY_ATTRIB_READ, "amr_shines", log))
        return false;
    stats_.cdram_bytes += shine_mem_.size;
    if (!upload_texture_chain(data, chain, static_cast<uint8_t*>(shine_mem_.base), shine_mem_.size, &used, &shine_texture_, "shines", log)) return false;
    shine_gain_ = gain;
    return true;
}

// After the glass that they lie on.
void Renderer::draw_shines(const float wvp[16], const Camera& camera) {
    const auto& kind = added_[2];
    if (shines_.empty() || !kind.fs || !mark_vertices_[0]) return;
    float pulled[16];
    pull_decal(wvp, camera.znear, pulled);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetVertexProgram(context_, vertex_program_);
    sceGxmSetFragmentProgram(context_, kind.fs);
    sceGxmSetFragmentTexture(context_, kind.sampler, &shine_texture_.gxm);
    sceGxmSetVertexStream(context_, 0, mark_vertices_[mark_bank_]);
    const float eye[3] = {camera.x, camera.y, camera.z};
    for (const auto& one : shines_) {
        const float strength = one.strength(eye) * shine_gain_ * exposure_, light[4] = {strength, strength, strength, 1.f};
        void* buffer[2] = {};
        if (sceGxmReserveVertexDefaultUniformBuffer(context_, &buffer[0]) < 0 || !buffer[0] ||
            sceGxmReserveFragmentDefaultUniformBuffer(context_, &buffer[1]) < 0 || !buffer[1]) return;
        sceGxmSetUniformDataF(buffer[0], wvp_param_, 0, 16, pulled);
        sceGxmSetUniformDataF(buffer[1], kind.in[1][LightShaders::kLight], 0, 4, light);
        sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, mark_indices_ + one.first, one.count);
        ++draw_calls_;
    }
}

// Before the glass and after the solid walls. The factors multiply the frame, so the order of the marks does not show.
void Renderer::draw_marks(const float wvp[16], float znear) {
    if (!mark_corners_ || !mark_vertices_[0]) return;
    float pulled[16];
    pull_decal(wvp, znear, pulled);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetVertexProgram(context_, vertex_program_vc_);
    sceGxmSetFragmentProgram(context_, decal_light_[mark_brightens_].fs);
    set_vertex_matrix(pulled, true, true, 0.f);
    sceGxmSetFragmentTexture(context_, texture_unit_, &mark_texture_.gxm);
    sceGxmSetVertexStream(context_, 0, mark_vertices_[mark_bank_]);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, mark_indices_, unsigned(mark_corners_));
    ++draw_calls_;
}

void Renderer::reset_marks() {
    mark_corners_ = 0;
    mark_vertices_[0] = mark_vertices_[1] = nullptr;
    mark_indices_ = nullptr;
    if (mark_mem_.uid >= 0) stats_.user_bytes -= mark_mem_.size;
    if (mark_tex_mem_.uid >= 0) stats_.cdram_bytes -= mark_tex_mem_.size;
    if (shine_mem_.uid >= 0) stats_.cdram_bytes -= shine_mem_.size;
    shines_.clear();
    shine_gain_ = 0;
    free_block(&mark_mem_);
    free_block(&mark_tex_mem_);
    free_block(&shine_mem_);
}

}  // namespace amr::vita
