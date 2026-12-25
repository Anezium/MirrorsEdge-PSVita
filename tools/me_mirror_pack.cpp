// levels.mirror for a finished level pack: what its surfaces need to show a real reflection (vita/mirror_file.h).
// The pack itself is not changed.
#include "core/gxm_swizzle.h"
#include "me_mirror_rows.h"
#include "vita/level_pack.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>

#include <sstream>

namespace {
using namespace amr;
using namespace amr::vita;
namespace fs = std::filesystem;

void require(bool ok, const std::string& why) { if (!ok) throw std::runtime_error(why); }

} // namespace

int main(int argc, char** argv) try {
    if (argc < 5) {
        std::cerr << "usage: me_mirror_pack <levels.vlp> <chunks> <stage of the chapter> <levels.mirror> [least amount, as for the pack = 0.1] [side = 128]\n";
        return 2;
    }
    const fs::path chunks(argv[2]), stage(argv[3]);
    const float least = argc > 5 ? std::stof(argv[5]) : .1f;
    const uint32_t side = argc > 6 ? uint32_t(std::stoul(argv[6])) : 128;
    std::string why;
    levels::Directory pack;
    require(pack.open(argv[1], why), why);
    require(pack.header.small_light(), "the pack was made without --mirrors");
    me::mirror::Rows rows;
    rows.least = least;
    rows.read(stage, pack.sources.size());

    MirrorFile out;
    out.sources = pack.sources;
    std::vector<uint8_t> pictures;
    std::map<std::string, uint32_t> skies, looks;
    size_t reflecting = 0;
    for (const auto& l : pack.levels) {
        if (!l.vertices.bytes) continue;
        const auto path = (chunks / (std::string(l.name) + ".vsc")).string();
        SceneData scene;
        require(load_scene_file(path, &scene, &why), why);
        MirrorFile::Level level;
        level.materials = uint32_t(scene.materials.size());
        level.vertices = uint32_t(l.vertices.bytes / sizeof(SceneVertex));
        std::map<uint32_t, uint32_t> used;  // material, look
        for (const auto& d : scene.draws) {
            const auto* row = rows.of(scene, d);
            if (!row) continue;
            auto sky = skies.find(row->second.sky);
            if (sky == skies.end()) {
                std::ifstream file(rows.skies.at(row->second.sky), std::ios::binary);
                MirrorSky s;
                std::vector<char> bytes;
                file.read(reinterpret_cast<char*>(&s), sizeof s);
                if (file) bytes.assign(std::istreambuf_iterator<char>(file), {});
                require(bytes.size() == s.bytes && s.side >= side, "bad picture " + row->second.sky);
                size_t skip = 0;
                for (; s.side > side; s.side /= 2, --s.levels) skip += size_t(s.side) * s.side / 2;
                pictures.resize((pictures.size() + 15) / 16 * 16);
                s.at = uint32_t(pictures.size());
                s.bytes -= uint32_t(skip);
                const auto* from = reinterpret_cast<const uint8_t*>(bytes.data()) + skip;
                for (uint32_t i = 0, w = s.side; i < s.levels; ++i, w /= 2) {
                    std::vector<uint8_t> turned;
                    require(gxm_swizzle_mip(from, size_t(w) * w / 2, w / 4, w / 4, 8, &turned, &why), why);
                    pictures.insert(pictures.end(), turned.begin(), turned.end());
                    from += size_t(w) * w / 2;
                }
                sky = skies.emplace(row->second.sky, uint32_t(out.skies.size())).first;
                out.skies.push_back(s);
            }
            const auto [look, fresh] = looks.emplace(row->first, uint32_t(out.looks.size()));
            if (fresh) {
                out.looks.push_back(row->second.look);
                out.looks.back().sky = sky->second;
            }
            used.emplace(uint32_t(d.material_index), look->second);
            ++reflecting;
        }
        if (used.empty()) continue;
        for (const auto& [material, look] : used) level.rows.push_back({material, look});
        std::cout << "level\t" << l.name << '\t' << level.rows.size() << " materials\n";
        out.levels.emplace(l.name, std::move(level));
    }
    out.sky_bytes = uint32_t(pictures.size());
    require(out.write(argv[4], pictures), "cannot write " + std::string(argv[4]));
    std::cout << "mirrors: " << reflecting << " draws, " << out.looks.size() << " materials, " << out.skies.size() << " pictures "
              << pictures.size() << " bytes\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "me_mirror_pack: " << e.what() << '\n';
    return 1;
}
