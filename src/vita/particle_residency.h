#pragma once

#include <cstddef>
#include <cstdint>

namespace amr::vita {

// The memory blocks of both candidate pools take whole 256 KiB pages.
// The caller supplies distinct paths in a stable order (ParticleLife::picture_files).
constexpr size_t particle_page_bytes = 256 * 1024;
constexpr size_t particle_arena_limit = 4 * 1024 * 1024;

struct ParticleResidency {
    uint64_t requested = 0;
    size_t reserved = 0, used = 0, loaded = 0;
    bool contiguous = false;
};

// Scan each header once. A failed transfer leaves the space for the next
// picture. Never evict a picture or retry a read during submission.
template<class Files, class Scan, class Allocate, class Upload>
ParticleResidency preload_particle_textures(const Files& files, Scan scan, Allocate allocate, Upload upload) {
    ParticleResidency result;
    for (const auto& file : files) result.requested += scan(file);
    const size_t bounded = result.requested > particle_arena_limit ? particle_arena_limit : size_t(result.requested);
    size_t bytes = (bounded + particle_page_bytes - 1) / particle_page_bytes * particle_page_bytes;
    for (; bytes; bytes -= particle_page_bytes) {
        if (allocate(bytes, false)) break;
        if (allocate(bytes, true)) {
            result.contiguous = true;
            break;
        }
    }
    result.reserved = bytes;
    for (const auto& file : files) {
        if (result.used == bytes) break;
        const size_t written = upload(file, result.used, bytes - result.used);
        if (!written) continue;
        result.used += written;
        ++result.loaded;
    }
    return result;
}

} // namespace amr::vita
