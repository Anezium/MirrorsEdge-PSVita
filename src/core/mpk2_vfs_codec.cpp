#include "mpk2_vfs_codec.h"
#include "lz_block.h"
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>
#include <cstring>

namespace amr::mpk2 {
bool validColdFrame(const uint8_t* input, uint32_t stored, uint32_t raw) {
    ZSTD_frameHeader frame{};
    return raw && raw <= blockSize && stored && stored <= blockSize &&
           ZSTD_getFrameHeader(&frame, input, stored) == 0 && frame.frameType == ZSTD_frame &&
           !frame.dictID && frame.windowSize <= blockSize && frame.frameContentSize == raw &&
           ZSTD_findFrameCompressedSize(input, stored) == stored;
}

BlockDecoder::BlockDecoder() : context(ZSTD_initStaticDCtx(arena, sizeof arena)) {}

uint8_t* BlockDecoder::decode(uint32_t kind, uint8_t* input, uint32_t stored, uint8_t* output,
                              uint32_t raw, uint8_t* destination) {
    if (!compressed(kind) || !validCodec(typedBlocks | coldFrames, kind, raw, stored)) return nullptr;
    if (kind == Zstd) {
        if (!context || !validColdFrame(input, stored, raw)) return nullptr;
        auto* ctx = static_cast<ZSTD_DCtx*>(context);
        return ZSTD_decompressDCtx(ctx, output, raw, input, stored) == raw ? output : nullptr;
    }
    if (!lz4_block_decode(input, stored, output, raw)) return nullptr;
    const auto step = stride(kind);
    if (!step) return output;
    if (destination) input = destination;
    const auto words = raw / step;
    for (unsigned lane = 0; lane < step; ++lane)
        for (unsigned i = 0; i < words; ++i)
            input[i * step + lane] = output[lane * words + i];
    const auto end = words * step;
    std::memcpy(input + end, output + end, raw - end);
    return input;
}
} // namespace amr::mpk2
