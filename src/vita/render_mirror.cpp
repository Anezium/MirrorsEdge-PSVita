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
        why = "no memory";
        if (!alloc_block(&m.pictures, m.file.sky_bytes, SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, SCE_GXM_MEMORY_ATTRIB_READ, "me_mirror_sky", log) ||
            !alloc_block(&m.frames, m.file.frames * sizeof(MirrorFrame), SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, SCE_GXM_MEMORY_ATTRIB_READ,
                         "me_mirror_frames", log)) return false;
        why = "levels.mirror is not whole";
        if (!m.file.load(m.pictures.base, m.frames.base)) return false;
        why = "a picture is refused";
        for (const auto& s : m.file.skies) {
            Texture texture;
            if (!describe_texture(&texture, static_cast<uint8_t*>(m.pictures.base) + s.at, SCE_GXM_TEXTURE_FORMAT_UBC3, s.side, s.side,
                                  s.levels, s.bytes, true, "mirror", log)) return false;
            sceGxmTextureSetUAddrMode(&texture.gxm, SCE_GXM_TEXTURE_ADDR_CLAMP);
            sceGxmTextureSetVAddrMode(&texture.gxm, SCE_GXM_TEXTURE_ADDR_CLAMP);
            m.skies.push_back(texture.gxm);
        }

        why = "a program is refused";
        if (!load_program("tex_mirror_v", "app0:shaders", true, &m.vertex, log) ||
            !load_program("tex_mirror_f", "app0:shaders", false, &m.fragment[0], log) ||
            !load_program("tex_mirror_glass_f", "app0:shaders", false, &m.fragment[1], log)) return false;
        const auto vertex = [&](const char* name) { return sceGxmProgramFindParameterByName(m.vertex.gxm, name); };
        const struct { const char* name; uint8_t stream, offset, format, count; } inputs[5] = {
            {"aPosition", 0, 0, SCE_GXM_ATTRIBUTE_FORMAT_F32, 3}, {"aTexcoord", 0, 12, SCE_GXM_ATTRIBUTE_FORMAT_F16, 2},
            {"aLightmap", 0, 16, SCE_GXM_ATTRIBUTE_FORMAT_F32, 2}, {"aNormal", 1, 0, SCE_GXM_ATTRIBUTE_FORMAT_S8N, 4},
            {"aTangent", 1, 4, SCE_GXM_ATTRIBUTE_FORMAT_S8N, 4}};
        SceGxmVertexAttribute a[5]{};
        for (int i = 0; i < 5; ++i) {
            const auto* p = vertex(inputs[i].name);
            if (!p) return false;
            a[i].streamIndex = inputs[i].stream;
            a[i].offset = inputs[i].offset;
            a[i].format = inputs[i].format;
            a[i].componentCount = inputs[i].count;
            a[i].regIndex = sceGxmProgramParameterGetResourceIndex(p);
        }
        SceGxmVertexStream streams[2]{};
        streams[0].stride = sizeof(SceneVertex);
        streams[1].stride = sizeof(MirrorFrame);
        for (auto& s : streams) s.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
        m.wvp = vertex("wvp");
        m.eye = vertex("uEye");
        const char* const names[6] = {"uTint", "uLmTint", "uDirTint", "uMirrorAt", "uMirrorBy", "uSkyMean"};
        const char* const samplers[3] = {"tex", "texLm", "texSky"};
        for (int f = 0; f < 2; ++f) {
            const auto fragment = [&](const char* name) { return sceGxmProgramFindParameterByName(m.fragment[f].gxm, name); };
            for (int i = 0; i < 6; ++i) if (!(m.values[f][i] = fragment(names[i]))) return false;
            for (int i = 0; i < 3; ++i) {
                const auto* p = fragment(samplers[i]);
                if (!p) return false;
                m.unit[f][i] = sceGxmProgramParameterGetResourceIndex(p);
            }
        }
        SceGxmBlendInfo glass{};  // as the other glass
        glass.colorFunc = glass.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
        glass.colorSrc = glass.alphaSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
        glass.colorDst = glass.alphaDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        glass.colorMask = SCE_GXM_COLOR_MASK_ALL;
        const SceGxmBlendInfo* const blends[2] = {nullptr, &glass};
        if (!m.wvp || !m.eye || sceGxmShaderPatcherCreateVertexProgram(patcher_, m.vertex.id, a, 5, streams, 2, &m.vs) < 0) return false;
        for (int i = 0; i < 2; ++i)
            if (sceGxmShaderPatcherCreateFragmentProgram(patcher_, m.fragment[i].id, SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
                                                         SCE_GXM_MULTISAMPLE_NONE, blends[i], m.vertex.gxm, &m.fs[i]) < 0) return false;
        return true;
    }();
    char line[160];
    if (ready) std::snprintf(line, sizeof line, "render: reflections on, %u materials, %u pictures of %u KB, frames %u KB",
                             unsigned(mirrors_.file.looks.size()), unsigned(mirrors_.skies.size()), unsigned(mirrors_.file.sky_bytes / 1024),
                             unsigned(mirrors_.file.frames * sizeof(MirrorFrame) / 1024));
    else std::snprintf(line, sizeof line, "render: no reflections, %s", why);
    if (!ready) release_mirrors();
    if (log) log(line);
    return ready;
}

void Renderer::release_mirrors() {
    auto& m = mirrors_;
    if (m.vs) sceGxmShaderPatcherReleaseVertexProgram(patcher_, m.vs);
    for (auto* fs : m.fs) if (fs) sceGxmShaderPatcherReleaseFragmentProgram(patcher_, fs);
    for (auto* program : {&m.vertex, &m.fragment[0], &m.fragment[1]}) {
        if (program->id) sceGxmShaderPatcherUnregisterProgram(patcher_, program->id);
        std::free(program->data);
    }
    free_block(&m.pictures);
    free_block(&m.frames);
    m = {};
}

// The levels on the screen have changed, and with them the places of their materials and vertices.
void Renderer::place_mirrors() {
    auto& m = mirrors_;
    m.materials.clear();
    if (!m.vs) return;
    for (const auto* chunk : levels_->visible()) {
        const auto& entry = levels_->directory().levels[chunk->level];
        const auto found = m.file.levels.find(entry.name);
        if (found == m.file.levels.end()) continue;
        const auto& level = found->second;
        if (level.materials != chunk->scene.materials.size() || level.vertices != entry.vertices.bytes / sizeof(SceneVertex)) continue;
        m.materials.resize(size_t(chunk->material) + level.materials);
        const auto frames = int32_t(level.first) - int32_t(level.begin) - int32_t(chunk->vertices.start / sizeof(SceneVertex));
        for (const auto& row : level.rows) m.materials[size_t(chunk->material) + row.material] = {&m.file.looks[row.look], frames};
    }
}

// Sets all that the draw needs but its cull mode. The caller then draws, and must forget what it had set before.
bool Renderer::bind_mirror(const Mirrors::Place& place, const SceneDraw& draw, bool glass, const float wvp[16], const Camera& camera,
                           const float tint[4], const float light[4], float emission, const SceGxmTexture* picture, const SceGxmTexture* light_map) {
    auto& m = mirrors_;
    const auto& look = *place.look;
    void *vertex = nullptr, *fragment = nullptr;
    sceGxmSetVertexProgram(context_, m.vs);
    sceGxmSetFragmentProgram(context_, m.fs[glass]);
    if (sceGxmReserveVertexDefaultUniformBuffer(context_, &vertex) < 0 || !vertex ||
        sceGxmReserveFragmentDefaultUniformBuffer(context_, &fragment) < 0 || !fragment) return false;
    const float eye[3] = {camera.x, camera.y, camera.z}, transfer[4] = {emission, 0, 0, 1};
    const float at[4] = {look.at[0] * exposure_, look.at[1] * exposure_, look.at[2] * exposure_, look.front};
    const float by[4] = {look.by[0], look.by[1], look.by[2], look.angle};
    sceGxmSetUniformDataF(vertex, m.wvp, 0, 16, wvp);
    sceGxmSetUniformDataF(vertex, m.eye, 0, 3, eye);
    const float* const values[6] = {tint, light, transfer, at, by, look.mean};
    for (int i = 0; i < 6; ++i) sceGxmSetUniformDataF(fragment, m.values[glass][i], 0, i < 5 ? 4 : 3, values[i]);
    sceGxmSetFragmentTexture(context_, m.unit[glass][0], picture);
    sceGxmSetFragmentTexture(context_, m.unit[glass][1], light_map);
    sceGxmSetFragmentTexture(context_, m.unit[glass][2], &m.skies[look.sky]);
    sceGxmSetVertexStream(context_, 0, static_cast<uint8_t*>(vertex_base_) + size_t(draw.first_vertex) * sizeof(SceneVertex));
    sceGxmSetVertexStream(context_, 1, static_cast<uint8_t*>(m.frames.base) + (int32_t(draw.first_vertex) + place.frames) * int32_t(sizeof(MirrorFrame)));
    return true;
}
}}  // namespace amr::vita
#endif
