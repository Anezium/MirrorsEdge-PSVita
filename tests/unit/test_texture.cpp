// Texture unit tests: synthetic Xenos-tiled buffers, endian swaps, DXT block
// decoding and the offline container round-trip. No game data is read.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/texture.h"
#include "test.h"
#include <unistd.h>

using namespace amr;

namespace {

std::vector<uint8_t> make_tiled(int blocks_w, int blocks_h, int tiled_w, int tiled_h, int bpb,
                                int sx_offset, int sy_offset, int log_bpb) {
    std::vector<uint8_t> tiled(size_t(tiled_w) * size_t(tiled_h) * bpb, 0);
    for (int y = 0; y < blocks_h; ++y) {
        for (int x = 0; x < blocks_w; ++x) {
            const uint32_t swz =
                xbox360_tiled_offset(x + sx_offset, y + sy_offset, tiled_w, log_bpb);
            const size_t at = size_t(swz) * size_t(bpb);
            for (int k = 0; k < bpb; ++k)
                tiled[at + size_t(k)] = uint8_t((y * blocks_w + x) * 13 + k + 1);
        }
    }
    return tiled;
}

}  // namespace

TEST(texture_tiled_offset_known_values) {
    // 128x128 DXT1: 32 x 32 blocks, 8 bytes per block.
    CHECK_EQ(xbox360_tiled_offset(0, 0, 32, 3), 0u);
    CHECK_EQ(xbox360_tiled_offset(1, 0, 32, 3), 1u);
    CHECK_EQ(xbox360_tiled_offset(2, 0, 32, 3), 4u);
    CHECK_EQ(xbox360_tiled_offset(3, 0, 32, 3), 5u);
    CHECK_EQ(xbox360_tiled_offset(0, 1, 32, 3), 2u);
    CHECK_EQ(xbox360_tiled_offset(8, 0, 32, 3), 8u);
    CHECK_EQ(xbox360_tiled_offset(0, 8, 32, 3), 528u);
    CHECK_EQ(xbox360_tiled_offset(31, 31, 32, 3), 1007u);
}

TEST(texture_untile_dxt1_64) {
    constexpr int blocks = 16;  // 64x64 texels, 16x16 blocks
    const auto tiled = make_tiled(blocks, blocks, 32, 32, 8, 0, 0, 3);
    std::vector<uint8_t> out;
    CHECK(untile_xbox360(tiled.data(), tiled.size(), 64, 64, TextureFormat::DXT1, &out));
    CHECK_EQ(int(out.size()), blocks * blocks * 8);
    for (int y = 0; y < blocks; ++y) {
        for (int x = 0; x < blocks; ++x) {
            const size_t at = (size_t(y) * blocks + size_t(x)) * 8;
            for (int k = 0; k < 8; ++k)
                CHECK_EQ(int(out[at + size_t(k)]),
                         int(uint8_t((y * blocks + x) * 13 + k + 1)));
        }
    }
}

TEST(texture_untile_dxt5_16_bottom_right) {
    constexpr int blocks = 4;  // 16x16 texels, 4x4 blocks
    // A 16x16 level sits in the bottom-right 4x4-block corner of its 32x32
    // block tile (128x128 alignment for 16-byte DXT blocks).
    const auto tiled = make_tiled(blocks, blocks, 32, 32, 16, 4, 4, 4);
    std::vector<uint8_t> out;
    CHECK(untile_xbox360(tiled.data(), tiled.size(), 16, 16, TextureFormat::DXT5, &out));
    CHECK_EQ(int(out.size()), blocks * blocks * 16);
    for (int i = 0; i < blocks * blocks; ++i) {
        for (int k = 0; k < 16; ++k)
            CHECK_EQ(int(out[size_t(i) * 16 + size_t(k)]),
                     int(uint8_t(i * 13 + k + 1)));
    }
}

TEST(texture_untile_g8) {
    constexpr int blocks = 64;  // 64x64 texels, 64-byte alignment for G8
    const auto tiled = make_tiled(blocks, blocks, 64, 64, 1, 0, 0, 0);
    std::vector<uint8_t> out;
    CHECK(untile_xbox360(tiled.data(), tiled.size(), 64, 64, TextureFormat::G8, &out));
    CHECK_EQ(int(out.size()), blocks * blocks);
    for (int i = 0; i < blocks * blocks; ++i)
        CHECK_EQ(int(out[size_t(i)]), int(uint8_t(i * 13 + 1)));
}

TEST(texture_untile_rejects_short_input) {
    const std::vector<uint8_t> tiny(16, 0);
    std::vector<uint8_t> out;
    CHECK(!untile_xbox360(tiny.data(), tiny.size(), 64, 64, TextureFormat::DXT1, &out));
}

TEST(texture_swap_words) {
    std::vector<uint8_t> dxt = {1, 2, 3, 4, 5, 6, 7, 8};
    swap_texture_words(dxt.data(), dxt.size(), TextureFormat::DXT1);
    CHECK_EQ(int(dxt[0]), 2);
    CHECK_EQ(int(dxt[1]), 1);
    CHECK_EQ(int(dxt[6]), 8);
    CHECK_EQ(int(dxt[7]), 7);

    std::vector<uint8_t> rgba = {1, 2, 3, 4, 5, 6, 7, 8};
    swap_texture_words(rgba.data(), rgba.size(), TextureFormat::A8R8G8B8);
    CHECK_EQ(int(rgba[0]), 4);
    CHECK_EQ(int(rgba[1]), 3);
    CHECK_EQ(int(rgba[2]), 2);
    CHECK_EQ(int(rgba[3]), 1);
    CHECK_EQ(int(rgba[4]), 8);

    std::vector<uint8_t> g8 = {1, 2, 3, 4};
    swap_texture_words(g8.data(), g8.size(), TextureFormat::G8);
    CHECK_EQ(int(g8[0]), 1);
    CHECK_EQ(int(g8[3]), 4);
}

TEST(texture_dxt1_decode_four_colors) {
    // c0 red 0xF800, c1 blue 0x001F; c0 > c1 so the 4-colour mode is used.
    std::vector<uint8_t> data(8, 0);
    data[0] = 0x00;
    data[1] = 0xF8;
    data[2] = 0x1F;
    data[3] = 0x00;
    data[4] = 0xE4;  // pixels: 0, 1, 2, 3 (2 bits each, low bits first)
    TextureMip mip;
    mip.width = 4;
    mip.height = 4;
    mip.data = data;
    std::vector<uint8_t> rgba;
    CHECK(decode_texture_mip(mip, TextureFormat::DXT1, &rgba, nullptr));
    CHECK_EQ(int(rgba.size()), 64);
    CHECK_EQ(int(rgba[0]), 255);
    CHECK_EQ(int(rgba[1]), 0);
    CHECK_EQ(int(rgba[2]), 0);
    CHECK_EQ(int(rgba[3]), 255);
    CHECK_EQ(int(rgba[7]), 255);  // blue pixel
    CHECK_EQ(int(rgba[8]), 170);  // 2/3 red + 1/3 blue
    CHECK_EQ(int(rgba[10]), 85);
    CHECK_EQ(int(rgba[12]), 85);  // 1/3 red + 2/3 blue
    CHECK_EQ(int(rgba[14]), 170);
}

TEST(texture_dxt1_decode_three_color_transparent) {
    // c0 blue < c1 red: three colours and transparent black for index 3.
    std::vector<uint8_t> data(8, 0);
    data[0] = 0x1F;
    data[1] = 0x00;
    data[2] = 0x00;
    data[3] = 0xF8;
    data[4] = 0x03;  // first pixel index 3, rest index 0
    TextureMip mip;
    mip.width = 4;
    mip.height = 4;
    mip.data = data;
    std::vector<uint8_t> rgba;
    CHECK(decode_texture_mip(mip, TextureFormat::DXT1, &rgba, nullptr));
    CHECK_EQ(int(rgba[3]), 0);
    CHECK_EQ(int(rgba[0]), 0);
    CHECK_EQ(int(rgba[4 + 3]), 255);
}

TEST(texture_dxt5_alpha) {
    std::vector<uint8_t> data(16, 0);
    data[0] = 255;  // a0
    data[1] = 0;    // a1
    data[2] = 7 << 3;  // pixel 1 uses alpha index 7
    // Color block: white endpoints, all indices 0.
    data[8] = 0xFF;
    data[9] = 0xFF;
    data[10] = 0xFF;
    data[11] = 0xFF;
    TextureMip mip;
    mip.width = 4;
    mip.height = 4;
    mip.data = data;
    std::vector<uint8_t> rgba;
    CHECK(decode_texture_mip(mip, TextureFormat::DXT5, &rgba, nullptr));
    CHECK_EQ(int(rgba[3]), 255);       // index 0 -> a0
    CHECK_EQ(int(rgba[4 + 3]), 36);    // index 7 -> (255 + 6*0) / 7
}

TEST(texture_dxt3_alpha) {
    std::vector<uint8_t> data(16, 0);
    // Explicit 4-bit alpha, all 0xF.
    for (int i = 0; i < 8; ++i) data[i] = 0xFF;
    // Colour block: white endpoints, all indices 0.
    data[8] = 0xFF;
    data[9] = 0xFF;
    data[10] = 0xFF;
    data[11] = 0xFF;
    TextureMip mip;
    mip.width = 4;
    mip.height = 4;
    mip.data = data;
    std::vector<uint8_t> rgba;
    CHECK(decode_texture_mip(mip, TextureFormat::DXT3, &rgba, nullptr));
    CHECK_EQ(int(rgba[0]), 255);
    CHECK_EQ(int(rgba[1]), 255);
    CHECK_EQ(int(rgba[3]), 255);
    CHECK_EQ(int(rgba[4 * 15 + 3]), 255);
}

TEST(texture_a8r8g8b8_decode) {
    // After the Xenos dword swap the bytes of 0xAARRGGBB are B,G,R,A.
    std::vector<uint8_t> data = {0x30, 0x20, 0x10, 0x40, 0x03, 0x02, 0x01, 0x04};
    TextureMip mip;
    mip.width = 2;
    mip.height = 1;
    mip.data = data;
    std::vector<uint8_t> rgba;
    CHECK(decode_texture_mip(mip, TextureFormat::A8R8G8B8, &rgba, nullptr));
    CHECK_EQ(int(rgba[0]), 0x10);
    CHECK_EQ(int(rgba[1]), 0x20);
    CHECK_EQ(int(rgba[2]), 0x30);
    CHECK_EQ(int(rgba[3]), 0x40);
    CHECK_EQ(int(rgba[4]), 0x01);
    CHECK_EQ(int(rgba[5]), 0x02);
    CHECK_EQ(int(rgba[6]), 0x03);
    CHECK_EQ(int(rgba[7]), 0x04);
}

TEST(texture_container_round_trip) {
    TextureData tex;
    tex.name = "TestTexture";
    tex.path = "Chapter1_L1_Doctor_Ins.Texture2D.TestTexture";
    tex.class_name = "Texture2D";
    tex.format = TextureFormat::DXT1;
    tex.width = 8;
    tex.height = 8;
    tex.srgb = true;
    tex.first_mip = 1;
    TextureMip a;
    a.width = 8;
    a.height = 8;
    a.data.resize(32);
    TextureMip b;
    b.width = 4;
    b.height = 4;
    b.data.resize(8);
    for (size_t i = 0; i < a.data.size(); ++i) a.data[i] = uint8_t(i + 1);
    for (size_t i = 0; i < b.data.size(); ++i) b.data[i] = uint8_t(200 - i);
    tex.mips.push_back(a);
    tex.mips.push_back(b);

    const char* path = "amr_texture_test.vtex";
    std::string err;
    CHECK(write_vita_texture(tex, path, &err));
    TextureData read;
    CHECK(read_vita_texture(path, &read, &err));
    std::remove(path);
    CHECK(read.name == "TestTexture");
    CHECK_EQ(int(read.format == TextureFormat::DXT1), 1);
    CHECK_EQ(read.width, 8);
    CHECK_EQ(read.height, 8);
    CHECK_EQ(read.first_mip, 1);
    CHECK_EQ(int(read.mips.size()), 2);
    CHECK_EQ(read.mips[0].width, 8);
    CHECK_EQ(read.mips[1].height, 4);
    CHECK(read.mips[0].data == a.data);
    CHECK(read.mips[1].data == b.data);
}

TEST(texture_format_names) {
    CHECK(std::string(texture_format_name(TextureFormat::DXT1)) == "PF_DXT1");
    CHECK(texture_format_from_name("PF_DXT5") == TextureFormat::DXT5);
    CHECK(texture_format_from_name("PF_A8R8G8B8") == TextureFormat::A8R8G8B8);
    CHECK(texture_format_from_name("PF_Bogus") == TextureFormat::Unknown);
}

TEST(texture_mip_capable_is_the_scene_chain_policy) {
    for (uint8_t format : {1, 2, 3, 4, 5, 6}) CHECK(vita_texture_mip_capable(format));
    CHECK(!vita_texture_mip_capable(0));
    CHECK(!vita_texture_mip_capable(7));
    CHECK(!vita_texture_mip_capable(8));
    CHECK(!vita_texture_mip_capable(9));
    // The irradiance atlas is one RGB9E5 base level: no chain to upload and the
    // format itself stays excluded, so a future converter cannot add levels.
    TextureData atlas;
    atlas.name = "Irradiance";
    atlas.format = TextureFormat::RGB9E5;
    atlas.width = 16;
    atlas.height = 8;
    TextureMip mip;
    mip.width = 16;
    mip.height = 8;
    mip.data.assign(vita_texture_level_bytes(8, 16, 8), 0);
    atlas.mips.push_back(mip);
    char path[] = "/tmp/amr-atlas-vtex-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    std::string error;
    CHECK(write_vita_texture(atlas, path, &error));
    VitaTextureChain chain;
    CHECK(scan_vita_texture_chain(path, &chain, &error));
    std::remove(path);
    CHECK_EQ(chain.levels.size(), 1u);
    CHECK_EQ(chain.chain_bytes, 512u);
    CHECK_EQ(chain.chain_bytes, size_t(chain.levels.front().bytes));
    CHECK(!vita_texture_scene_chain(chain, true));
    CHECK_EQ(vita_texture_scene_arena_bytes(chain, true), 512u);
}

TEST(texture_scene_arena_reserves_chains_or_base_levels) {
    // A DXT1 chain of 16x16 and 8x8: 128 + 32 B, 16-byte aligned.
    VitaTextureChain chain;
    chain.format = 1;
    chain.levels = {{16, 16, 128}, {8, 8, 32}};
    chain.payload_bytes = chain.chain_bytes = 160;
    CHECK(vita_texture_scene_chain(chain, true));
    CHECK_EQ(vita_texture_scene_arena_bytes(chain, true), 160u);
    CHECK(!vita_texture_scene_chain(chain, false));
    CHECK_EQ(vita_texture_scene_arena_bytes(chain, false), 128u);
    // One stored level is a base level even with mips on.
    VitaTextureChain single;
    single.format = 1;
    single.levels = {{16, 16, 128}};
    CHECK(!vita_texture_scene_chain(single, true));
    CHECK_EQ(vita_texture_scene_arena_bytes(single, true), 128u);
    // A chart atlas format never chains, whatever the level count or switch.
    VitaTextureChain atlas;
    atlas.format = 8;
    atlas.levels = {{16, 16, 1024}, {8, 8, 256}};
    atlas.chain_bytes = 1280;
    CHECK(!vita_texture_scene_chain(atlas, true));
    CHECK_EQ(vita_texture_scene_arena_bytes(atlas, true), 1024u);
    // An empty container reserves nothing.
    CHECK_EQ(vita_texture_scene_arena_bytes(VitaTextureChain{}, true), 0u);
}

TEST(texture_chain_scan_reports_the_uploadable_chain) {
    // 16x16 DXT1 with two levels: the payloads are 128 + 32 B and the container
    // places the second level on the next 16-byte boundary (128 stays aligned).
    TextureData tex;
    tex.name = "Chain";
    tex.format = TextureFormat::DXT1;
    tex.width = 16;
    tex.height = 16;
    for (int size : {16, 8}) {
        TextureMip mip;
        mip.width = size;
        mip.height = size;
        mip.data.assign(vita_texture_level_bytes(1, size, size), uint8_t(size));
        tex.mips.push_back(mip);
    }
    char path[] = "/tmp/amr-chain-vtex-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    std::string error;
    CHECK(write_vita_texture(tex, path, &error));
    VitaTextureChain chain;
    CHECK(scan_vita_texture_chain(path, &chain, &error));
    std::remove(path);
    CHECK_EQ(int(chain.format), 1);
    CHECK_EQ(chain.levels.size(), 2u);
    CHECK_EQ(chain.levels[0].width, 16);
    CHECK_EQ(chain.levels[1].height, 8);
    CHECK_EQ(chain.levels[0].bytes, 128u);
    CHECK_EQ(chain.levels[1].bytes, 32u);
    CHECK_EQ(chain.payload_bytes, 160u);
    CHECK_EQ(chain.chain_bytes, 160u);
    CHECK_EQ(chain.file_bytes, 224u);
    // The core level sizes are the container's block rules, and a truncated
    // container is refused rather than uploaded.
    CHECK_EQ(vita_texture_level_bytes(3, 512, 256), 131072u);
    CHECK_EQ(vita_texture_level_bytes(6, 128, 64), 8192u);
    CHECK_EQ(vita_texture_level_bytes(4, 33, 7), 924u);
    CHECK_EQ(vita_texture_level_bytes(9, 8, 8), 0u);
    CHECK(!scan_vita_texture_chain("/nonexistent/Chain.vtex", &chain, &error));
}

TEST(texture_lzx_rejects_truncated_input) {
    std::vector<uint8_t> out;
    std::string err;
    CHECK(!lzx_decompress(nullptr, 0, 16, &out, &err));
    const uint8_t byte = 0;
    CHECK(!lzx_decompress(&byte, 1, 16, &out, &err));
    CHECK(!decompress_bulk_chunk(&byte, 1, 16, &out, &err));
}

TEST(texture_rgba16f_preserves_hdr_and_rejects_nonfinite) {
    TextureData tex;tex.name="hdr";tex.format=TextureFormat::RGBA16F;tex.width=tex.height=1;
    TextureMip mip;mip.width=mip.height=1;
    // IEEE half values: 0, 0.5, 16, 1, little endian; no gamma conversion.
    mip.data={0,0,0,0x38,0,0x4c,0,0x3c};tex.mips.push_back(mip);
    char path[]="/tmp/amr-hdr-vtex-XXXXXX";int fd=mkstemp(path);CHECK(fd>=0);if(fd<0)return;close(fd);
    std::string error;CHECK(write_vita_texture(tex,path,&error));TextureData decoded;
    CHECK(read_vita_texture(path,&decoded,&error));unlink(path);
    CHECK(decoded.format==TextureFormat::RGBA16F);CHECK(!decoded.srgb);
    std::vector<float> values;CHECK(decode_texture_mip_float(decoded.mips[0],decoded.format,&values,&error));
    CHECK_EQ(values.size(),4u);CHECK_NEAR(values[0],0,0);CHECK_NEAR(values[1],.5,0);
    CHECK_NEAR(values[2],16,0);CHECK_NEAR(values[3],1,0);
    auto bad=mip;bad.data.resize(7);CHECK(!decode_texture_mip_float(bad,tex.format,&values,&error));
    bad=mip;bad.data[1]=0x7c;CHECK(!decode_texture_mip_float(bad,tex.format,&values,&error));
}

TEST(texture_rgb9e5_reference_bits_hdr_range_and_rounding) {
    // EXT_texture_shared_exponent: decoded R,G,B = mantissa * 2^(E-24).
    CHECK_EQ(encode_rgb9e5(0,0,0),0u);
    CHECK_EQ(encode_rgb9e5(1,.5f,.25f),(16u<<27)|(64u<<18)|(128u<<9)|256u);
    CHECK_EQ(encode_rgb9e5(65408,65408,65408),0xffffffffu);
    float rgb[3];decode_rgb9e5(encode_rgb9e5(1.999f,1,.5f),rgb);
    CHECK_NEAR(rgb[0],2,0);CHECK_NEAR(rgb[1],1,0);CHECK_NEAR(rgb[2],.5,0);
    decode_rgb9e5(1,rgb);CHECK_NEAR(rgb[0],std::ldexp(1.0,-24),0);
    for(float peak: {0.00001f,.001f,.1f,1.0f,13.730959f,100.0f,65408.0f}) {
        float input[3]={peak,peak*.2f,peak*.01f};uint32_t word=encode_rgb9e5(input[0],input[1],input[2]);decode_rgb9e5(word,rgb);
        const float half_step=std::ldexp(.5f,int(word>>27)-24);
        for(int k=0;k<3;++k)CHECK_NEAR(rgb[k],input[k],half_step+peak*1e-7);
    }
    TextureData tex;tex.name="shared";tex.format=TextureFormat::RGB9E5;tex.width=tex.height=1;
    TextureMip mip;mip.width=mip.height=1;uint32_t word=encode_rgb9e5(16,1,.5f);
    for(int k=0;k<4;++k)mip.data.push_back(uint8_t(word>>(k*8)));tex.mips.push_back(mip);
    char path[]="/tmp/amr-rgb9e5-vtex-XXXXXX";int fd=mkstemp(path);CHECK(fd>=0);if(fd<0)return;close(fd);
    std::string error;CHECK(write_vita_texture(tex,path,&error));TextureData decoded;
    CHECK(read_vita_texture(path,&decoded,&error));unlink(path);
    CHECK(decoded.format==TextureFormat::RGB9E5);std::vector<float> values;
    CHECK(decode_texture_mip_float(decoded.mips[0],decoded.format,&values,&error));
    CHECK_NEAR(values[0],16,0);CHECK_NEAR(values[1],1,0);CHECK_NEAR(values[2],.5,0);CHECK_NEAR(values[3],1,0);
    auto short_mip=mip;short_mip.data.resize(3);CHECK(!decode_texture_mip_float(short_mip,tex.format,&values,&error));
}

TEST(texture_container_drops_the_packed_mip_tail) {
    // The cooker packs every mip below 16 texels into one last tile and records
    // it as MipTailBaseIdx. It decodes to black; a GPU that samples it (Alice's
    // eye at a few pixels, on the console) returns a black eye. Neither the
    // writer nor either reader may carry it.
    TextureData tex;
    tex.name = "Tail";
    tex.format = TextureFormat::DXT1;
    tex.width = tex.height = 16;
    tex.mip_tail_base_idx = 2;
    for (int size : {16, 8, 4}) {
        TextureMip mip;
        mip.width = mip.height = size;
        mip.data.assign(vita_texture_level_bytes(1, size, size), uint8_t(size == 4 ? 0 : size));
        tex.mips.push_back(mip);
    }
    char path[] = "/tmp/amr-tail-vtex-XXXXXX";
    const int fd = mkstemp(path);
    CHECK(fd >= 0);
    if (fd < 0) return;
    close(fd);
    std::string error;
    CHECK(write_vita_texture(tex, path, &error));
    TextureData read;
    CHECK(read_vita_texture(path, &read, &error));
    CHECK_EQ(read.mips.size(), 2u);
    CHECK_EQ(read.mips[0].width, 16);
    CHECK_EQ(read.mips[1].width, 8);
    VitaTextureChain chain;
    CHECK(scan_vita_texture_chain(path, &chain, &error));
    CHECK_EQ(chain.levels.size(), 2u);
    CHECK_EQ(chain.payload_bytes, 160u);
    std::remove(path);

    // A container written before the rule still lists the all-zero tail tile;
    // both readers drop it so the arena and the sampler agree.
    const size_t levels[3] = {128, 32, 8};
    std::vector<uint8_t> legacy = {'V', 'T', 'X', '1', 1, 0, 1, 0, 16, 0, 16, 0, 3, 0, 4, 0,
                                   16, 0, 16, 0, 0, 0, 0, 0, 'T', 'a', 'i', 'l'};
    const size_t table = legacy.size();
    legacy.resize(table + 3 * 16, 0);
    size_t at = (table + 3 * 16 + 15) / 16 * 16;
    legacy.resize(at, 0);
    for (int i = 0; i < 3; ++i) {
        const int size = i == 0 ? 16 : (i == 1 ? 8 : 4);
        const size_t offset = at;
        legacy.resize(offset + levels[size_t(i)], 0);
        for (size_t k = 0; k < levels[size_t(i)]; ++k)
            legacy[offset + k] = uint8_t(i == 2 ? 0 : size);
        uint8_t* e = legacy.data() + table + size_t(i) * 16;
        for (int b = 0; b < 4; ++b) e[b] = uint8_t((offset >> (8 * b)) & 0xFF);
        for (int b = 0; b < 4; ++b) e[4 + b] = uint8_t((levels[size_t(i)] >> (8 * b)) & 0xFF);
        e[8] = uint8_t(size);
        e[9] = 0;
        e[10] = uint8_t(size);
        e[11] = 0;
        at = (offset + levels[size_t(i)] + 15) / 16 * 16;
        legacy.resize(at, 0);
    }
    char legacy_path[] = "/tmp/amr-legacy-tail-XXXXXX";
    const int lfd = mkstemp(legacy_path);
    CHECK(lfd >= 0);
    if (lfd < 0) return;
    CHECK(write(lfd, legacy.data(), legacy.size()) == long(legacy.size()));
    close(lfd);
    TextureData legacy_read;
    CHECK(read_vita_texture(legacy_path, &legacy_read, &error));
    CHECK_EQ(legacy_read.mips.size(), 2u);
    VitaTextureChain legacy_chain;
    CHECK(scan_vita_texture_chain(legacy_path, &legacy_chain, &error));
    CHECK_EQ(legacy_chain.levels.size(), 2u);
    std::remove(legacy_path);
}
