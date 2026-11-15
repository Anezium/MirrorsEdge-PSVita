#include "vita/render.h"
#include <algorithm>
#include <cstdio>
namespace amr { namespace vita {
namespace { uint32_t align_up(uint32_t n, uint32_t a) { return (n+a-1)&~(a-1); } }
bool Renderer::prepare_skin_slot(unsigned slot) {
    // The preceding submit's Finish already retired N-2 before N-1 was
    // submitted. Thus alternating slots normally need no wait before skin N.
    // Explicit serial tracking also protects an accidental repeated slot.
    if (skin_slot_serial_[slot & 1] > finished_frames_) wait_previous_frame();
    if (skin_slots_[0].empty()) {
        std::vector<size_t> counts{character_vertex_count_};
        skin_slots_[0].push_back(character_vertices());
        for (const auto& part : character_parts_) {
            counts.push_back(part.vertex_count); skin_slots_[0].push_back(part.vertices);
        }
        for (size_t i = 0; i < npc_instance_vertices_.size(); ++i) {
            counts.push_back(npc_vertex_capacity(i)); skin_slots_[0].push_back(npc_vertices(i));
        }
        size_t bytes = 0;
        for (size_t n : counts) bytes += align_up(uint32_t(n * sizeof(AliceDrawVertex)), 16);
        if (!alloc_block(&skin_ring_mem_, std::max(size_t(16), bytes),
            SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, SCE_GXM_MEMORY_ATTRIB_READ,
            "amr_skin_ring", log_)) { skin_slots_[0].clear(); return false; }
        stats_.user_bytes += skin_ring_mem_.size;
        auto cursor = static_cast<uint8_t*>(skin_ring_mem_.base);
        for (size_t n : counts) {
            skin_slots_[1].push_back(n ? reinterpret_cast<AliceDrawVertex*>(cursor) : nullptr);
            cursor += align_up(uint32_t(n * sizeof(AliceDrawVertex)), 16);
        }
        if (log_) {
            char line[192];
            std::snprintf(line, sizeof line, "pipeline skin ring second slot payload %llu RAM %llu CDRAM 0",
                static_cast<unsigned long long>(bytes), static_cast<unsigned long long>(skin_ring_mem_.size));
            log_(line);
        }
    }
    const auto& pointers = skin_slots_[slot & 1];
    skin_slot_serial_[slot & 1] = frame_index_ + 1;
    character_vertex_base_ = pointers[0];
    size_t k = 1;
    for (auto& part : character_parts_) part.vertices = pointers[k++];
    for (auto& row : npc_instance_vertices_) row = pointers[k++];
    return true;
}

} }
