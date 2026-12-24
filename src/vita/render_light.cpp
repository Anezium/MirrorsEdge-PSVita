// The pass that adds the light of the air to the finished scene: see added_light.h. Only a map with such light, seen
// from this camera and with its key on, runs it.
#ifdef ME_VITA
#include <psp2/gxm.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include "vita/render.h"

namespace amr { namespace vita {
bool Renderer::create_light_pass(LogFn log) {
    const bool ready = [&] {
        if (!scene_target_ || scene_width_ % SCE_GXM_TILE_SIZEX || scene_height_ % SCE_GXM_TILE_SIZEY) {
            if (log) log("render: no added light, the depth of this scene size cannot be read");
            return false;
        }
        constexpr size_t picture = size_t(kLightWidth) * kLightHeight * 4, black = 8 * 8 * 4;
        const int pictures = bloom ? 3 : 1;
        if (!alloc_block(&light_.memory, picture * pictures + LightTable::bytes + black,
                         SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE,
                         "me_added_light", log)) return false;
        std::memset(light_.memory.base, 0, light_.memory.size);
        auto* at = static_cast<uint8_t*>(light_.memory.base);
        light_.table_pixels = reinterpret_cast<uint32_t*>(at + picture * pictures);
        light_.table = std::make_unique<LightTable>();
        SceGxmRenderTargetParams size{};
        size.width = kLightWidth;
        size.height = kLightHeight;
        size.scenesPerFrame = 4;
        size.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
        size.driverMemBlock = -1;
        bool good = sceGxmCreateRenderTarget(&size, &light_.target) >= 0;
        const auto texture = [&](SceGxmTexture& out, void* pixels, unsigned width, unsigned height) {
            good = good && sceGxmTextureInitLinear(&out, pixels, SCE_GXM_TEXTURE_FORMAT_A8B8G8R8, width, height, 1) >= 0;
            if (!good) return;
            sceGxmTextureSetMinFilter(&out, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetMagFilter(&out, SCE_GXM_TEXTURE_FILTER_LINEAR);
            sceGxmTextureSetUAddrMode(&out, SCE_GXM_TEXTURE_ADDR_CLAMP);
            sceGxmTextureSetVAddrMode(&out, SCE_GXM_TEXTURE_ADDR_CLAMP);
        };
        for (int i = 0; i < pictures; ++i) {
            texture(light_.picture[i], at + picture * i, kLightWidth, kLightHeight);
            good = good && sceGxmColorSurfaceInit(&light_.surface[i], SCE_GXM_COLOR_FORMAT_A8B8G8R8,
                SCE_GXM_COLOR_SURFACE_LINEAR, SCE_GXM_COLOR_SURFACE_SCALE_NONE, SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,
                kLightWidth, kLightHeight, kLightWidth, at + picture * i) >= 0;
        }
        texture(light_.table_texture, light_.table_pixels, LightTable::columns, LightTable::rows);
        texture(light_.black, at + picture * pictures + LightTable::bytes, 8, 8);
        good = good && sceGxmTextureInitTiled(&light_.depth, scene_depth_mem_.base, SCE_GXM_TEXTURE_FORMAT_X8U24_SD,
                                              unsigned(scene_width_), unsigned(scene_height_), 1) >= 0;
        if (!good) {
            if (log) log("render: no added light, its picture was refused");
            return false;
        }
        sceGxmTextureSetMinFilter(&light_.depth, SCE_GXM_TEXTURE_FILTER_POINT);
        sceGxmTextureSetMagFilter(&light_.depth, SCE_GXM_TEXTURE_FILTER_POINT);

        using Pass = LightPass;
        const struct { const char* name; unsigned constants, textures; } programs[Pass::kPrograms] = {
            {"sun_haze_f", 0x7f, 1u << Pass::kDepth},
            {"grade_light_f", 0, 7},
            {"grade_light_fade_f", 3u << Pass::kFade, 7},
            {"grade_light_death_f", 1u << Pass::kDeath | 1u << Pass::kDepthTerms, 7 | 1u << Pass::kDepth},
            {"glare_gather_f", 1u << Pass::kEdge, 1u << Pass::kScene | 1u << Pass::kLight | 1u << Pass::kDepth},
            {"glare_across_f", 1u << Pass::kStep, 1u << Pass::kScene},
            {"glare_down_f", 1u << Pass::kStep, 1u << Pass::kScene | 1u << Pass::kLight}};
        static const char* const constants[Pass::kConstants] = {"uRay", "uSun", "uDepth", "uDistance", "uAngle",
                                                                "uLimits", "uColor", "uFade", "uFadeGain", "uDeath",
                                                                "uDepth", "uEdge", "uStep"};
        static const char* const textures[Pass::kTextures] = {"tex", "table", "light", "depth"};
        for (int i = 0; i < Pass::kPrograms; ++i) {
            auto& p = light_.programs[i];
            if (i == Pass::kHaze && !sun_haze) continue;
            if (i >= Pass::kGather && !bloom) continue;
            if (!load_program(programs[i].name, "app0:shaders", false, &p.fragment, log)) return false;
            const auto find = [&](const char* name) { return sceGxmProgramFindParameterByName(p.fragment.gxm, name); };
            bool whole = true;
            for (int k = 0; k < Pass::kConstants; ++k)
                if (programs[i].constants >> k & 1) whole = (p.constant[k] = find(constants[k])) && whole;
            for (int k = 0; k < Pass::kTextures; ++k) {
                if (!(programs[i].textures >> k & 1)) continue;
                const auto* sampler = find(textures[k]);
                if (sampler) p.unit[k] = sceGxmProgramParameterGetResourceIndex(sampler);
                whole = sampler && whole;
            }
            if (!whole || sceGxmShaderPatcherCreateFragmentProgram(
                    patcher_, p.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4, SCE_GXM_MULTISAMPLE_NONE, nullptr,
                    prog_tex_v_.gxm, &p.fs) < 0) {
                if (log) log((std::string("render: no added light, bad program ") + programs[i].name).c_str());
                return false;
            }
        }
        return true;
    }();
    if (!ready) release_light_pass();
    else if (log) log(!bloom ? "render: added light on: haze" : sun_haze ? "render: added light on: haze, glare" :
                      "render: added light on: glare");
    return ready;
}

void Renderer::release_light_pass() {
    for (auto& p : light_.programs) {
        if (p.fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, p.fs);
        if (p.fragment.id) sceGxmShaderPatcherUnregisterProgram(patcher_, p.fragment.id);
        std::free(p.fragment.data);
    }
    if (light_.target) sceGxmDestroyRenderTarget(light_.target);
    free_block(&light_.memory);
    light_ = {};
}

void Renderer::prepare_light(const Camera& camera, bool new_colours) {
    if (!light_.target) return;
    light_.stale = light_.stale || new_colours;
    const bool was_seen = light_.seen;
    const auto& haze = post_lut_.camera.settings().haze;
    light_.haze = sun_haze ? SunHazeTerms(haze, camera, float(width_) / height_, exposure_) : SunHazeTerms();
    light_.glare = GlareTerms(exposure_, camera.znear, camera.zfar, scene_width_, scene_height_);
    light_.seen = bloom || light_.haze.seen;
    if (!light_.seen || !light_.stale) return;
    // The frame before may still read the table.
    if (was_seen) sceGxmFinish(context_);
    light_.table->build(post_lut_, light_.table_pixels);
    light_.stale = false;
}

// The haze first, as on the PC: what it lifts above white glows too. The scenes of one context run in order.
void Renderer::draw_light_picture() {
    if (light_.haze.seen) draw_light_step(LightPass::kHaze);
    if (!bloom) return;
    for (auto step : {LightPass::kGather, LightPass::kAcross, LightPass::kDown}) draw_light_step(step);
}

void Renderer::draw_light_step(LightPass::Which which) {
    const bool across = which == LightPass::kAcross;
    const int to = which == LightPass::kHaze && bloom ? 2 : across ? 1 : 0;
    sceGxmBeginScene(context_, 0, light_.target, nullptr, nullptr, nullptr, &light_.surface[to], nullptr);
    sceGxmSetDefaultRegionClipAndViewport(context_, kLightWidth, kLightHeight);
    sceGxmSetVertexProgram(context_, vertex_program_);
    set_identity_wvp();
    const auto& p = light_.programs[which];
    sceGxmSetFragmentProgram(context_, p.fs);
    sceGxmSetCullMode(context_, SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_, SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_, SCE_GXM_DEPTH_FUNC_ALWAYS);
    sceGxmSetFrontDepthWriteEnable(context_, SCE_GXM_DEPTH_WRITE_DISABLED);
    void* uniforms = nullptr;
    sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
    const auto& t = light_.haze;
    const auto& g = light_.glare;
    const struct { LightPass::Constant constant; const float* values; unsigned count; } terms[] = {
        {LightPass::kRay, t.ray, 4}, {LightPass::kSun, t.sun, 3}, {LightPass::kDepthRange, t.depth, 2},
        {LightPass::kDistance, t.distance, 2}, {LightPass::kAngle, t.angle, 4}, {LightPass::kLimits, t.limits, 4},
        {LightPass::kColor, t.color, 4}, {LightPass::kEdge, g.edge, 4},
        {LightPass::kStep, across ? g.across : g.down, across ? 2u : 3u}};
    for (const auto& term : terms)
        if (p.constant[term.constant]) sceGxmSetUniformDataF(uniforms, p.constant[term.constant], 0, term.count, term.values);
    if (which != LightPass::kHaze)
        sceGxmSetFragmentTexture(context_, p.unit[LightPass::kScene], which == LightPass::kGather ? &scene_texture_ :
                                 &light_.picture[across ? 0 : 1]);
    if (which == LightPass::kGather || which == LightPass::kDown)
        sceGxmSetFragmentTexture(context_, p.unit[LightPass::kLight], light_.haze.seen ? &light_.picture[2] : &light_.black);
    if (which == LightPass::kHaze || which == LightPass::kGather)
        sceGxmSetFragmentTexture(context_, p.unit[LightPass::kDepth], &light_.depth);
    sceGxmSetVertexStream(context_, 0, upscale_vertices_);
    sceGxmDraw(context_, SCE_GXM_PRIMITIVE_TRIANGLES, SCE_GXM_INDEX_FORMAT_U16, ui_indices_, 6);
    ++draw_calls_;
    sceGxmEndScene(context_, nullptr, nullptr);
}

void Renderer::bind_light_grade(bool fades) {
    const bool dies = !fades && death_.shows(screen_fade_);
    const auto& p = light_.programs[fades ? LightPass::kGradeFade : dies ? LightPass::kGradeDeath : LightPass::kGrade];
    sceGxmSetFragmentProgram(context_, p.fs);
    void* uniforms = nullptr;
    if (fades || dies) sceGxmReserveFragmentDefaultUniformBuffer(context_, &uniforms);
    if (fades) {
        const auto& c = screen_fade_.color;
        const float color[4] = {c[0], c[1], c[2], screen_fade_.power()}, gain = screen_fade_.gain();
        sceGxmSetUniformDataF(uniforms, p.constant[LightPass::kFade], 0, 4, color);
        sceGxmSetUniformDataF(uniforms, p.constant[LightPass::kFadeGain], 0, 1, &gain);
    } else if (dies) {
        float terms[3];
        screen_fade_.death_terms(terms);
        sceGxmSetUniformDataF(uniforms, p.constant[LightPass::kDeath], 0, 3, terms);
        sceGxmSetUniformDataF(uniforms, p.constant[LightPass::kDepthTerms], 0, 2, death_.depth_values);
        sceGxmSetFragmentTexture(context_, p.unit[LightPass::kDepth], &light_.depth);
    }
    sceGxmSetFragmentTexture(context_, p.unit[LightPass::kScene], &scene_texture_);
    sceGxmSetFragmentTexture(context_, p.unit[LightPass::kTable], &light_.table_texture);
    sceGxmSetFragmentTexture(context_, p.unit[LightPass::kLight], &light_.picture[0]);
}
}}  // namespace amr::vita
#endif
