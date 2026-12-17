#include "vita/me_hud_gxm.h"

#include <algorithm>
#include <new>

#ifdef __vita__
#include "vita/render.h"
#endif

namespace amr::vita {

#ifdef __vita__
struct MeHudGxmResources {
    SceGxmContext* context;
    const SceGxmVertexProgram* vertex;
    const SceGxmFragmentProgram* blend;
    const SceGxmProgramParameter *wvp, *tint, *cutoff;
    const SceGxmTexture* white;
    const uint16_t* indices;
    unsigned unit;
    bool retired;
};

MeHudGxmResources Renderer::me_hud_resources() const {
    return {context_, vertex_program_, fragment_blend_, wvp_param_, tint_param_, alpha_param_,
            &white_texture_, ui_indices_, texture_unit_, finished_frames_ == frame_index_};
}

bool MeHudGxm::init(const Renderer& renderer) {
    if (vertices_) return renderer_ == &renderer;
    const auto r = renderer.me_hud_resources();
    if (!r.context || !r.vertex || !r.blend || !r.indices || !r.wvp || !r.tint || !r.cutoff)
        return false;
    constexpr size_t bytes = (max_quads * 4 * sizeof(SceneVertex) + 4095) & ~size_t(4095);
    const int uid = sceKernelAllocMemBlock("me_hud", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                                           bytes, nullptr);
    if (uid < 0) return false;
    void* base = nullptr;
    if (sceKernelGetMemBlockBase(uid, &base) < 0 ||
        sceGxmMapMemory(base, bytes, SCE_GXM_MEMORY_ATTRIB_READ) < 0) {
        sceKernelFreeMemBlock(uid);
        return false;
    }
    block_ = uid;
    vertices_ = static_cast<SceneVertex*>(base);
    renderer_ = &renderer;
#else
bool MeHudGxm::init() {
    if (vertices_) return true;
    vertices_ = new (std::nothrow) SceneVertex[max_quads * 4];
    if (!vertices_) return false;
#endif
    try {
        spans_.reserve(max_quads);
    } catch (const std::bad_alloc&) {
        shutdown();
        return false;
    }
    return true;
}

bool MeHudGxm::sync(const MeHud& hud) {
    stage(hud);
    return flush();
}

void MeHudGxm::stage(const MeHud& hud) {
    const auto& s = hud.state();
    const auto& d = displayed_;
    if (displayed_valid_ && s.menu == d.menu && s.selection == d.selection &&
        s.reticle == d.reticle && s.language == d.language && s.title == d.title &&
        s.items == d.items && s.prompt == d.prompt && s.subtitle == d.subtitle &&
        s.objective == d.objective && s.checkpoint == d.checkpoint &&
        (s.save_toast_ms != 0) == (d.save_toast_ms != 0)) return;
    hud.draw(spans_);
    displayed_ = s;
    pending_ = true;
    displayed_valid_ = true;
}

bool MeHudGxm::flush() {
    if (!pending_) return displayed_valid_;
    const bool ok = update(spans_.data(), spans_.size());
    displayed_valid_ = ok;
    return ok;
}

bool MeHudGxm::update(const MeHud& hud) {
    if (!vertices_) return false;
    // MeHud owns UTF-8 decoding and uses temporary strings. Never run that
    // work inside the GXM display pass, or for a timer-only change.
    hud.draw(spans_);
    return update(spans_.data(), spans_.size());
}

bool MeHudGxm::update(const MeHudRect* rects, size_t count) {
    displayed_valid_ = false;
    pending_ = false;
    if (!vertices_ || (!rects && count)) return false;
#ifdef __vita__
    if (!renderer_->me_hud_resources().retired) return false;
#endif
    count_ = 0;
    if (count > max_quads) return false;
    size_t quads = 0;
    for (size_t i = 0; i < count; ++i) {
        const auto& r = rects[i];
        const float x0 = std::max(0, int(r.x)), y0 = std::max(0, int(r.y));
        const float x1 = std::min(960, r.x + r.w), y1 = std::min(544, r.y + r.h);
        const uint32_t c = r.rgba;
        if (x1 <= x0 || y1 <= y0 || !(c & 255)) continue;
        if (!count_ || batches_[count_ - 1].rgba != c || batches_[count_ - 1].quads == batch_quads) {
            if (count_ == batches_.size()) {
                count_ = 0;  // Never display a partial list on overflow.
                return false;
            }
            batches_[count_++] = {quads, 0, c, {(c >> 24) / 255.f, ((c >> 16) & 255) / 255.f,
                                                ((c >> 8) & 255) / 255.f, (c & 255) / 255.f}};
        }
        SceneVertex* q = vertices_ + 4 * quads++;
        q[0] = {x0, y0};
        q[1] = {x1, y0};
        q[2] = {x1, y1};
        q[3] = {x0, y1};
        ++batches_[count_ - 1].quads;
    }
    return true;
}

#ifdef __vita__
int MeHudGxm::draw_frame(const Renderer& renderer) const {
    if (!count_ || renderer_ != &renderer) return 0;
    const auto r = renderer.me_hud_resources();
    auto* ctx = r.context;
    const float ortho[16] = {2.f/960, 0, 0, 0, 0, -2.f/544, 0, 0,
                             0, 0, 1, 0, -1, 1, 0, 1};
    sceGxmSetVertexProgram(ctx, r.vertex);
    sceGxmSetFragmentProgram(ctx, r.blend);
    sceGxmSetCullMode(ctx, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(ctx, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(ctx, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(ctx, SCE_GXM_DEPTH_WRITE_DISABLED);
    void* uniforms = nullptr;
    if (sceGxmReserveVertexDefaultUniformBuffer(ctx, &uniforms) < 0 || !uniforms ||
        sceGxmSetUniformDataF(uniforms, r.wvp, 0, 16, ortho) < 0 ||
        sceGxmSetFragmentTexture(ctx, r.unit, r.white) < 0) return 0;

    const float cutoff = -1.f;
    int draws = 0;
    for (size_t i = 0; i < count_; ++i) {
        const auto& b = batches_[i];
        if (sceGxmReserveFragmentDefaultUniformBuffer(ctx, &uniforms) < 0 || !uniforms ||
            sceGxmSetUniformDataF(uniforms, r.tint, 0, 4, b.tint.data()) < 0 ||
            sceGxmSetUniformDataF(uniforms, r.cutoff, 0, 1, &cutoff) < 0 ||
            sceGxmSetVertexStream(ctx, 0, vertices_ + b.first_quad * 4) < 0 ||
            sceGxmDraw(ctx, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16,
                       r.indices, unsigned(b.quads * 6)) < 0) break;
        ++draws;
    }
    return draws;
}
#endif

void MeHudGxm::shutdown() {
    displayed_valid_ = false;
    pending_ = false;
    if (!vertices_) return;
#ifdef __vita__
    const auto r = renderer_->me_hud_resources();
    if (r.context && !r.retired) sceGxmFinish(r.context);
    sceGxmUnmapMemory(vertices_);
    sceKernelFreeMemBlock(block_);
    renderer_ = nullptr;
    block_ = -1;
#else
    delete[] vertices_;
#endif
    vertices_ = nullptr;
    count_ = 0;
    std::vector<MeHudRect>().swap(spans_);
}

}  // namespace amr::vita
