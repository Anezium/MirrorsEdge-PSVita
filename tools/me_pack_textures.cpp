// Prepare the exact scene texture byte layout used by Renderer::build_textures.
// Adjacent scenes can retain their common arena despite different export names.
#include "core/gxm_swizzle.h"
#include "core/texture.h"
#include "vita/scene_file.h"
#include "vita/texture_pack.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <unordered_map>

namespace {
namespace fs = std::filesystem;
using namespace amr;
using namespace amr::vita;

struct Image {
    PackedTexture texture;
    std::vector<uint8_t> bytes;
    bool same(const Image& other) const {
        const auto& a = texture;
        const auto& b = other.texture;
        return a.width == b.width && a.height == b.height && a.levels == b.levels &&
               a.format == b.format && a.swizzled == b.swizzled && a.flags == b.flags &&
               bytes == other.bytes;
    }
};

Image prepare(const fs::path& path) {
    std::string why;
    TextureData data;
    VitaTextureChain chain;
    if (!scan_vita_texture_chain(path.string(), &chain, &why) ||
        !read_vita_texture(path.string(), &data, &why) ||
        data.mips.empty() || data.mips.size() != chain.levels.size())
        throw std::runtime_error(path.string() + " bad VTX1 " + why);
    Image result;
    auto& t = result.texture;
    t.format = chain.format;
    t.flags = chain.flags;
    t.file_bytes = uint32_t(chain.file_bytes);
    t.width = uint16_t(data.mips.front().width);
    t.height = uint16_t(data.mips.front().height);
    const bool chain_upload = vita_texture_scene_chain(chain, true) ||
                              t.format == uint8_t(TextureFormat::RGB9E5);
    t.levels = uint8_t(chain_upload ? data.mips.size() : 1);
    t.swizzled = t.format <= 3 && gxm_pot_size((t.width + 3) / 4) &&
                                  gxm_pot_size((t.height + 3) / 4);
    std::vector<uint8_t> tiled;
    for (unsigned i = 0; i < t.levels; ++i) {
        const auto& m = data.mips[i];
        // DXT containers can describe the 2x2 and 1x1 tail as complete
        // 4x4 blocks. The physical block grid must still match exactly.
        auto fits = [&](int actual, int expected) {
            return actual == std::max(1, expected) || (t.format <= 3 && expected < 4 && actual == 4);
        };
        if (!fits(m.width, t.width >> i) || !fits(m.height, t.height >> i) ||
            m.data.size() != vita_texture_level_bytes(t.format, m.width, m.height))
            throw std::runtime_error(path.string() + " invalid mip " + std::to_string(i));
        if (t.swizzled && !gxm_swizzle_mip(m.data.data(), m.data.size(), (m.width + 3) / 4,
                                           (m.height + 3) / 4, t.format == 1 ? 8 : 16, &tiled, &why))
            throw std::runtime_error(path.string() + " " + why);
        const auto& src = t.swizzled ? tiled : m.data;
        result.bytes.insert(result.bytes.end(), src.begin(), src.end());
        result.bytes.resize((result.bytes.size() + 15) & ~size_t(15));
    }
    t.bytes = uint32_t(result.bytes.size());
    return result;
}

struct Cook {
    fs::path directory;
    std::vector<std::string> names;
    std::vector<Image> images;
    std::vector<uint8_t> payload[2];

    explicit Cook(const fs::path& path) : directory(path.parent_path()) {
        SceneData scene;
        std::string why;
        if (!load_scene_file(path.string(), &scene, &why)) throw std::runtime_error(why);
        for (const auto& name : scene.textures) {
            if (std::find(names.begin(), names.end(), name) != names.end()) continue;
            if (fs::path(name).filename() != name || fs::path(name).extension() != ".vtex")
                throw std::runtime_error("unexpected texture name " + name);
            names.push_back(name);
            images.push_back(prepare(directory / name));
        }
    }

    void append(Image& image, unsigned part) {
        auto& dst = payload[part];
        image.texture.part = part;
        image.texture.offset = uint32_t(dst.size());
        dst.insert(dst.end(), image.bytes.begin(), image.bytes.end());
        image.bytes.clear();
    }

    void share(Cook& next) {
        std::unordered_multimap<uint64_t, size_t> candidates;
        for (size_t i = 0; i < next.images.size(); ++i) {
            const auto& d = next.images[i].bytes;
            candidates.emplace(TexturePack::key(d.data(), d.size()), i);
        }
        for (auto& image : images) {
            auto range = candidates.equal_range(TexturePack::key(image.bytes.data(), image.bytes.size()));
            for (auto it = range.first; it != range.second; ++it) {
                auto& other = next.images[it->second];
                if (image.same(other)) {
                    append(image, TexturePack::kShared);
                    next.append(other, TexturePack::kShared);
                    break;
                }
            }
        }
        if (payload[0] != next.payload[0]) throw std::runtime_error("inconsistent shared textures");
    }

    void save() {
        TexturePack pack;
        unsigned shared = 0;
        for (auto& image : images) {
            if (!image.bytes.empty()) append(image, TexturePack::kLocal);
            else ++shared;
            pack.entries.push_back(image.texture);
        }
        pack.names = TexturePack::names_key(names);
        const auto dest = directory / "textures.vtp";
        const std::string tmp = dest.string() + ".tmp";
        std::string why;
        TexturePack check;
        if (!pack.write(tmp, payload, why) || !check.open(tmp, why) || !check.matches(names))
            throw std::runtime_error("writing " + tmp + " failed " + why);
        for (unsigned part = 0; part < 2; ++part) {
            std::vector<uint8_t> bytes(payload[part].size());
            if (!check.upload(tmp, part, bytes.data(), bytes.size(), nullptr, 0, why) ||
                payload[part] != bytes)
                throw std::runtime_error("texture pack verification failed " + why);
        }
        fs::rename(tmp, dest);
        std::printf("%s textures=%zu shared=%u shared_bytes=%u local_bytes=%u packed=%u+%u verified\n",
                    dest.string().c_str(), names.size(), shared, check.spans[0].bytes, check.spans[1].bytes,
                    check.spans[0].stored, check.spans[1].stored);
    }
};
}  // namespace

int main(int argc, char** argv) try {
    if (argc != 2 && argc != 3)
        throw std::runtime_error("usage: me_pack_textures first.vsc [next.vsc]");
    Cook first(argv[1]);
    if (argc == 3) {
        Cook second(argv[2]);
        if (fs::equivalent(first.directory, second.directory))
            throw std::runtime_error("scene directories must be distinct");
        first.share(second);
        second.save();
    }
    first.save();
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "me_pack_textures: %s\n", e.what());
    return 1;
}
