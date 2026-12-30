#pragma once
#include "mpk2_format.h"

namespace amr::mpk2 {
// Inspect exactly one complete, self-contained frame before decoding.
bool validColdFrame(const uint8_t* input, uint32_t stored, uint32_t raw);

// One fixed arena per independent reader workspace. The context lives
// inside its arena and must never be copied, moved or freed separately.
class BlockDecoder {
    alignas(8) uint8_t arena[128 * 1024];
    void* context;

  public:
    BlockDecoder();
    BlockDecoder(const BlockDecoder&) = delete;
    BlockDecoder& operator=(const BlockDecoder&) = delete;
    bool ready() const { return context != nullptr; }
    // Both buffers have blockSize bytes. The compressed input becomes
    // scratch after LZ4, so the returned pointer can refer to either.
    uint8_t* decode(uint32_t kind, uint8_t* input, uint32_t stored, uint8_t* output, uint32_t raw);
};
} // namespace amr::mpk2
