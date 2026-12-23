#include "vita/render.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <psp2/kernel/processmgr.h>

namespace amr::vita {
namespace {
using particles::ParticleVertex;
constexpr size_t quads = particles::VisualSimulator::quad_capacity;
constexpr size_t page_bytes = quads * 4 * sizeof(ParticleVertex);
constexpr size_t texture_bytes = 2 * 1024 * 1024;
// Prewarm stays within a bounded share of the cache: the rest is left to the
// frame-driven LRU, and prewarmed entries are evicted first (last_use 0).
constexpr size_t prewarm_bytes = 768 * 1024;
constexpr size_t prewarm_entries = 64;
// W1 fight core set, highest priority first (wave1j t5-ui-fx, validated
// against the recooked W1 APT1 materials and VTEX chains): Vorpal Lv01 blade
// trail (pattern, BG light, top edge) and idle FX; Lv01 NPC impact; flesh,
// Grunt damage/death and blood splashes; default hit dust; block deflect.
constexpr const char* prewarm_core[] = {
    "AliceGame/44225.vtex", "AliceGame/44224.vtex", "AliceGame/44227.vtex",
    "AliceGame/44194.vtex",
    "AliceGame/44079.vtex", "AliceGame/44219.vtex", "AliceGame/44223.vtex",
    "AliceGame/44237.vtex", "AliceGame/44240.vtex",
    "AliceGame/44133.vtex", "AliceGame/44135.vtex", "AliceGame/44244.vtex",
    "AliceGame/44096.vtex", "AliceGame/44097.vtex", "AliceGame/44233.vtex",
    "AliceGame/44116.vtex",
    "AliceGame/44140.vtex", "AliceGame/44230.vtex", "AliceGame/44238.vtex",
    "AliceGame/44239.vtex", "AliceGame/44268.vtex",
};
}

bool Renderer::init_particles(const std::string& texture_dir, LogFn log) {
    particle_texture_dir_ = texture_dir;
    const char* programs[] = {"particle_v","particle_f","particle_subuv_f"};
    for (unsigned i = 0; i < 3; ++i)
        if (!load_program(programs[i],"app0:shaders",i==0,&particle_programs_[i],log))
            return false;
    auto find = [&](unsigned program, const char* name) {
        return sceGxmProgramFindParameterByName(particle_programs_[program].gxm,name);
    };
    particle_wvp_ = find(0,"wvp");
    particle_tile_ = find(0,"uTile");
    const char* attributes[] = {"aPosition","aColor","aFrames"};
    SceGxmVertexAttribute attr[3]{};
    for (unsigned i = 0; i < 3; ++i) {
        const auto* param = find(0,attributes[i]);
        if (!param) return false;
        attr[i].regIndex = sceGxmProgramParameterGetResourceIndex(param);
        attr[i].offset = i==0?0:i==1?12:16;
        attr[i].componentCount = i==0?3:4;
        attr[i].format = i==0?SCE_GXM_ATTRIBUTE_FORMAT_F32:
                         i==1?SCE_GXM_ATTRIBUTE_FORMAT_U8N:SCE_GXM_ATTRIBUTE_FORMAT_U8;
    }
    if (!particle_wvp_ || !particle_tile_) return false;
    SceGxmVertexStream stream{};
    stream.stride = sizeof(ParticleVertex);
    stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;
    if (sceGxmShaderPatcherCreateVertexProgram(patcher_,particle_programs_[0].id,
            attr,3,&stream,1,&particle_vertex_program_) < 0) return false;

    SceGxmBlendInfo normal{};
    normal.colorFunc = normal.alphaFunc = SCE_GXM_BLEND_FUNC_ADD;
    normal.colorSrc = SCE_GXM_BLEND_FACTOR_ONE;
    normal.alphaSrc = SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
    normal.colorDst = normal.alphaDst = SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    normal.colorMask = SCE_GXM_COLOR_MASK_ALL;
    auto additive = normal;
    additive.colorSrc = additive.alphaSrc = SCE_GXM_BLEND_FACTOR_ONE;
    additive.colorDst = additive.alphaDst = SCE_GXM_BLEND_FACTOR_ONE;
    auto modulate = normal;
    modulate.colorSrc = SCE_GXM_BLEND_FACTOR_DST_COLOR;
    modulate.colorDst = SCE_GXM_BLEND_FACTOR_ZERO;
    const SceGxmBlendInfo blends[] = {normal,additive,modulate};
    for (unsigned i = 0; i < 2; ++i) {
        const auto* sampler = find(i+1,"tex");
        particle_material_[i] = find(i+1,"uMaterial");
        if (!sampler || !particle_material_[i]) return false;
        particle_sampler_[i] = sceGxmProgramParameterGetResourceIndex(sampler);
        for (unsigned mode = 0; mode < 3; ++mode)
            if (sceGxmShaderPatcherCreateFragmentProgram(patcher_,particle_programs_[i+1].id,
                    SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,SCE_GXM_MULTISAMPLE_NONE,&blends[mode],
                    particle_programs_[0].gxm,&particle_fragment_programs_[i][mode]) < 0) return false;
    }
    constexpr auto main_memory = SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE;
    if (!alloc_block(&particle_ring_,2*page_bytes,main_memory,SCE_GXM_MEMORY_ATTRIB_READ,"amr_particles",log) ||
        !alloc_block(&particle_indices_,quads*6*sizeof(uint16_t),main_memory,
                     SCE_GXM_MEMORY_ATTRIB_READ,"amr_particle_idx",log)) return false;
    stats_.user_bytes += particle_ring_.size + particle_indices_.size;
    auto* out = static_cast<uint16_t*>(particle_indices_.base);
    for (uint16_t i = 0; i < quads; ++i) {
        const uint16_t k = uint16_t(i*4);
        const uint16_t quad[] = {k,uint16_t(k+1),uint16_t(k+2),
                                uint16_t(k+2),uint16_t(k+1),uint16_t(k+3)};
        std::copy(std::begin(quad),std::end(quad),out+i*6);
    }
    prewarm_particle_textures();
    return true;
}

void Renderer::prewarm_particle_textures() {
    // init_particles runs before the first particle frame: nothing on the GPU
    // samples the cache yet, so uploads need no retirement.
    std::vector<std::string> paths;
    if (std::FILE* file = std::fopen((particle_texture_dir_ + "/prewarm.txt").c_str(), "r")) {
        char line[256];
        while (paths.size() < prewarm_entries && std::fgets(line, sizeof line, file)) {
            std::string path(line);
            while (!path.empty() && std::isspace(static_cast<unsigned char>(path.back())))
                path.pop_back();
            if (!path.empty() && path[0] != '#') paths.push_back(path);
        }
        std::fclose(file);
    } else {
        paths.assign(std::begin(prewarm_core), std::end(prewarm_core));
    }
    const uint64_t start = sceKernelGetProcessTimeWide();
    size_t bytes = 0;
    unsigned loaded = 0, over = 0, failed = 0;
    std::vector<ParticleTexture*> warmed;
    for (const auto& path : paths) {
        auto& item = particle_textures_[path];
        if (item.texture.width || item.failed) continue;
        std::string error;
        if (item.header.levels.empty() &&
            !scan_vita_texture_chain(particle_texture_dir_ + "/" + path, &item.header, &error)) {
            // Same silent-after-first-log fallback as a frame admission.
            item.failed = true;
            ++failed;
            if (log_) log_(("render: particle texture " + particle_texture_dir_ + "/" + path +
                            " skipped: " + error).c_str());
            continue;
        }
        if (bytes + item.header.chain_bytes > prewarm_bytes) {
            ++over;
            continue;
        }
        admit_particle_texture(path);
        if (!item.texture.width) {
            ++failed;
            continue;
        }
        bytes += item.header.chain_bytes;
        ++loaded;
        warmed.push_back(&item);
    }
    // Unpinned: the frame LRU may reclaim them first if a fight needs room.
    for (auto* item : warmed) item->last_use = 0;
    if (log_) {
        char line[200];
        std::snprintf(line, sizeof line,
                      "render: particle prewarm %u/%u textures, %u B of %u B cache (cap %u), "
                      "%u over cap, %u failed, %.2f ms",
                      loaded, unsigned(paths.size()), unsigned(bytes), unsigned(texture_bytes),
                      unsigned(prewarm_bytes), over, failed,
                      double(sceKernelGetProcessTimeWide() - start) / 1000.0);
        log_(line);
    }
}

particles::VisualView Renderer::particle_view(const Camera& c) const {
    particles::VisualView view;
    const float sn=std::sin(c.yaw), cs=std::cos(c.yaw);
    const float sp=std::sin(c.pitch), cp=std::cos(c.pitch);
    view.camera.origin = {c.x,c.y,c.z};
    view.camera.axes[0] = {cp*cs,cp*sn,sp};
    view.camera.axes[1] = {-sn,cs,0};
    view.camera.axes[2] = {-sp*cs,-sp*sn,cp};
    view.tan_half_vertical = std::tan(c.fov_y*.5f);
    view.aspect = float(width_)/float(height_);
    view.near = c.znear;
    view.far = c.zfar;
    view.width = unsigned(scene_target_ ? scene_width_ : width_);
    view.height = unsigned(scene_target_ ? scene_height_ : height_);
    return view;
}

void Renderer::prepare_particle_textures(const particles::VisualFrame& frame) {
    // All reads of the previous frame are retired. Admit the textures most
    // important to this frame first and keep them pinned through submission.
    auto& order = particle_upload_order_;
    order.clear();
    for (const auto& batch : frame.batches) order.push_back(&batch);
    std::stable_sort(order.begin(),order.end(),[](const auto* a,const auto* b) {
        return a->priority > b->priority;
    });
    for (const auto* batch : order) admit_particle_texture(batch->material->texture);
    order.clear();
}

void Renderer::admit_particle_texture(const std::string& relative_path) {
    if (relative_path.empty()) return;
    auto& item = particle_textures_[relative_path];
    if (item.failed || item.last_use == frame_index_+1) return;
    item.last_use = frame_index_+1;
    if (item.texture.width) return;
    const std::string path = particle_texture_dir_ + "/" + relative_path;
    std::string error;
    if (item.header.levels.empty() && !scan_vita_texture_chain(path,&item.header,&error)) {
        item.failed = true;
        if (log_) log_(("render: particle texture " + path + " skipped: " + error).c_str());
        return;
    }
    const size_t need = item.header.chain_bytes;
    if (need > texture_bytes) {
        item.failed = true;
        if (log_) log_(("render: particle texture exceeds the arena: " + path).c_str());
        return;
    }
    if (!particle_texture_mem_.base) {
        if (!alloc_block(&particle_texture_mem_,texture_bytes,SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                         SCE_GXM_MEMORY_ATTRIB_READ,"amr_particle_tex",log_)) {
            item.failed = true;
            return;
        }
        stats_.cdram_bytes += particle_texture_mem_.size;
    }

    auto& resident = particle_resident_;
    resident.clear();
    for (auto& kv : particle_textures_)
        if (kv.second.texture.width) resident.push_back(&kv.second);
    std::sort(resident.begin(),resident.end(),[](const auto* a,const auto* b) {
        return a->offset < b->offset;
    });
    for (;;) {
        size_t offset = 0;
        bool hole = false;
        auto oldest = resident.end();
        for (auto it = resident.begin(); it != resident.end(); ++it) {
            const auto& used = **it;
            if (used.offset-offset >= need) {
                hole = true;
                break;
            }
            offset = used.offset+used.header.chain_bytes;
            if (used.last_use != frame_index_+1 &&
                (oldest == resident.end() || used.last_use < (*oldest)->last_use)) oldest = it;
        }
        if (hole || texture_bytes-offset >= need) {
            TextureData data;
            auto* dst = static_cast<uint8_t*>(particle_texture_mem_.base)+offset;
            if (!read_vita_texture(path,&data,&error) || data.mips.empty() ||
                !upload_texture_chain(data,item.header,dst,need,nullptr,&item.texture,path.c_str(),log_)) {
                item.failed = true;
                item.texture = {};
                if (log_) log_(("render: particle texture upload skipped: " + path + " " + error).c_str());
            } else {
                item.offset = offset;
            }
            break;
        }
        if (oldest == resident.end()) break;
        (*oldest)->texture = {};
        resident.erase(oldest);
    }
    resident.clear();
}

void Renderer::draw_particles(const particles::VisualFrame& frame, const float wvp[16], bool probe) {
    const unsigned slot = frame_index_ & 1u;
    const size_t bytes = frame.vertices.size()*sizeof(ParticleVertex);
    if (!particle_ring_.base || bytes > page_bytes || particle_slot_serial_[slot] > finished_frames_) return;
    auto* base = static_cast<uint8_t*>(particle_ring_.base)+slot*page_bytes;
    const uint64_t start = probe ? sceKernelGetProcessTimeWide() : 0;
    std::memcpy(base,frame.vertices.data(),bytes);
    if (probe) {
        particle_copy_us_ = sceKernelGetProcessTimeWide()-start;
        particle_probe_bytes_ = bytes;
        particle_probe_pixels_ = frame.pixels;
    }
    particle_slot_serial_[slot] = frame_index_+1;
    if (probe && frame.pixels == 0) return;
    sceGxmSetVertexProgram(context_,particle_vertex_program_);
    sceGxmSetCullMode(context_,SCE_GXM_CULL_NONE);
    sceGxmSetTwoSidedEnable(context_,SCE_GXM_TWO_SIDED_DISABLED);
    sceGxmSetFrontDepthFunc(context_,probe?SCE_GXM_DEPTH_FUNC_ALWAYS:SCE_GXM_DEPTH_FUNC_LESS_EQUAL);
    sceGxmSetFrontDepthWriteEnable(context_,SCE_GXM_DEPTH_WRITE_DISABLED);
    sceGxmSetVertexStream(context_,0,base);
    for (const auto& batch : frame.batches) {
        const unsigned shader = unsigned(batch.two_tap);
        const unsigned blend = unsigned(batch.material->blend);
        if (!batch.count) continue;
        const auto it = particle_textures_.find(batch.material->texture);
        if (it == particle_textures_.end() || !it->second.texture.width) {
            // Missing or not resident this frame: drawn without the batch. A
            // failed file already logged once on admission; log the first skip.
            if (!particle_skip_logged_ && log_) {
                particle_skip_logged_ = true;
                log_(("render: particle batch skipped, texture not resident: " +
                      batch.material->texture).c_str());
            }
            continue;
        }
        const auto* texture = &it->second.texture.gxm;
        const auto format = TextureFormat(it->second.header.format);
        const bool rgb_mask = blend != 1 && (format == TextureFormat::DXT1 || format == TextureFormat::G8);
        sceGxmSetFragmentProgram(context_,particle_fragment_programs_[shader][blend]);
        void* uniforms = nullptr;
        if (sceGxmReserveVertexDefaultUniformBuffer(context_,&uniforms) < 0) break;
        sceGxmSetUniformDataF(uniforms,particle_wvp_,0,16,wvp);
        const float tile[] = {1.f/float(batch.columns),1.f/float(batch.rows)};
        sceGxmSetUniformDataF(uniforms,particle_tile_,0,2,tile);
        if (sceGxmReserveFragmentDefaultUniformBuffer(context_,&uniforms) < 0) break;
        const float material[] = {blend==2 ? 1.f : 0.f, rgb_mask ? 1.f : 0.f, blend==1 ? 1.f : 0.f};
        sceGxmSetUniformDataF(uniforms,particle_material_[shader],0,3,material);
        sceGxmSetFragmentTexture(context_,particle_sampler_[shader],texture);
        sceGxmDraw(context_,SCE_GXM_PRIMITIVE_TRIANGLES,SCE_GXM_INDEX_FORMAT_U16,
                   static_cast<const uint16_t*>(particle_indices_.base)+6*batch.first,6*batch.count);
        ++draw_calls_;
        ++effect_batches_;
    }
}

} // namespace amr::vita
