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
    // With no destination, input also serves as blockSize scratch.
    // With a destination, only stored input bytes are needed and they
    // are never modified. The destination must hold raw bytes.
    uint8_t* decode(uint32_t kind, uint8_t* input, uint32_t stored, uint8_t* output, uint32_t raw, uint8_t* destination = nullptr);
};
} // namespace amr::mpk2
