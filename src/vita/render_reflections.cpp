// The real reflections: mirror_file.h says what each surface shows. reflections.flag only.
#ifdef ME_VITA
#include <psp2/gxm.h>
#include <psp2/kernel/sysmem.h>

#include <cstdio>
#include <cstdlib>

#include "vita/level_resident.h"
#include "vita/render.h"

namespace amr { namespace vita {

// `path`: levels.mirror. `sources`: the scenes of the level pack, which must be the same.
bool Renderer::create_mirrors(const std::string& path, const std::vector<Sha256Digest>& sources, LogFn log) {
    release_mirrors();
    const char* why = "";
    const bool ready = [&] {
        auto& m = mirrors_;
        why = "levels.mirror is missing or not whole";
        if (!m.file.open(path)) return false;
        why = "levels.mirror is of other scenes";
        if (m.file.sources != sources) return false;
        if (sources.empty() || !m.file.sky_bytes) return false;
        why = "no memory";
        const auto count = levels_->directory().header.capacity[levels::Vertex] / sizeof(SceneVertex);
        if (!count || !alloc_block(&m.frames, count * sizeof(MirrorFrame), SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
                                   SCE_GXM_MEMORY_ATTRIB_READ, "me_ref_frames", log)) return false;
        if (!alloc_block(&m.pictures, m.file.sky_bytes, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, SCE_GXM_MEMORY_ATTRIB_READ, "me_mirror_sky", log)) return false;
        why = "levels.mirror is not whole";
        if (!m.file.load(m.pictures.base)) return false;
        why = "a picture is refused";
        for (const auto& s : m.file.skies) {
            Texture texture;
            if (!describe_texture(&texture, static_cast<uint8_t*>(m.pictures.base) + s.at, SCE_GXM_TEXTURE_FORMAT_UBC1, s.side, s.side,
                                  s.levels, s.bytes, true, "mirror", log)) return false;
            sceGxmTextureSetUAddrMode(&texture.gxm, SCE_GXM_TEXTURE_ADDR_CLAMP);
            sceGxmTextureSetVAddrMode(&texture.gxm, SCE_GXM_TEXTURE_ADDR_CLAMP);
            m.skies.push_back(texture.gxm);
        }

        why = "a program is refused";
        if (!load_program("tex_reflection_v", "app0:shaders", true, &m.vertex, log) ||
            !load_program("tex_reflection_f", "app0:shaders", false, &m.fragment, log)) return false;
        const auto vertex = [&](const char* name) { return sceGxmProgramFindParameterByName(m.vertex.gxm, name); };
        const struct { const char* name; uint8_t offset, format, count; } inputs[4] = {
            {"aPosition", 0, SCE_GXM_ATTRIBUTE_FORMAT_F32, 3}, {"aTexcoord", 12, SCE_GXM_ATTRIBUTE_FORMAT_F16, 2},
            {"aLightmap", 16, SCE_GXM_ATTRIBUTE_FORMAT_F32, 2}, {"aTurn", 0, SCE_GXM_ATTRIBUTE_FORMAT_S8N, 4}};
        SceGxmVertexAttribute a[4]{};
        for (int i = 0; i < 4; ++i) {
            const auto* p = vertex(inputs[i].name);
            if (!p) return false;
            a[i].offset = inputs[i].offset;
            a[i].format = inputs[i].format;
            a[i].componentCount = inputs[i].count;
            a[i].regIndex = sceGxmProgramParameterGetResourceIndex(p);
        }
        a[3].streamIndex = 1;
        SceGxmVertexStream stream[2]{};
        stream[0].stride = sizeof(SceneVertex);
        stream[1].stride = sizeof(MirrorFrame);
        stream[0].indexSource = stream[1].indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
        m.wvp = vertex("wvp");
        m.eye = vertex("uEye");
        const char* const names[7] = {"uTint", "uLmTint", "uDirTint", "uMirrorAt", "uMirrorBy", "uSkyMean", "uOpacity"};
        const char* const samplers[3] = {"tex", "texLm", "texSky"};
        const auto fragment = [&](const char* name) { return sceGxmProgramFindParameterByName(m.fragment.gxm, name); };
        for (int i = 0; i < 7; ++i) if (!(m.values[i] = fragment(names[i]))) return false;
        for (int i = 0; i < 3; ++i) {
            const auto* p = fragment(samplers[i]);
            if (!p) return false;
            m.unit[i] = sceGxmProgramParameterGetResourceIndex(p);
        }
        SceGxmBlendInfo glass{};  // as the other glass
        glass.colorFunc = glass.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
        glass.colorSrc = glass.alphaSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
        glass.colorDst = glass.alphaDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        glass.colorMask = SCE_GXM_COLOR_MASK_ALL;
        const SceGxmBlendInfo* const blends[2] = {nullptr, &glass};
        if (!m.wvp || !m.eye || sceGxmShaderPatcherCreateVertexProgram(patcher_, m.vertex.id, a, 4, stream, 2, &m.vs[0]) < 0) return false;
        a[2].format = SCE_GXM_ATTRIBUTE_FORMAT_F16;
        a[2].componentCount = 4;
        if (sceGxmShaderPatcherCreateVertexProgram(patcher_, m.vertex.id, a, 4, stream, 2, &m.vs[1]) < 0) return false;
        for (int i = 0; i < 2; ++i)
            if (sceGxmShaderPatcherCreateFragmentProgram(patcher_, m.fragment.id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                         SCE_GXM_MULTISAMPLE_NONE, blends[i], m.vertex.gxm, &m.fs[i]) < 0) return false;
        levels_->reflections_file = &m.file;
        levels_->reflection_frames = static_cast<MirrorFrame*>(m.frames.base);
        return true;
    }();
    char line[160];
    if (ready) std::snprintf(line, sizeof line, "render: reflections on, %u materials, %u pictures of %u KB",
                             unsigned(mirrors_.file.looks.size()), unsigned(mirrors_.skies.size()), unsigned(mirrors_.file.sky_bytes / 1024));
    else std::snprintf(line, sizeof line, "render: no reflections, %s", why);
    if (!ready) release_mirrors();
    if (log) log(line);
    return ready;
}

void Renderer::release_mirrors() {
    auto& m = mirrors_;
    for (auto* vs : m.vs) if (vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, vs);
    for (auto* fs : m.fs) if (fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fs);
    for (auto* program : {&m.vertex, &m.fragment}) {
        if (program->id) sceGxmShaderPatcherUnregisterProgram(patcher_, program->id);
        std::free(program->data);
    }
    free_block(&m.frames);
    free_block(&m.pictures);
    m = {};
}

// The levels on the screen have changed, and with them the places of their materials.
void Renderer::place_mirrors() {
    auto& m = mirrors_;
    m.materials.clear();
    if (!m.vs[0]) return;
    for (const auto* chunk : levels_->visible()) {
        if (!chunk->has_frames) continue;
        const auto& entry = levels_->directory().levels[chunk->level];
        const auto found = m.file.levels.find(entry.name);
        if (found == m.file.levels.end()) continue;
        const auto& level = found->second;
        if (level.materials != chunk->scene.materials.size() || level.vertices != entry.vertices.bytes / sizeof(SceneVertex)) continue;
        m.materials.resize(size_t(chunk->material) + level.materials);
        for (const auto& row : level.rows) m.materials[size_t(chunk->material) + row.material] = &m.file.looks[row.look];
    }
}

// Sets all that the draw needs but its cull mode. The caller then draws, and must forget what it had set before.
bool Renderer::bind_mirror(const MirrorLook& look, const SceneDraw& draw, bool glass, bool vertex_light, const float wvp[16], const Camera& camera,
                           const float tint[4], const float light[4], float emission, const SceGxmTexture* picture, const SceGxmTexture* light_map) {
    auto& m = mirrors_;
    void *vertex = nullptr, *fragment = nullptr;
    sceGxmSetVertexProgram(context_, m.vs[vertex_light]);
    sceGxmSetFragmentProgram(context_, m.fs[glass]);
    if (sceGxmReserveVertexDefaultUniformBuffer(context_, &vertex) < 0 || !vertex ||
        sceGxmReserveFragmentDefaultUniformBuffer(context_, &fragment) < 0 || !fragment) return false;
    const float eye[3] = {camera.x, camera.y, camera.z};
    const float transfer[4] = {emission, vertex_light ? 1.f : 0.f, vertex_exposure_, 1};
    const float exposure = vertex_light ? 1.f : exposure_;
    const float at[3] = {look.at[0] * exposure, look.at[1] * exposure, look.at[2] * exposure};
    // Vertex lighting restores exposure after gamma, exactly once.
    float base[4] = {tint[0],tint[1],tint[2],tint[3]};
    if (vertex_light && vertex_exposure_ > 0) for (int k = 0; k < 3; ++k) base[k] /= vertex_exposure_;
    sceGxmSetUniformDataF(vertex, m.wvp, 0, 16, wvp);
    sceGxmSetUniformDataF(vertex, m.eye, 0, 3, eye);
    const float* const values[7] = {base, light, transfer, at, look.by, look.mean, look.opacity};
    for (int i = 0; i < 7; ++i) sceGxmSetUniformDataF(fragment, m.values[i], 0, i < 3 ? 4 : 3, values[i]);
    sceGxmSetFragmentTexture(context_, m.unit[0], picture);
    sceGxmSetFragmentTexture(context_, m.unit[1], light_map);
    sceGxmSetFragmentTexture(context_, m.unit[2], &m.skies[look.sky]);
    sceGxmSetVertexStream(context_, 1, static_cast<MirrorFrame*>(m.frames.base) + draw.first_vertex);
    sceGxmSetVertexStream(context_, 0, static_cast<uint8_t*>(vertex_base_) + size_t(draw.first_vertex) * sizeof(SceneVertex));
    return true;
}
}}  // namespace amr::vita
#endif
